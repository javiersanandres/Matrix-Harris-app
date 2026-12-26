#include "GraphicalHypergraph.h"
#include "LayoutTypes.h"

#include <algorithm>
#include <climits>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include "Text.h"

namespace hypergraph_logic {

	GraphicalHypergraph::GraphicalHypergraph(const std::string& name)
		: Hypergraph(name)
		, id_(generateId())
	{
	}

	struct EdgeSpan {
		double xmin = std::numeric_limits<double>::max();
		double xmax = std::numeric_limits<double>::lowest();
	};

	struct YLevel {
		double y;
		std::vector<EdgeSpan> bars; // bars that occupy this y level.
	};

	double GraphicalHypergraph::getLayerHeight(int layer) const {
		auto it = layers_.find(layer);
		if (it == layers_.end()) return 0.0;
		double height = 0.0;
		for (const auto& n : it->second.nodes)
			height = std::max(height, n->getHeight());
		return height;
	}

	void GraphicalHypergraph::assignPortYCoordinates() {
		for (const auto& [layer_idx, layer_data] : layers_) {
			auto layer_it = layer_layout_.find(layer_idx);
			if (layer_it == layer_layout_.end()) continue;
			const double layer_y = layer_it->second;

			for (const auto& node : layer_data.nodes) {
				auto it = node_layout_.find(node.get());
				if (it == node_layout_.end()) continue;
				NodeLayout& nl = it->second;

				// Source ports leave through the bottom half of the shape (more negative y),
				// target ports arrive through the top half (less negative y).
				for (auto& port : nl.source_ports)
					port.y = layer_y - node->getBoundaryHalfHeight(port.x - nl.x);
				for (auto& port : nl.target_ports)
					port.y = layer_y + node->getBoundaryHalfHeight(port.x - nl.x);
			}
		}
	}

	void GraphicalHypergraph::assignYCoordinates() {
		// incoming_edges: the outgoing_edges of the previous layer, i.e. the hyperedges
		// that cross the gap above the current layer being processed.
		// nodes_in_prev_layer: nodes of the previous layer, used to read source_ports.
		// Both start empty; the top layer (layer 0) has no gap above it.
		std::vector<HyperedgePtr> incoming_edges;
		std::vector<NodePtr> nodes_in_prev_layer;

		for (const auto& [layer_idx, layer_data] : layers_) {
			// Every node's centre sits on its layer's y, so the tallest node of a layer
			// decides how far that layer reaches up and down.
			const double half_height = getLayerHeight(layer_idx) / 2.0;
			const double prev_half_height = getLayerHeight(layer_idx - 1) / 2.0;

			if (incoming_edges.empty() || nodes_in_prev_layer.empty()) {
				if (layer_idx == 0) {
					// No incoming edges for the top layer, so just place it at y=0.
					layer_layout_[layer_idx] = 0.0;
				}
				else {
					layer_layout_[layer_idx] = layer_layout_[layer_idx - 1] - prev_half_height - layout_settings_.layer_gap - half_height;
				}
				// Carry forward for the next gap.
				incoming_edges = layer_data.outgoing_edges;
				nodes_in_prev_layer = layer_data.nodes;
				continue;
			}

			// Step 1: compute the horizontal span of each edge in incoming_edges.
			// We only insert entries for edges that actually appear in incoming_edges,
			// so the map doubles as the authoritative set.
			std::unordered_map<Hyperedge*, EdgeSpan> spans;
			for (const auto& e : incoming_edges)
				spans.emplace(e.get(), EdgeSpan{});

			for (const auto& node_ptr : nodes_in_prev_layer) {
				if (auto it = node_layout_.find(node_ptr.get()); it != node_layout_.end()) {
					for (const auto& port : it->second.source_ports) {
						if (auto sit = spans.find(port.edge); sit != spans.end()) {
							sit->second.xmin = std::min(sit->second.xmin, port.x);
							sit->second.xmax = std::max(sit->second.xmax, port.x);
						}
					}
				}
			}
			for (const auto& node_ptr : layer_data.nodes) {
				if (auto it = node_layout_.find(node_ptr.get()); it != node_layout_.end()) {
					for (const auto& port : it->second.target_ports) {
						if (auto sit = spans.find(port.edge); sit != spans.end()) {
							sit->second.xmin = std::min(sit->second.xmin, port.x);
							sit->second.xmax = std::max(sit->second.xmax, port.x);
						}
					}
				}
			}

			// Step 2: promote trivial bars (zero-width span) to the front while
			// preserving the relative order within each group.
			std::stable_partition(incoming_edges.begin(), incoming_edges.end(),
				[&spans](const HyperedgePtr& e) {
					const auto& s = spans.at(e.get());
					return s.xmin == s.xmax;
				});

			// Step 3: assign y-coordinates.
			//
			// Coordinate convention: layer 0 is at y=0, layers below have negative y.
			//
			// y_levels is ordered from index 0 (least negative, closest to the upper
			// node row) to back (most negative, furthest from the upper node row and
			// closest to the lower node row).
			// New conflict levels are appended at the back (more negative).
			//
			// The first available slot is just below the upper layer's tallest node:
			//   first_y = layer_layout_[layer_idx-1] - H(layer_idx-1)/2 - layer_gap
			//
			// Edges earlier in incoming_edges were placed higher (less negative y) by
			// the ordering step.  For each non-trivial edge we walk y_levels from the
			// back (most negative) toward index 0 (least negative) and take the first
			// (least negative) slot that has no x-overlap.  If every slot conflicts we
			// push a new level one horizontal_sep further negative.
			const double first_y = layer_layout_[layer_idx - 1] - prev_half_height - layout_settings_.layer_gap;
			std::vector<YLevel> y_levels{ { first_y, {} } };

			for (const auto& edge : incoming_edges) {
				const EdgeSpan& s = spans.at(edge.get());

				if (s.xmin == s.xmax) {
					// Trivial: no horizontal bar needed. Place it flush against the
					// bottom of the upper layer's tallest node (least negative possible).
					// The bar is never drawn: the edge is a single vertical segment
					// between its source and target ports.
					edge_layout_[edge.get()] = layer_layout_[layer_idx - 1] - prev_half_height;
					continue;
				}

				// Walk from the back (most negative) toward front (least negative),
				// recording the least-negative conflict-free slot found so far.
				int best = -1; // -1 means no free slot found yet

				for (int i = static_cast<int>(y_levels.size()) - 1; i >= 0; --i) {
					bool conflict = false;
					// Check for x-overlap with any bar already in this slot, keeping a
					// whole MIN_VERTICAL_SEP between the two bars' ends (the separation
					// kept between vertical segments elsewhere), i.e., the span for s
					// becomes:
					//      [s.xmin - MIN_VERTICAL_SEP, s.xmax + MIN_VERTICAL_SEP]
					// Note: [a1, a2] and [b1, b2] overlap iff a1 <= b2 and b1 <= a2.
					for (const auto& bar : y_levels[i].bars) {
						if ((s.xmin - MIN_VERTICAL_SEP <= bar.xmax) &&
							(bar.xmin <= s.xmax + MIN_VERTICAL_SEP)) {
							conflict = true;
							break;
						}
					}
					if (!conflict) {
						best = i; // Free — keep going toward less negative.
					}
					else {
						break; // Conflict here; everything above is locked. Stop.
					}
				}

				if (best == -1) {
					// Every existing slot conflicted: push a new level further negative.
					double new_y = y_levels.back().y - layout_settings_.horizontal_sep;
					y_levels.push_back({ new_y, { s } });
					edge_layout_[edge.get()] = new_y;
				}
				else {
					y_levels[best].bars.push_back(s);
					edge_layout_[edge.get()] = y_levels[best].y;
				}
			}

			if (y_levels[0].bars.empty()){
				// No bars at the first level, which means that all hyperedges are trivial
				// and therfore, the next layer_layout does not need to be pushed down by
				// the default gap.
				layer_layout_[layer_idx] = layer_layout_[layer_idx - 1] - prev_half_height - layout_settings_.layer_gap - half_height;
			}
			else {
				// The current layer's tallest node top sits one layer_gap below the bottom-most bar.
				layer_layout_[layer_idx] = y_levels.back().y - layout_settings_.layer_gap - half_height;
			}

			incoming_edges = layer_data.outgoing_edges;
			nodes_in_prev_layer = layer_data.nodes;
		}

		assignPortYCoordinates();
	}

	void GraphicalHypergraph::computeLayout(const std::set<int>& mip_layers, const SolveBudget& budget) {
		node_layout_.clear();
		edge_layout_.clear();
		layer_layout_.clear();
		solve_budget_ = budget; // read by orderHyperedges and refinePortsWithMIP

		shareBoxSizes(); // boxes created since the last layout too
		widenBoxesForTheirLines();
		reportStage(LayoutStage::PlacingBoxes);
		assignXCoordinates();
		unplaced_.clear(); // every node has a layout now
		reportStage(LayoutStage::OrderingBars);
		orderHyperedges(mip_layers);
		reportStage(LayoutStage::DrawingLines);
		assignPorts();
		assignYCoordinates();
		refreshUncertainPorts();
	}

	void GraphicalHypergraph::computeLayout(const std::set<int>& mip_layers) {
		computeLayout(mip_layers, SolveBudget::full());
	}

	void GraphicalHypergraph::computeLayout() {
		std::set<int> all_layers;
		for (const auto& [layer_idx, _] : layers_) all_layers.insert(layer_idx);
		computeLayout(all_layers, SolveBudget::full());
	}

	void GraphicalHypergraph::setLayoutSettings(const LayoutSettings& settings) {
		const LayoutSettings clamped = settings.clamped();
		if (clamped == layout_settings_) return;
		// A new table, not a change to the shared one: copies of this graph (the
		// editors' history) keep the sizes they were laid out with.
		if (clamped.box_sizes != layout_settings_.box_sizes)
			box_sizes_ = std::make_shared<const BoxSizes>(clamped.box_sizes);
		layout_settings_ = clamped;
		shareBoxSizes();
		// Only distances and default sizes change: the boxes and bars keep their order.
		if (!all_nodes_.empty()) computeLayout({}, SolveBudget::quick());
	}

	void GraphicalHypergraph::shareBoxSizes() {
		for (const auto& node : all_nodes_)
			if (!node->isDummy() && node->getBoxSizes() != box_sizes_.get()) node->setBoxSizes(box_sizes_);
	}

	void GraphicalHypergraph::widenBoxesForTheirLines() {
		// The ports of a box: one below for each line registered in its layer
		// that starts at it, one above for each of the layer above that ends at
		// it (see PortAssigner::buildPorts).
		std::unordered_map<const Node*, int> below, above;
		for (const auto& [_, data] : layers_)
			for (const auto& e : data.outgoing_edges) {
				for (const auto& s : e->getSources()) ++below[s.get()];
				for (const auto& t : e->getTargets()) ++above[t.get()];
			}
		for (const auto& node : all_nodes_) {
			if (node->isDummy()) continue;
			const int most = std::max(below[node.get()], above[node.get()]);
			node->setLinesWidth(most > 1 ? MIN_EVEN_PORT_SPACING * (most + 1) : 0.0);
		}
	}

	void GraphicalHypergraph::refreshUncertainPorts() {
		for (auto& [node, layout] : node_layout_) {
			const bool real = !node->isDummy();
			for (auto& port : layout.source_ports)
				port.uncertain = real && port.edge && port.edge->isSourceUncertain(node);
			for (auto& port : layout.target_ports)
				port.uncertain = real && port.edge && port.edge->isTargetUncertain(node);
		}
	}

	void GraphicalHypergraph::setHyperedgeOrder(int layer, const std::vector<HyperedgePtr>& order) {
		auto it = layers_.find(layer);
		if (it == layers_.end())
			throw std::invalid_argument(text(LogicText::tr("setHyperedgeOrder: la capa no existe.")));
		auto& current = it->second.outgoing_edges;
		std::unordered_set<Hyperedge*> remaining;
		for (const auto& e : current) remaining.insert(e.get());
		if (order.size() != current.size())
			throw std::invalid_argument(text(LogicText::tr("setHyperedgeOrder: el orden no contiene las mismas conexiones.")));
		for (const auto& e : order)
			if (!e || remaining.erase(e.get()) == 0)
				throw std::invalid_argument(text(LogicText::tr("setHyperedgeOrder: el orden no contiene las mismas conexiones.")));
		current = order;
	}

	void GraphicalHypergraph::relocateNodeInLayer(const NodePtr& node, double new_x_coordinate, std::set<int>* out_altered_layers) {
		LayerData& layer_data = layers_[node->getLayer()];
		bool minimize_crossings = false;
		bool pos_changed = false;
		bool no_children = node->getChildren().empty();
		double current_x = node_layout_[node.get()].x;
		const std::vector<NodePtr> order_before = layer_data.nodes;
		// The nodes whose subgraphs follow the move: the node, or its whole chain.
		std::vector<Node*> moved{ node.get() };

		if (const EquivalenceChain* chain = getEquivalenceChain(node.get())) {
			moved.clear();
			for (const auto& m : chain->members) moved.push_back(m.get());
			minimize_crossings = relocateChainInLayer(*chain, node, new_x_coordinate);
			pos_changed = layer_data.nodes != order_before;
		}
		else {
			// Find the iterator to the node being moved once, used in both branches.
			auto node_it = std::find(layer_data.nodes.begin(), layer_data.nodes.end(), node);

			if (new_x_coordinate < current_x) {
				// Moving left: find the rightmost neighbour to the left that the node has crossed.
				for (auto it = layer_data.nodes.rbegin(); it != layer_data.nodes.rend(); ++it) {
					if (node_layout_[it->get()].x >= current_x) {
						// Skip nodes that are currently to the right of the node being moved.
						continue;
					}
					if (node_layout_[it->get()].x > new_x_coordinate) {
						if (!no_children && !(*it)->getChildren().empty()) {
							// Both have children, so we will need to run the crossing minimisation
							// algorithm after the swap, to ensure the new layout is as good as possible.
							minimize_crossings = true;
						}
						auto neighbour_it = it.base() - 1;
						std::iter_swap(neighbour_it, node_it);
						node_it = neighbour_it;
						pos_changed = true;
					}
				}
			}
			else if (new_x_coordinate > current_x) {
				// Moving right: find the leftmost neighbour to the right that the node has crossed.
				for (auto it = layer_data.nodes.begin(); it != layer_data.nodes.end(); ++it) {
					if (node_layout_[it->get()].x <= current_x) {
						// Skip nodes that are currently to the left of the node being moved.
						continue;
					}
					if (node_layout_[it->get()].x < new_x_coordinate) {
						if (!no_children && !(*it)->getChildren().empty()) {
							// Both have children, so we will need to run the crossing minimisation
							// algorithm after the swap, to ensure the new layout is as good as possible.
							minimize_crossings = true;
						}
						std::iter_swap(it, node_it);
						node_it = it;
						pos_changed = true;
					}
				}
			}

			// Dropped inside a chain, the node goes to its nearer end.
			keepEquivalencesTogether(node->getLayer());
			pos_changed = pos_changed && layer_data.nodes != order_before;
		}

		if (pos_changed) {
			if (minimize_crossings) {
				// Avoid being too aggressive with crossing minimisation, since the user
				// is making a manual adjustment and may not want the layout to change too much.
				// The moved nodes' descendants are re-placed in the layers below first, so that
				// their subgraphs follow the swap instead of pulling the nodes back.
				Hypergraph::minimizeCrossings(3, node->getLayer() + 1, -1, {}, moved);
				if (out_altered_layers) {
					// We need to add those layers where the span of hyperedges could have changed.
					// Since the node moved and many others all the way down, we need to collect all
					// layers starting from the previous to the node's.
					for (const auto& [layer_idx, _] : layers_) {
						if (layer_idx >= node->getLayer() - 1) {
							out_altered_layers->insert(layer_idx);
						}
					}
				}
			}
			else if (out_altered_layers) {
				// No need to minimmize crossings means that either current node or those it
				// swapped with did not have any children, which means no hyperedges colliding
				// in the node's layer and therefore no MIP should be solved. The previous layer
				// could have suffered some changes and a MIP in that one should be solved.
				if (node->getLayer() > 0) out_altered_layers->insert(node->getLayer()-1);
			}
		}
		else {
			throw std::invalid_argument(text(LogicText::tr("La nueva posición no cambia el orden de la caja en su nivel.")));
		}
	}

	void GraphicalHypergraph::placeAtX(const NodePtr& node, double x, std::set<int>* out_altered_layers) {
		const int layer = node->getLayer();
		const std::vector<NodePtr> members = equivalentNodes(node);
		auto oldX = [&](const NodePtr& n) {
			const NodeLayout* layout = validLayout(n.get());
			return layout ? layout->x : x;
		};
		// The chain lands as it was: its first member as far left of x as it was of node.
		const double position = x - (oldX(node) - oldX(members.front()));

		const std::vector<NodePtr> before = layers_.at(layer).nodes;
		placeByPosition(layer, members, position);
		keepEquivalencesTogether(layer); // dropped inside another chain: its nearer end
		const auto& after = layers_.at(layer).nodes;
		if (after == before) return;

		// The subgraph follows when it passed nodes with children (as in relocateNodeInLayer).
		auto hasChildren = [](const NodePtr& n) { return !n->getChildren().empty(); };
		const std::unordered_set<Node*> moving = [&] {
			std::unordered_set<Node*> s;
			for (const auto& m : members) s.insert(m.get());
			return s;
		}();
		bool passed_children = false;
		for (size_t i = 0; i < after.size(); ++i) {
			if (moving.count(after[i].get()) || !hasChildren(after[i])) continue;
			// Another node with children now on the other side of the moved ones than before.
			const auto was = std::find(before.begin(), before.end(), after[i]);
			if (was == before.end()) continue;
			const auto first_before = std::find_if(before.begin(), before.end(), [&](const NodePtr& n) { return moving.count(n.get()) > 0; });
			const auto first_after = std::find_if(after.begin(), after.end(), [&](const NodePtr& n) { return moving.count(n.get()) > 0; });
			const bool left_before = was < first_before;
			const bool left_after = static_cast<std::ptrdiff_t>(i) < first_after - after.begin();
			passed_children = passed_children || left_before != left_after;
		}
		if (passed_children && std::any_of(members.begin(), members.end(), hasChildren)) {
			std::vector<Node*> moved;
			for (const auto& m : members) moved.push_back(m.get());
			Hypergraph::minimizeCrossings(3, layer + 1, -1, {}, moved);
		}
		if (out_altered_layers)
			for (const auto& [l, _] : layers_)
				if (l >= layer - 1) out_altered_layers->insert(l);
	}

	std::optional<std::pair<double, double>> GraphicalHypergraph::chainReorderSpan(const Node* member) const {
		const EquivalenceChain* chain = getEquivalenceChain(member);
		if (!chain) return std::nullopt;
		auto xOf = [&](const Node* n) -> std::optional<double> {
			auto it = node_layout_.find(const_cast<Node*>(n));
			if (it == node_layout_.end()) return std::nullopt;
			return it->second.x;
		};
		double lo = std::numeric_limits<double>::infinity(), hi = -lo;
		for (const auto& m : chain->members) {
			const auto x = xOf(m.get());
			if (!x) return std::nullopt;
			lo = std::min(lo, *x);
			hi = std::max(hi, *x);
		}
		double left = -std::numeric_limits<double>::infinity(), right = std::numeric_limits<double>::infinity();
		auto layer = layers_.find(member->getLayer());
		if (layer == layers_.end()) return std::nullopt;
		for (const auto& n : layer->second.nodes) {
			if (n->isDummy() || getEquivalenceChain(n.get()) == chain) continue;
			const auto x = xOf(n.get());
			if (!x) continue;
			if (*x < lo) left = std::max(left, *x);
			else if (*x > hi) right = std::min(right, *x);
		}
		return std::make_pair(left, right);
	}

	bool GraphicalHypergraph::relocateChainInLayer(const EquivalenceChain& chain, const NodePtr& node, double new_x) {
		auto& nodes = layers_[node->getLayer()].nodes;
		auto xOf = [&](const NodePtr& n) { return node_layout_[n.get()].x; };
		double lo = std::numeric_limits<double>::infinity(), hi = -lo;
		for (const auto& m : chain.members) { lo = std::min(lo, xOf(m)); hi = std::max(hi, xOf(m)); }
		auto hasChildren = [](const NodePtr& n) { return !n->getChildren().empty(); };
		const auto span = chainReorderSpan(node.get());

		if (span && span->first < new_x && new_x < span->second) {
			// Up to the nearest box of no part of it: only members and dummies stand there, so
			// the node simply goes where its x puts it among them, as any node would, and the
			// chain takes the order the layer gives its members (the node's certainty group goes
			// with it). It may pass dummies, those between members and those around the chain.
			std::vector<NodePtr> order;
			order.reserve(nodes.size());
			size_t at = 0;
			for (const auto& n : nodes) {
				if (n == node) continue;
				order.push_back(n);
				if (xOf(n) < new_x) at = order.size();
			}
			order.insert(order.begin() + static_cast<std::ptrdiff_t>(at), node);
			if (order == nodes) return false;

			// Crossing minimization below is needed when it passed nodes with children too.
			const auto old_at = std::find(nodes.begin(), nodes.end(), node) - nodes.begin();
			const auto lo_at = std::min<std::ptrdiff_t>(old_at, static_cast<std::ptrdiff_t>(at));
			const auto hi_at = std::max<std::ptrdiff_t>(old_at, static_cast<std::ptrdiff_t>(at));
			bool passed_children = false;
			for (auto i = lo_at; i <= hi_at; ++i)
				passed_children = passed_children || (order[i] != node && hasChildren(order[i]));

			nodes = std::move(order);
			syncEquivalenceOrder();
			return hasChildren(node) && passed_children;
		}

		// Elsewhere: the whole chain moves as it is, by as much as the node was dragged, past
		// every other node it crosses (left of it when moving left, right of it when moving right).
		const double delta = new_x - xOf(node);
		if (delta == 0) return false;
		const double from = delta < 0 ? lo + delta : hi;
		const double to = delta < 0 ? lo : hi + delta;
		std::vector<NodePtr> rest;
		bool crosses_children = false;
		size_t at = 0;
		for (const auto& n : nodes) {
			if (getEquivalenceChain(n.get()) == &chain) continue;
			const double x = xOf(n);
			if (lo < x && x < hi) {
				// A dummy between two members: on the side of the chain's middle it ends up on.
				if (x < (lo + hi) / 2.0 + delta) ++at;
			}
			else {
				if (from < x && x < to) crosses_children = crosses_children || hasChildren(n);
				if (delta < 0 ? x <= from : x < to) ++at;
			}
			rest.push_back(n);
		}
		rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(at), chain.members.begin(), chain.members.end());
		nodes = std::move(rest);
		// Dropped inside another chain (between two of its members), it goes to that chain's
		// nearer end, as a single box would.
		keepEquivalencesTogether(node->getLayer());
		return crosses_children && std::any_of(chain.members.begin(), chain.members.end(), hasChildren);
	}

	void GraphicalHypergraph::relocateNodeToLayer(const NodePtr& node, double new_y_coordinate, std::set<int>* out_altered_layers) {
		if (layer_layout_.empty()) {
			throw std::runtime_error(
				"relocateNodeToLayer(node, y) requires a computed layout; call computeLayout() first.");
		}
		Hypergraph::relocateNodeToLayer(node, layerForY(new_y_coordinate), out_altered_layers);
	}

	int GraphicalHypergraph::layerForY(double new_y_coordinate) const {
		if (layer_layout_.empty()) return 0;

		// Collect layer indices in ascending order. Layer 0 is shallowest (y = 0);
		// higher indices are deeper (more negative y).
		std::vector<int> layer_indices;
		layer_indices.reserve(layer_layout_.size());
		for (const auto& [idx, _] : layer_layout_) layer_indices.push_back(idx);
		std::sort(layer_indices.begin(), layer_indices.end());

		const int shallowest = layer_indices.front();
		const int deepest = layer_indices.back();

		int desired_layer = -2; // sentinel
		bool found = false;

		for (size_t i = 0; i < layer_indices.size(); ++i) {
			const int L = layer_indices[i];
			const double hL = layer_layout_.at(L);

			// Lower bound involves the *next* (deeper) layer.
			double lower_bound;
			if (i + 1 < layer_indices.size()) {
				const double h_next = layer_layout_.at(layer_indices[i + 1]);
				lower_bound = (h_next + hL) / 2.0;
			}
			else {
				lower_bound = hL - (getLayerHeight(L) + layout_settings_.layer_gap) / 2.0;
			}

			// Upper bound involves the *previous* (shallower) layer.
			double upper_bound;
			if (i > 0) {
				const double h_prev = layer_layout_.at(layer_indices[i - 1]);
				upper_bound = (h_prev + hL) / 2.0;
			}
			else {
				upper_bound = hL + (getLayerHeight(L) + layout_settings_.layer_gap) / 2.0;
			}

			if (new_y_coordinate >= lower_bound && new_y_coordinate <= upper_bound) {
				desired_layer = L;
				found = true;
				break;
			}
		}

		if (!found) {
			// Coordinate lies outside every existing layer's span, which reaches
			// (H + layer_gap) / 2 past the shallowest and the deepest layer alike:
			// above it asks for a new shallowest layer, below it for a new deepest.
			desired_layer = new_y_coordinate > layer_layout_.at(shallowest) ? -1 : deepest + 1;
		}

		return desired_layer;
	}

	const NodeLayout* GraphicalHypergraph::validLayout(const Node* node) const {
		auto it = node_layout_.find(const_cast<Node*>(node));
		if (it == node_layout_.end()) return nullptr;
		const auto owner = it->second.node.lock();
		return owner.get() == node ? &it->second : nullptr;
	}

	std::optional<double> GraphicalHypergraph::guessX(
		const Node* node, const std::unordered_map<const Node*, double>& guessed) const
	{
		auto known = [&](const Node* n) -> std::optional<double> {
			if (const NodeLayout* layout = validLayout(n)) return layout->x;
			if (auto it = guessed.find(n); it != guessed.end()) return it->second;
			return std::nullopt;
		};
		// Average known x of a group of neighbours, and how many had one.
		auto average = [&](const std::vector<NodePtr>& nodes) -> std::optional<double> {
			double sum = 0.0;
			int count = 0;
			for (const auto& n : nodes)
				if (auto x = known(n.get())) { sum += *x; ++count; }
			if (count == 0) return std::nullopt;
			return sum / count;
		};

		if (!node->isDummy()) {
			auto parents = node->getParents();
			auto children = node->getChildren();
			auto up = average(parents), down = average(children);
			if (up && down) return (*up + *down) / 2.0;
			return up ? up : down;
		}

		// A dummy: find the nearest known ends of the chain it belongs to.
		std::optional<double> top_x, bottom_x;
		int top_layer = 0, bottom_layer = 0;
		for (const Node* up = node;;) {
			auto parents = up->getParents();
			if (parents.empty()) break; // It's impossible for a dummy to not have any parents but just in case.
			if (auto x = average(parents)) { top_x = x; top_layer = parents.front()->getLayer(); break; }
			if (parents.size() != 1 || !parents.front()->isDummy()) break;
			up = parents.front().get();
		}
		for (const Node* down = node;;) {
			auto children = down->getChildren();
			if (children.empty()) break;
			if (auto x = average(children)) { bottom_x = x; bottom_layer = children.front()->getLayer(); break; }
			if (children.size() != 1 || !children.front()->isDummy()) break;
			down = children.front().get();
		}

		if (top_x && bottom_x && bottom_layer != top_layer) {
			const double t = static_cast<double>(node->getLayer() - top_layer) / (bottom_layer - top_layer);
			return *top_x + t * (*bottom_x - *top_x);
		}
		return top_x ? top_x : bottom_x;
	}

	void GraphicalHypergraph::placeUnpositionedNodes(int first_layer, int last_layer) {
		std::unordered_map<const Node*, double> guessed;

		for (auto& [layer, data] : layers_) {
			if (layer < first_layer) continue;
			if (layer > last_layer) break;

			auto& nodes = data.nodes;
			// Only a node just inserted into the layer (unplaced_) and with no layout to go
			// by is moved. Any other node, laid out or not, keeps its place in the order:
			// re-sorting nodes the edit did not touch could make the segments between them
			// and the layer below cross, out of reach of the sifter's group.
			auto placed = [&](const Node* n) { return validLayout(n) || !isUnplaced(n); };
			// Every node of the layer has now been through a placement pass.
			auto markCovered = [&] { for (const auto& n : nodes) unplaced_.erase(n.get()); };
			if (std::all_of(nodes.begin(), nodes.end(), [&](const NodePtr& n) { return placed(n.get()); })) {
				markCovered();
				continue;
			}

			// Leftmost parent position in the layer above, as it stands now (INT_MAX: root).
			std::unordered_map<const Node*, int> upper_pos;
			if (auto upper = layers_.find(layer - 1); upper != layers_.end())
				for (int i = 0; i < static_cast<int>(upper->second.nodes.size()); i++)
					upper_pos[upper->second.nodes[i].get()] = i;
			auto leftmostParent = [&](const Node* n) {
				int key = INT_MAX;
				for (const auto& parent : n->getParents())
					if (auto it = upper_pos.find(parent.get()); it != upper_pos.end())
						key = std::min(key, it->second);
				return key;
			};
			auto xOf = [&](const Node* n) -> std::optional<double> {
				if (const NodeLayout* layout = validLayout(n)) return layout->x;
				if (auto it = guessed.find(n); it != guessed.end()) return it->second;
				return std::nullopt;
			};

			// Placed nodes keep their relative order; the rest are inserted among them.
			std::vector<NodePtr> order;
			std::vector<NodePtr> by_x, by_parent;
			for (const auto& n : nodes) {
				if (placed(n.get())) { order.push_back(n); continue; }
				if (auto x = guessX(n.get(), guessed)) { guessed[n.get()] = *x; by_x.push_back(n); }
				else by_parent.push_back(n);
			}

			// 1. Guessed x: before the first node further right.
			for (const auto& n : by_x) {
				const double x = guessed.at(n.get());
				auto at = std::find_if(order.begin(), order.end(), [&](const NodePtr& other) {
					auto other_x = xOf(other.get());
					return other_x && *other_x > x;
				});
				order.insert(at, n);
			}

			// 2. Nothing to go on: under the leftmost parent, or after the left-hand
			//    neighbour for a root.
			for (const auto& n : by_parent) {
				const int key = leftmostParent(n.get());
				auto at = order.begin();
				if (key == INT_MAX) {
					// Right after the nearest node on its left that is already in place
					// (at the front when there is none).
					auto original = std::find(nodes.begin(), nodes.end(), n);
					while (original != nodes.begin()) {
						--original;
						auto neighbour = std::find(order.begin(), order.end(), *original);
						if (neighbour != order.end()) { at = neighbour + 1; break; }
					}
				}
				else {
					at = std::find_if(order.begin(), order.end(), [&](const NodePtr& other) {
						const int other_key = leftmostParent(other.get());
						return other_key != INT_MAX && other_key > key;
					});
				}
				order.insert(at, n);
			}

			nodes = std::move(order);
			markCovered();
			keepEquivalencesTogether(layer); // a node placed inside a chain goes to its nearer end
		}
	}

	void GraphicalHypergraph::placeByPosition(int layer, const std::vector<NodePtr>& moved, double position) {
		// The nodes with no layout yet go first where their guessed x puts them (the moved
		// ones count at their own x: they keep their layout until the next one is computed).
		placeUnpositionedNodes(layer, layer);

		auto& nodes = layers_.at(layer).nodes;
		const std::unordered_set<Node*> members = [&] {
			std::unordered_set<Node*> s;
			for (const auto& m : moved) s.insert(m.get());
			return s;
		}();
		std::erase_if(nodes, [&](const NodePtr& n) { return members.count(n.get()) > 0; });

		// Every other node at its x: laid out, or guessed (as placeUnpositionedNodes did); one
		// that cannot be guessed stands where its left-hand neighbour does.
		std::unordered_map<const Node*, double> guessed;
		size_t at = 0;
		std::optional<double> previous;
		for (size_t i = 0; i < nodes.size(); ++i) {
			std::optional<double> x;
			if (const NodeLayout* layout = validLayout(nodes[i].get())) x = layout->x;
			else if ((x = guessX(nodes[i].get(), guessed))) guessed[nodes[i].get()] = *x;
			else x = previous;
			if (x && *x < position) at = i + 1;
			previous = x;
		}
		nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(at), moved.begin(), moved.end());
	}

	double GraphicalHypergraph::horizontalPosition(const NodePtr& node) const {
		if (const NodeLayout* layout = validLayout(node.get())) return layout->x;
		return Hypergraph::horizontalPosition(node);
	}

	int GraphicalHypergraph::choosePositionForRelocatedNode(int new_layer, const NodePtr& node) const {
		if (!node) return -1;

		std::optional<double> x;
		if (const NodeLayout* layout = validLayout(node.get())) x = layout->x;
		else x = guessX(node.get(), {});
		if (!x) return -1;                              // nothing to go on

		auto layer_it = layers_.find(new_layer);
		if (layer_it == layers_.end()) return -1;       // brand new layer

		const auto& existing_nodes = layer_it->second.nodes;
		for (size_t i = 0; i < existing_nodes.size(); ++i) {
			const NodeLayout* sibling = validLayout(existing_nodes[i].get());
			if (!sibling) continue;
			if (sibling->x > *x) return static_cast<int>(i);
		}
		return -1;
	}



	// ── saveLayout / restoreLayout ────────────────────────────────────────────

	namespace {
		// What a SavedLayout recognises the graph by: each box's layer (and whether
		// it is a dummy), then each connection's sources and targets by position.
		std::vector<int> layoutShape(const std::vector<NodePtr>& nodes, const std::vector<HyperedgePtr>& edges) {
			std::unordered_map<const Node*, int> index;
			std::vector<int> shape;
			for (size_t i = 0; i < nodes.size(); ++i) {
				index[nodes[i].get()] = static_cast<int>(i);
				shape.push_back(2 * nodes[i]->getLayer() + (nodes[i]->isDummy() ? 1 : 0));
			}
			shape.push_back(-1);
			for (const auto& e : edges) {
				for (const auto& s : e->getSources()) shape.push_back(index.count(s.get()) ? index.at(s.get()) : -3);
				shape.push_back(-2);
				for (const auto& t : e->getTargets()) shape.push_back(index.count(t.get()) ? index.at(t.get()) : -3);
				shape.push_back(-1);
			}
			return shape;
		}
	}

	GraphicalHypergraph::SavedLayout GraphicalHypergraph::saveLayout() const {
		const std::vector<NodePtr> nodes = getAllNodes();
		const std::vector<HyperedgePtr> edges = getAllHyperedges();
		std::unordered_map<const Hyperedge*, int> edge_index;
		for (size_t i = 0; i < edges.size(); ++i) edge_index[edges[i].get()] = static_cast<int>(i);

		SavedLayout saved;
		saved.shape = layoutShape(nodes, edges);
		auto savePorts = [&](const std::vector<Port>& ports) {
			std::vector<SavedLayout::SavedPort> out;
			for (const Port& p : ports) {
				auto it = edge_index.find(p.edge);
				out.push_back({ it == edge_index.end() ? -1 : it->second, p.x, p.y, p.uncertain });
			}
			return out;
		};
		for (size_t i = 0; i < nodes.size(); ++i) {
			const NodeLayout* layout = validLayout(nodes[i].get());
			if (!layout) continue;
			saved.nodes.push_back({ static_cast<int>(i), layout->x,
				savePorts(layout->source_ports), savePorts(layout->target_ports) });
		}
		for (size_t i = 0; i < edges.size(); ++i)
			if (auto it = edge_layout_.find(edges[i].get()); it != edge_layout_.end())
				saved.edges.push_back({ static_cast<int>(i), it->second });
		for (const auto& [layer, y] : layer_layout_) saved.layers.push_back({ layer, y });
		std::sort(saved.layers.begin(), saved.layers.end());
		return saved;
	}

	bool GraphicalHypergraph::restoreLayout(const SavedLayout& saved) {
		const std::vector<NodePtr> nodes = getAllNodes();
		const std::vector<HyperedgePtr> edges = getAllHyperedges();
		if (layoutShape(nodes, edges) != saved.shape) return false;
		auto edgeAt = [&](int i) { return i >= 0 && i < static_cast<int>(edges.size()) ? edges[i].get() : nullptr; };

		std::unordered_map<Node*, NodeLayout> node_layout;
		for (const auto& n : saved.nodes) {
			if (n.node < 0 || n.node >= static_cast<int>(nodes.size())) return false;
			NodeLayout layout;
			layout.x = n.x;
			layout.node = nodes[n.node];
			for (const auto& p : n.source_ports) layout.source_ports.push_back({ edgeAt(p.edge), p.x, p.y, p.uncertain });
			for (const auto& p : n.target_ports) layout.target_ports.push_back({ edgeAt(p.edge), p.x, p.y, p.uncertain });
			node_layout[nodes[n.node].get()] = std::move(layout);
		}
		std::unordered_map<Hyperedge*, double> edge_layout;
		for (const auto& [i, height] : saved.edges)
			if (Hyperedge* e = edgeAt(i)) edge_layout[e] = height;
		std::unordered_map<int, double> layer_layout(saved.layers.begin(), saved.layers.end());

		const bool every_box = node_layout.size() == nodes.size();
		node_layout_ = std::move(node_layout);
		edge_layout_ = std::move(edge_layout);
		layer_layout_ = std::move(layer_layout);
		shareBoxSizes();
		if (every_box) unplaced_.clear(); // as after computeLayout
		return true;
	}

} // namespace hypergraph_logic