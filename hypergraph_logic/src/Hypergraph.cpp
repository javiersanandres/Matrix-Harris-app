#include "Hypergraph.h"
#include <algorithm>
#include <stdexcept>
#include <map>
#include <set>
#include <tuple>
#include "Text.h"

namespace hypergraph_logic {
	// The layer the depth rule gives node on its own: one below its deepest parent.
	static int depthRuleLayer(const Node& node) {
		int layer = 0;
		for (const auto& p : node.getParents()) layer = std::max(layer, p->getLayer() + 1);
		return layer;
	}

	// ============================================================================
	// Constructor
	// ============================================================================
	Hypergraph::Hypergraph(const std::string& name) : name_(name) {};

	// ============================================================================
	// Creation order
	// ============================================================================
	void Hypergraph::compactCreationOrder() {
		// Every registered node and hyperedge, in the order they were made, numbered
		// again from 0. The order is kept, so all_hyperedges_ stays sorted.
		struct Entry { std::uint64_t order; Node* node; Hyperedge* edge; };
		std::vector<Entry> live;
		for (const auto& n : all_nodes_) live.push_back({ n->creation_order_, n.get(), nullptr });
		for (const auto& [orig, segments] : all_hyperedges_) {
			live.push_back({ orig->creation_order_, nullptr, orig.get() });
			for (const auto& seg : segments) live.push_back({ seg->creation_order_, nullptr, seg.get() });
		}
		std::sort(live.begin(), live.end(), [](const Entry& a, const Entry& b) { return a.order < b.order; });
		std::uint64_t next = 0;
		for (const Entry& e : live) (e.node ? e.node->creation_order_ : e.edge->creation_order_) = next++;
		next_creation_ = next;
	}

	void Hypergraph::adoptCreationOrderOf(Hypergraph& other) {
		// Renumbered in increasing order, so other's own map stays sorted meanwhile.
		struct Entry { std::uint64_t order; Node* node; Hyperedge* edge; };
		std::vector<Entry> live;
		for (const auto& n : other.all_nodes_) live.push_back({ n->creation_order_, n.get(), nullptr });
		for (const auto& [orig, segments] : other.all_hyperedges_) {
			live.push_back({ orig->creation_order_, nullptr, orig.get() });
			for (const auto& seg : segments) live.push_back({ seg->creation_order_, nullptr, seg.get() });
		}
		std::sort(live.begin(), live.end(), [](const Entry& a, const Entry& b) { return a.order < b.order; });
		// Any compaction first, so it cannot run halfway and reuse numbers given here.
		if (next_creation_ + live.size() >= kCompactCreationAt) compactCreationOrder();
		for (const Entry& e : live) (e.node ? e.node->creation_order_ : e.edge->creation_order_) = next_creation_++;
	}

	// ============================================================================
	// Node management
	// ============================================================================
	void Hypergraph::addNodeToLayer(int layer, int position, const NodePtr& node, LayerSpan* out_new_layers) {
		if (!node) return;

		// Create layer if it doesn't exist
		if (layers_.find(layer) == layers_.end()) {
			layers_[layer] = LayerData{};
		}

		auto& layer_data = layers_[layer];

		if (std::find(layer_data.nodes.begin(), layer_data.nodes.end(), node) != layer_data.nodes.end()) {
			return; // Node already in this layer, do nothing
		}

		if (position < 0 || position > static_cast<int>(layer_data.nodes.size())) {
			position = static_cast<int>(layer_data.nodes.size()); // Append to end if out of bounds
		}

		layer_data.nodes.insert(layer_data.nodes.begin() + position, node);
		unplaced_[node.get()] = node; // for placeUnpositionedNodes

		node->setLayer(layer);

		if (out_new_layers) out_new_layers->add(layer);
	}

	void Hypergraph::removeNodeFromLayer(int layer, const NodePtr& node) {
		if (!node || layers_.find(layer) == layers_.end()) return;
		auto& layer_nodes = layers_[layer].nodes;
		layer_nodes.erase(std::remove(layer_nodes.begin(), layer_nodes.end(), node), layer_nodes.end());
	}

	void Hypergraph::removeNodeFromLayer(int layer, const std::unordered_set<Node*>& nodes) {
		if (nodes.empty() || layers_.find(layer) == layers_.end()) return;
		auto& layer_nodes = layers_[layer].nodes;
		layer_nodes.erase(
			std::remove_if(layer_nodes.begin(), layer_nodes.end(),
				[&nodes](const NodePtr& node) {
					return nodes.count(node.get()) > 0;
				}),
			layer_nodes.end()
		);
	}

	std::vector<NodePtr> Hypergraph::getNodesAt(int layer) const {
		auto it = layers_.find(layer);
		if (it != layers_.end()) {
			return it->second.nodes;
		}
		return std::vector<NodePtr>();  // Empty vector if layer doesn't exist
	}

	std::vector<NodePtr> Hypergraph::getAllNodes() const {
		return all_nodes_;
	}

	// ============================================================================
	// Hyperedge management
	// ============================================================================
	HyperedgePtr Hypergraph::createHyperedge(const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets, int layer, std::set<int>* out_altered_layers) {
		auto edge = std::make_shared<Hyperedge>(sources, targets);
		stamp(*edge); // before it keys all_hyperedges_
		all_hyperedges_[edge] = {};

		if (layer >= 0) {
			edge->setLayer(layer);
			layers_[layer].outgoing_edges.push_back(edge);
			if (out_altered_layers) out_altered_layers->insert(layer);
		}

		// Register parent-child relationships between sources and targets. 
		// Since the hyperedge is not a segment, all sources and targets are real nodes, 
		// so we can directly connect them without worrying about dummy nodes.
		for (const auto& s : sources)
			for (const auto& t : targets)
				if (!s->isDummy() && !t->isDummy()) {
					s->addChild(t);
					t->addParent(s);
				}

		return edge;
	}

	HyperedgePtr Hypergraph::createHyperedge(const WeakHyperedgePtr& origin, const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets, int layer, std::set<int>* out_altered_layers) {
		auto edge = std::make_shared<Hyperedge>(origin, sources, targets);
		stamp(*edge);
		if (auto orig = origin.lock()) {
			all_hyperedges_[orig].push_back(edge);
		}

		if (layer >= 0) {
			edge->setLayer(layer);
			layers_[layer].outgoing_edges.push_back(edge);
			if (out_altered_layers) out_altered_layers->insert(layer);
		}

		// Establish parent-child relationships between sources and targets,
		// taking account the real nodes should not have any notion of the dummies.
		for (const auto& src : sources) {
			for (const auto& tgt : targets) {
				bool src_dummy = src->isDummy();
				bool tgt_dummy = tgt->isDummy();

				if (src_dummy && tgt_dummy) {
					src->addChild(tgt);
					tgt->addParent(src);
				}
				else if (src_dummy && !tgt_dummy) {
					src->addChild(tgt);
				}
				else if (!src_dummy && tgt_dummy) {
					tgt->addParent(src);
				}
			}
		}

		return edge;
	}

	void Hypergraph::addHyperedgeToLayer(int layer, const HyperedgePtr& edge, std::set<int>* out_altered_layers) {
		if (!edge) return;
		if (layers_.find(layer) == layers_.end()) {
			layers_[layer] = LayerData{};
		}

		auto& layer_data = layers_[layer];

		if (std::find(layer_data.outgoing_edges.begin(), layer_data.outgoing_edges.end(), edge) != layer_data.outgoing_edges.end()) {
			return; // Edge already in this layer, do nothing
		}

		layer_data.outgoing_edges.push_back(edge);

		edge->setLayer(layer);

		if (out_altered_layers) out_altered_layers->insert(layer);
	}

	void Hypergraph::removeHyperedgeFromLayer(int layer, const HyperedgePtr& edge) {
		if (!edge || layers_.find(layer) == layers_.end()) return;
		auto& layer_outgoing_edges = layers_[layer].outgoing_edges;
		layer_outgoing_edges.erase(std::remove(layer_outgoing_edges.begin(), layer_outgoing_edges.end(), edge), layer_outgoing_edges.end());
		edge->setLayer(-1); // Unset layer
	}

	void Hypergraph::removeHyperedgeFromLayer(int layer, const std::unordered_set<Hyperedge*>& edges) {
		if (edges.empty() || layers_.find(layer) == layers_.end()) return;
		auto& layer_outgoing_edges = layers_[layer].outgoing_edges;
		for (const auto& edge : edges) {
			edge->setLayer(-1); // Unset layer
		}
		layer_outgoing_edges.erase(
			std::remove_if(layer_outgoing_edges.begin(), layer_outgoing_edges.end(),
				[&edges](const HyperedgePtr& edge) {
					return edges.count(edge.get()) > 0;
				}),
			layer_outgoing_edges.end()
		);
	}

	std::vector<HyperedgePtr> Hypergraph::getAllHyperedges() const {
		std::vector<HyperedgePtr> result;
		for (const auto& [orig, segments] : all_hyperedges_) {
			result.push_back(orig);
			result.insert(result.end(), segments.begin(), segments.end());
		}
		return result;
	}

	int Hypergraph::edgeIsShort(const HyperedgePtr& edge) {
		if (!edge || edge->getSources().empty() || edge->getTargets().empty()) return -1;


		for (const auto& s : edge->getSources())
			for (const auto& t : edge->getTargets())
				if (std::abs(s->getLayer() - t->getLayer()) != 1)
					return -1;

		return edge->getSources()[0]->getLayer();
	}

	int Hypergraph::settleEdgePlacement(const HyperedgePtr& edge, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		int k = edgeIsShort(edge);
		if (k >= 0) {
			addHyperedgeToLayer(k, edge, out_altered_layers);
		}
		else {
			splitLongEdge(edge, out_new_layers, out_altered_layers);
		}
		return k;
	}

	void Hypergraph::collectSegmentDummies(const HyperedgePtr& edge, std::vector<Node*>& out_nodes, int& min_layer, int& max_layer, bool include_real_sources) {
		for (const auto& segment : all_hyperedges_[edge]) {
			for (const auto& s : segment->getSources()) {
				if (s->isDummy()) {
					out_nodes.push_back(s.get());
				}
				else if (!include_real_sources) {
					continue; // Real sources excluded from the bounds in this mode; skip updating min/max.
				}
				if (s->getLayer() < min_layer) {
					min_layer = s->getLayer();
				}
				if (s->getLayer() > max_layer) {
					max_layer = s->getLayer();
				}
			}
		}
	}
	
	int Hypergraph::settleEdgePlacementAndCollectDummies(const HyperedgePtr& edge, std::vector<Node*>& seed_nodes, int& min_layer, int& max_layer, bool include_real_sources, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		int k = settleEdgePlacement(edge, out_new_layers, out_altered_layers);
		if (k < 0) {
			collectSegmentDummies(edge, seed_nodes, min_layer, max_layer, include_real_sources);
		}
		return k;
	}

	void Hypergraph::settleAndMinimizeIfSplit(const HyperedgePtr& edge, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		std::vector<Node*> nodes_to_minimize;
		int min_layer = INT_MAX, max_layer = 0;
		if (settleEdgePlacementAndCollectDummies(edge, nodes_to_minimize, min_layer, max_layer, true, out_new_layers, out_altered_layers) < 0) {
			minimizeCrossingsForNodes(nodes_to_minimize, min_layer, max_layer);
		}
	}

	void Hypergraph::minimizeIfSplit(const HyperedgePtr& edge, bool include_real_sources) {
		const auto segments = all_hyperedges_.find(edge);
		if (segments == all_hyperedges_.end() || segments->second.empty()) return;
		std::vector<Node*> nodes_to_minimize;
		int min_layer = INT_MAX, max_layer = 0;
		collectSegmentDummies(edge, nodes_to_minimize, min_layer, max_layer, include_real_sources);
		if (!nodes_to_minimize.empty()) minimizeCrossingsForNodes(nodes_to_minimize, min_layer, max_layer);
	}

	void Hypergraph::collapseToShortLayer(const HyperedgePtr& edge, int k, std::set<int>* out_altered_layers) {
		dissolveSegments({ edge.get() });
		addHyperedgeToLayer(k, edge, out_altered_layers);
	}

	void Hypergraph::resettleEdge(const HyperedgePtr& edge, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		int k = edgeIsShort(edge);
		if (k >= 0) {
			dissolveSegments({ edge.get() });
			if (k != edge->getLayer()) {
				// This edge is now short, so it just needs to be relocated to the
				// correct layer if it is not already there.
				removeHyperedgeFromLayer(edge->getLayer(), edge);
				addHyperedgeToLayer(k, edge, out_altered_layers);
			}
		}
		else {
			splitLongEdge(edge, out_new_layers, out_altered_layers); // Already handles dissolving any stale segments before rebuilding.
		}
	}

	bool Hypergraph::relocateAndMinimize(const std::vector<NodePtr>& nodes, std::set<int>* out_altered_layers, int sifting_rounds, LayerSpan touched) {
		if (!relocateNodes(nodes, &touched, out_altered_layers)) return false;
		std::vector<Node*> affected;
		for (const auto& n : nodes) affected.push_back(n.get());
		minimizeCrossings(sifting_rounds, touched.min, touched.max, affected);
		return true;
	}

	// ============================================================================
	// Layer queries
	// ============================================================================
	int Hypergraph::getLayerCount() const {
		return static_cast<int>(layers_.size());
	}

	const std::map<int, LayerData>& Hypergraph::getLayers() const {
		return layers_;
	}

	const LayerData& Hypergraph::getLayerData(int layer) const {
		auto it = layers_.find(layer);
		if (it != layers_.end()) {
			return it->second;
		}
		static const LayerData empty_layer{};
		return empty_layer;
	}

	// ============================================================================
	// Connection addition management
	// ============================================================================
	// A hyperedge built to carry on (part of) an existing connection keeps that
	// connection's line style, and the uncertain marks of the nodes it still holds.
	static void inheritLineStyle(const HyperedgePtr& to, const HyperedgePtr& from) {
		if (!to || !from) return;
		// Dashed as a whole stays so, even at ends the new hyperedge adds.
		to->setContinuous(!from->allEndsUncertain());
		if (from->allEndsUncertain()) return;
		for (const auto& s : to->getSources())
			if (from->isSourceUncertain(s.get())) to->setSourceUncertain(s, true);
		for (const auto& t : to->getTargets())
			if (from->isTargetUncertain(t.get())) to->setTargetUncertain(t, true);
	}

	NodePtr Hypergraph::createNode(const NodeAttributes& attributes, int layer, int layer_position, const NodePtr& parent, std::set<int>* out_altered_layers) {
		if (layer < -1) {
			throw std::invalid_argument(text(LogicText::tr("El nivel indicado no es válido.")));
		}
		const int depth_rule_layer = parent ? parent->getLayer() + 1 : 0;
		if (parent && layer < depth_rule_layer) {
			throw std::logic_error(text(LogicText::tr("La caja no puede quedar al mismo nivel ni por encima de una caja de la que cuelga.")));
		}

		NodePtr node = std::make_shared<Node>(attributes);
		stamp(*node);
		all_nodes_.push_back(node);

		if (layer == -1 && !layers_.empty()) {
			// A new shallowest layer: every layer number is incremented by 1 and the node takes
			// layer 0. The former roots keep their place at layer 1 through a desired layer.
			renumberLayersFrom(0);
			for (const auto& root : layers_.at(1).nodes) {
				root->setDesiredLayer(1);
			}
			layer = 0;
		}
		else if (layer == -1 || layers_.empty()) {
			layer = 0;
		}
		else if (layer > prev(layers_.end())->first) {
			// Past the deepest layer: the node opens a new deepest one (never leaving a gap).
			layer = prev(layers_.end())->first + 1;
		}

		addNodeToLayer(layer, layer_position, node);
		if (layer != depth_rule_layer) {
			node->setDesiredLayer(layer);
		}

		bool new_dummies = false;
		if (parent) {
			const auto& edge = createHyperedge({ parent }, { node }, -1); // layer -1: placed just below.
			settleEdgePlacement(edge, nullptr, out_altered_layers);
			new_dummies = layer > depth_rule_layer;
		}

		if (layer_position == -1) {
			// No specific position requested, so we will insert it at the less disruptive position
			// in the layer. A long edge also brings new dummy nodes along, which need a place too:
			// they sit between the parent and the node, and nothing else changed.
			if (new_dummies) minimizeCrossings(3, parent->getLayer() + 1, node->getLayer(), { node.get() });
			else             minimizeCrossingsForNodes({ node.get() }, node->getLayer(), node->getLayer());
		}
		else {
			keepEquivalencesTogether(layer); // a position inside a chain goes to its nearer end
		}

		return node;
	}

	NodePtr Hypergraph::createParent(const NodeAttributes& attributes, const NodePtr& child, std::set<int>* out_altered_layers) {
		if (!child) {
			throw std::invalid_argument(text(LogicText::tr("La caja hija no puede ser nula al crear una caja padre.")));
		}
		NodePtr node = std::make_shared<Node>(attributes);
		stamp(*node);
		all_nodes_.push_back(node);
		addNodeToLayer(std::max(child->getLayer()-1, 0), -1, node);
		HyperedgePtr edge = createHyperedge({ node }, { child }, -1); // layer -1: not placed yet, nothing to report here.
		if (child->getLayer() == 0) {
			// The child will for sure need to be relocated and the parent will be placed in layer 0.
			relocateNodes({ child }, nullptr, out_altered_layers);
			// We needed to relocate, so we will apply crossing minimization globally from
			// layer 0 to the deepest layer, since the disruption is global. Also, the relocation
			// will have assigned the new edge to a layer, so we don't need to do it here.
			minimizeCrossings(10, 0, -1, { child.get() });
		}
		else {
			// No relocation will be needed. The parent is located in the inmediate upper layer.
			// The edge is guaranteed to be short.
			node->setDesiredLayer(child->getLayer() > 1 ? child->getLayer() - 1 : -1);
			settleEdgePlacement(edge, nullptr, out_altered_layers);
			minimizeCrossingsForNodes({ node.get() }, node->getLayer(), node->getLayer());
		}
		return node;
	}

	NodePtr Hypergraph::createNodeInEdge(const NodeAttributes& attributes, const HyperedgePtr& edge, std::set<int>* out_altered_layers) {
		if (!edge) return nullptr;
		NodePtr node = std::make_shared<Node>(attributes);
		stamp(*node);
		all_nodes_.push_back(node);

		// Snapshot sources and targets before modifying.
		auto sources = edge->getSources();
		auto targets = edge->getTargets();
		int edge_layer = edge->getLayer();

		// Removing all sources triggers edge removal and also handles the connection rewiring
		std::unordered_set<Node*> sources_set;
		int node_layer = 0;
		int min_layer = std::numeric_limits<int>::max();
		for (const auto& s : sources) {
			sources_set.insert(s.get());

			if (s->getLayer() + 1 > node_layer)
				node_layer = s->getLayer() + 1;

			if (s->getLayer() + 1 < min_layer)
				min_layer = s->getLayer() + 1;
		}
		// This removes every source of 'edge', so it dissolves the whole edge — exempt from
		// reporting on its own; the two brand-new replacement edges below report for themselves.
		// The layers its dummies leave empty are not closed up: the two new edges cross them
		// again, and closing them would move the boxes below up for nothing (the sources too,
		// away from the layers read above).
		removeSourcesFromHyperedge(edge, sources_set, false, nullptr, false);
		LayerSpan touched;
		touched.add(min_layer);
		addNodeToLayer(node_layer, -1, node, &touched);

		if (edge_layer >= 0) {
			// If it was short, the two new edges will also be short
			inheritLineStyle(createHyperedge(sources, { node }, edge_layer, out_altered_layers), edge);
			const auto& new_edge = createHyperedge({ node }, targets, edge_layer + 1, out_altered_layers);
			inheritLineStyle(new_edge, edge);
			relocateNodes(new_edge->getTargets(), &touched, out_altered_layers); // Relocate the targets to one layer down
		}
		else {
			const auto& new_edge_1 = createHyperedge(sources, { node }, -1);
			inheritLineStyle(new_edge_1, edge);
			settleEdgePlacement(new_edge_1, &touched, out_altered_layers);

			const auto& new_edge_2 = createHyperedge({ node }, targets, -1);
			inheritLineStyle(new_edge_2, edge);
			if (!relocateNodes(new_edge_2->getTargets(), &touched, out_altered_layers)) {
				settleEdgePlacement(new_edge_2, &touched, out_altered_layers);
			}
		}

		// Everything is in place: only now are the layers still empty closed up.
		cleanUp(&touched, out_altered_layers);

		// Apply crossing minimization to the new node and all possible new dummy nodes created by splitting the edge
		// or as a consequence of relocating the targets. We will decrease the number of sifting rounds by the purpose
		// of preserving the mental map as much as possible, while obviously minimizing crossings as well.
		minimizeCrossings(3, touched.min, touched.max, { node.get() });
		return node;
	}

	NodePtr Hypergraph::createNodeNextTo(const NodeAttributes& attributes, const NodePtr& node, bool left) {
		if (!node) return nullptr;
		NodePtr new_node = std::make_shared<Node>(attributes);
		stamp(*new_node);
		all_nodes_.push_back(new_node);

		int layer = node->getLayer();
		const auto& layer_nodes = layers_.at(layer).nodes;

		// Next to a chain means next to its end on that side: nothing goes in between.
		const auto equivalents = equivalentNodes(node);
		const NodePtr& neighbour = left ? equivalents.front() : equivalents.back();

		int position = -1;
		for (size_t i = 0; i < layer_nodes.size(); i++) {
			if (layer_nodes[i] == neighbour) {
				position = left ? static_cast<int>(i) : static_cast<int>(i) + 1;
				break;
			}
		}
		if (position < 0) {
			throw std::logic_error("Node is not registered in its own layer.");
		}

		addNodeToLayer(layer, position, new_node);

		if (layer != 0) new_node->setDesiredLayer(layer);

		return new_node;
	}

	NodePtr Hypergraph::createSource(const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge, std::set<int>* out_altered_layers) {
		if (!edge) return nullptr;
		if (edge->getSources().empty() || edge->getTargets().empty()) {
			// Every edge reachable through the public API always has both, by construction (any edge
			// that loses its last source or target is dissolved immediately) — this should be
			// unreachable. Throwing rather than silently handling it turns a violated invariant
			// elsewhere into an immediate, debuggable failure instead of a corrupted layer placement.
			throw std::logic_error("Edge must already have at least one source and one target.");
		}

		NodePtr node = std::make_shared<Node>(attributes);
		stamp(*node);
		all_nodes_.push_back(node);

		int layer_before = edge->getLayer();
		edge->addSource(node);
		int node_layer = INT_MAX;
		for (const auto& t : edge->getTargets()) {
			if (t->getLayer() - 1 < node_layer) node_layer = t->getLayer() - 1;
			t->addParent(node);
			node->addChild(t);
		}

		// node_layer is guaranteed >= 0 here: every target already has at least one parent (an
		// existing source of edge), so every target's layer is already >= 1 by the depth rule.
		addNodeToLayer(node_layer, layer_position, node);
		if (node_layer != 0) node->setDesiredLayer(node_layer);

		settleEdgePlacement(edge, nullptr, out_altered_layers);

		if (out_altered_layers && layer_before >= 0 && edge->getLayer() == layer_before) {
			out_altered_layers->insert(layer_before);
		}
		minimizeCrossingsForNodes({ node.get() }, node->getLayer(), node->getLayer());
		return node;
	}

	NodePtr Hypergraph::createTarget(const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge, std::set<int>* out_altered_layers) {
		if (!edge) return nullptr;
		NodePtr node = std::make_shared<Node>(attributes);
		stamp(*node);
		all_nodes_.push_back(node);

		int layer_before = edge->getLayer();
		edge->addTarget(node);
		int node_layer = 0;
		for (const auto& s : edge->getSources()) {
			if (s->getLayer() + 1 > node_layer) node_layer = s->getLayer() + 1;
			s->addChild(node);
			node->addParent(s);
		}

		// Place the target in the shallowest possible layer
		addNodeToLayer(node_layer, layer_position, node);

		// Analogously to the createSource case, if the edge was short it will
		// continue being short and if it was long, the resplitting won't create
		// any new dummies or segments.
		settleEdgePlacement(edge, nullptr, out_altered_layers);

		// Same as createSource: adding a new target very commonly leaves the edge short at exactly
		// the same layer (the new target lands right where the existing ones already are), which
		// addHyperedgeToLayer's dedup check would otherwise silently swallow.
		if (out_altered_layers && layer_before >= 0 && edge->getLayer() == layer_before) {
			out_altered_layers->insert(layer_before);
		}
		minimizeCrossingsForNodes({ node.get() }, node->getLayer(), node->getLayer());
		return node;
	}

	HyperedgePtr Hypergraph::addConnection(const NodePtr& parent, const NodePtr& child, std::set<int>* out_altered_layers) {
		if (!child || !parent) return nullptr;
		if (child == parent) {
			throw std::invalid_argument(text(LogicText::tr("Una caja no puede conectarse consigo misma.")));
		}

		// Check for possible regroupings, that is, the parent and child are 
		// already linked through some hyperedge and this function call is a
		// way for them to be linked by a binary hyperedge. The hyperedge that
		// links them will suffer modifications and (at most) two other hyperedges
		// will be created: the one that links parent and child directly and possibly
		// another one from the already existing hyperedge sources (without the parent)
		// to the child. Note that this scenario has nothing to do with adding a 
		// connection but regrouping the ones already established. It is readily seen
		// that neither cycles nor relocations can occur. 
		bool already_connected = false;
		for (const auto& p : child->getParents()) {
			if (p == parent) {
				already_connected = true;
				break;
			}
		}

		if (already_connected) {
			// Find the specific hyperedge that links them (guaranteed to exist and be unique).
			for (const auto& [edge, _] : all_hyperedges_) {
				if (!edge->containsSource(parent) || !edge->containsTarget(child)) continue;

				std::vector<NodePtr> remaining_sources;
				std::vector<NodePtr> remaining_targets;
				for (const auto& source : edge->getSources()) {
					if (source != parent) remaining_sources.push_back(source);
				}
				for (const auto& target : edge->getTargets()) {
					if (target != child) remaining_targets.push_back(target);
				}

				if (remaining_sources.empty() && remaining_targets.empty()) {
					// Nothing to do, the connection already exists in the diagram
					throw std::logic_error(text(LogicText::tr("Esta conexión ya existe en el esquema.")));
				}
				// The new edges below cross the layers this leaves empty again: they are closed
				// up (cleanUp) only once the new edges are placed.
				else if (remaining_sources.empty()) {
					// Remove target from edge and create a new one that links parent and child
					removeTargetsFromHyperedge(edge, { child.get() }, false, out_altered_layers, false);
				}
				else {
					// Remove source from edge and create a new one that links parent and child
					removeSourcesFromHyperedge(edge, { parent.get() }, false, out_altered_layers, false);
				}

				auto new_edge = createHyperedge({ parent }, { child }, -1);
				inheritLineStyle(new_edge, edge);
				settleEdgePlacement(new_edge, nullptr, out_altered_layers);

				HyperedgePtr new_edge2;
				if (!remaining_sources.empty() && !remaining_targets.empty()) {
					// If there are both remaining sources and targets, the previous removeSources call
					// removed the connection between parent and remaining targets, so we reinstate it.
					new_edge2 = createHyperedge({ parent }, remaining_targets, -1);
					inheritLineStyle(new_edge2, edge);
					settleEdgePlacement(new_edge2, nullptr, out_altered_layers);
				}

				cleanUp(nullptr, out_altered_layers);
				minimizeIfSplit(new_edge);
				if (new_edge2) minimizeIfSplit(new_edge2);
				return new_edge;
			}
		}

		//  Check for redundancy connections (the child already has this parent in its ancestry)
		if (parentIsInAncestors({ child }, parent)) {
			throw std::logic_error(text(LogicText::tr("Esta conexión ya existe en el esquema.")));
		}
		// Temporarily add the connection and check for cycles
		child->addParent(parent);
		parent->addChild(child);

		if (checkCycles(child)) {
			// Rollback
			child->removeParent(parent);
			parent->removeChild(child);

			throw std::logic_error(text(LogicText::tr("Añadir esta conexión crearía un ciclo en el esquema.")));
		}

		// Now, after we know that no cycles are added, we can safely add the connection.
		// First, remove possible pre-existing connections which are now redundant due to
		// the transitive property of any order relation.
		// Explanation: if we have a set X with a partial order <, 
		// and we add a new relation a < b, then we automatically obtain:
		//   - For any x in X, if x < a then we also have x < b (transitivity).
		//   - For any y in X, if b < y then we also have a < y (transitivity).
		// Therefore, any preexisting connection x < y where x < a and b < y would now be redundant 
		// and can be removed without losing any information about the partial order.
		//
		// Tracks the shallowest layer touched by any node placement across this whole operation —
		// the single accumulator throughout, never a separate return value or snapshot.
		LayerSpan touched;
		removeTransitiveConnections({ parent }, { child }, nullptr, &touched, out_altered_layers);

		int parent_layer = parent->getLayer();
		int child_layer = child->getLayer();
		HyperedgePtr edge;
		if (parent_layer == child_layer - 1) {
			// Easiest case: just add the new hyperedge and update the layer data
			edge = createHyperedge({ parent }, { child }, parent_layer, out_altered_layers);
		}
		else if (parent_layer < child_layer) {
			// The parent is in a layer above the child, so the child's layer does not need to be updated, but we need 
			// to add the new hyperedge, split it and add the necessary dummy nodes in the intermediate layers.
			edge = createHyperedge({ parent }, { child }, -1);

			bool outside_disruption = (!touched.empty());

			// This edge is guaranteed to be long here, so settleEdgePlacementAndCollectDummies will always
			// split it and gather the new dummy nodes for us.
			std::vector<Node*> nodes_to_minimize;
			int min_layer = INT_MAX, max_layer = 0;
			settleEdgePlacementAndCollectDummies(edge, nodes_to_minimize, min_layer, max_layer, true, &touched, out_altered_layers);

			if (outside_disruption) {
				// We needed to remove some redundant connections, which lead to the creation of new dummy nodes
				// in between the layers. Therefore, at this point, we run global sifting over the touched range.
				// This case is less disruptive than the worst case, since fewer nodes are affected by the change,
				// so we will allow fewer rounds of sifting.
				minimizeCrossings(3, touched.min, touched.max, { parent.get(), child.get() });
			}
			else {
				// If no new dummy nodes were created when removing redudant connections, then we only need to minimize 
				// crossings for the new dummy nodes created by splitting the edge.
				minimizeCrossingsForNodes(nodes_to_minimize, parent_layer + 1, child_layer - 1);
			}
		}
		else {
			// Worst case: the child layer needs to be updated. This automatically implies that the new layer
			// number is the parent_layer + 1 and this should propagate down to all the descendants of the child.
			edge = createHyperedge({ parent }, { child }, parent_layer, out_altered_layers);

			// We run global sifting over everything the relocation placed (and the transitive removals before
			// it). Since this operation is quite disruptive, we allow more rounds of sifting.
			relocateAndMinimize({ child }, out_altered_layers, 10, touched);
		}
		return edge;
	}

	void Hypergraph::addSourceToEdge(const HyperedgePtr& edge, const NodePtr& source, std::set<int>* out_altered_layers) {
		if (!edge || edge->isSegment() || !source) return;

		const auto targets = edge->getTargets();
		for (const auto& t : targets) {
			if (t == source) {
				throw std::logic_error(text(LogicText::tr("Una caja no puede conectarse consigo misma.")));
			}
		}
		if (edge->containsSource(source)) {
			throw std::logic_error(text(LogicText::tr("La caja ya está por encima en esta conexión.")));
		}

		// Even though some connections might be redundant, they can also encode an intention
		// of grouping the sources and targets in a different manner. 
		std::unordered_set<Node*> already_linked_targets;
		std::vector<HyperedgePtr> affected_edges;
		for (const auto& [hyperedge, _] : all_hyperedges_) {
			if (!hyperedge->containsSource(source)) continue;
			bool already_added = false;
			for (const auto& t : targets) {
				if (hyperedge->containsTarget(t)) {
					already_linked_targets.insert(t.get());
					if (!already_added) {
						affected_edges.push_back(hyperedge);
						already_added = true;
					}
				}
			}
		}

		// The targets it already reaches directly are only regrouped; any other one it
		// already reaches (through other boxes) would be a redundant connection.
		std::vector<NodePtr> new_targets;
		for (const auto& t : targets)
			if (!already_linked_targets.count(t.get())) new_targets.push_back(t);
		if (parentIsInAncestors(new_targets, source)) {
			throw std::logic_error(text(LogicText::tr("Esta conexión ya existe en el esquema.")));
		}

		// Temporarily add the source and check for cycles
		for (const auto& t : targets) {
			if (already_linked_targets.count(t.get()) == 0) {
				source->addChild(t);
				t->addParent(source);
			}
		}

		if (checkCycles(source)) {
			// Rollback
			for (const auto& t : targets) {
				if (already_linked_targets.count(t.get()) == 0) {
					source->removeChild(t);
					t->removeParent(source);
				}
			}
			throw std::logic_error(text(LogicText::tr("Añadir esta conexión crearía un ciclo en el esquema.")));
		}

		// Tracks the shallowest layer touched by any node placement (new dummies, relocations)
		// across this whole operation so that minimize crossings can be performed wisely.
		LayerSpan touched;

		// Now we know that no cycles are added, we can safely add the connection.
		if (!affected_edges.empty()) {
			// Remove the source from the affected hyperedges.
			for (const auto& hyperedge : affected_edges) {
				// We will relocate later, so we avoid it here. Since there is no relocation.
				// The layers left empty are closed up once the new edges below are placed.
				removeSourcesFromHyperedge(hyperedge, { source.get() }, false, out_altered_layers, false);
			}

			// Now, reinstate the connections from the source to the affected targets since they were removed in the previous step.
			for (Node* t : inCreationOrder(already_linked_targets)) {
				source->addChild(t->shared_from_this());
				t->addParent(source);
			}

			// For each affected hyperedge, create a new hyperedge with those targets which
			// are not present in the edge to which the source is added
			std::vector<HyperedgePtr> new_edges;
			for (const auto& hyperedge : affected_edges) {
				std::vector<NodePtr> remaining_targets;
				for (const auto& target : hyperedge->getTargets()) {
					if (!already_linked_targets.count(target.get())) {
						remaining_targets.push_back(target);
					}
				}

				if (!remaining_targets.empty()) {
					// Add a new hyperedge with the remaining targets from affected hyperedges from the source.
					// This avoids data loss since the source was removed from those hyperedges before.
					HyperedgePtr new_edge = createHyperedge({ source }, remaining_targets, -1);
					inheritLineStyle(new_edge, hyperedge);
					settleEdgePlacement(new_edge, nullptr, out_altered_layers);
					new_edges.push_back(new_edge);
				}
			}

			// Since all dummy nodes created will be located minimizing crossings,
			// their layers should not affect the touched range.
			cleanUp(nullptr, out_altered_layers);
			for (const auto& new_edge : new_edges) minimizeIfSplit(new_edge);
		}

		// Remove any pre-existing connections which are now redundant.
		removeTransitiveConnections({ source }, targets, nullptr, &touched, out_altered_layers);

		// Special care, the previous call could have removed the edge from the hypergraph
		// if all sources where ancestors of source. So we may have to readd it.
		all_hyperedges_[edge]; // This does nothing or reinstates the edge in the hypergraph.

		int edge_layer_before = edge->getLayer();
		edge->addSource(source);

		if (!relocateNodes(targets, &touched, out_altered_layers)) {
			// No targets need to be relocated. But this edge could have some ancestors of the new source
			// as sources, which have been removed in the removeTransitiveConnections call, so the new edge
			// could be long or short depending on the case.
			bool outside_disruption = (!touched.empty());

			std::vector<Node*> nodes_to_minimize;
			int min_layer = INT_MAX, max_layer = 0;
			int k = settleEdgePlacementAndCollectDummies(edge, nodes_to_minimize, min_layer, max_layer, true, &touched, out_altered_layers);

			// If the edge stays short at exactly the layer it was already registered at,
			// addHyperedgeToLayer's dedup check silently no-ops and never reports it — but the
			// edge just gained a source, so its span changed regardless of registration.
			if (out_altered_layers && edge_layer_before >= 0 && edge->getLayer() == edge_layer_before) {
				out_altered_layers->insert(edge_layer_before);
			}

			if (k < 0 && outside_disruption) {
				touched.add(min_layer + 1);
				touched.add(max_layer);
			}
			else if (k < 0) {
				// No outside disruption: this edge's own new dummies are the only thing that needs attention.
				minimizeCrossingsForNodes(nodes_to_minimize, min_layer, max_layer);
			}

			if (outside_disruption) {
				// touched already reflects everything merged in above: outside disruption plus
				// (if k < 0) this edge's own footprint, so it's used directly as the final range.
				minimizeCrossings(3, touched.min, touched.max, { source.get() });
			}
		}
		else {
			if (out_altered_layers && edge_layer_before >= 0 && edge->getLayer() == edge_layer_before) {
				out_altered_layers->insert(edge_layer_before);
			}
			// The targets were relocated by the test above: sift what it placed.
			minimizeCrossings(10, touched.min, touched.max, { source.get() });
		}
	}
	
	void Hypergraph::addTargetToEdge(const HyperedgePtr& edge, const NodePtr& target, std::set<int>* out_altered_layers) {
		if (!edge || edge->isSegment() || !target) return;

		const auto& sources = edge->getSources();
		int parents_layer = 0;
		for (const auto& s : sources) {
			if (s == target) {
				throw std::logic_error(text(LogicText::tr("Una caja no puede conectarse consigo misma.")));
			}
			if (s->getLayer() > parents_layer) {
				parents_layer = s->getLayer();
			}
		}
		if (edge->containsTarget(target)) {
			throw std::logic_error(text(LogicText::tr("La caja ya está por debajo en esta conexión.")));
		}

		// Even though some connections might be redundant, they can also encode an
		// intention of grouping the sources and targets in a different manner. 
		std::unordered_set<Node*> already_linked_sources;
		std::vector<HyperedgePtr> affected_edges;
		for (const auto& [hyperedge, _] : all_hyperedges_) {
			if (!hyperedge->containsTarget(target)) continue;
			bool already_added = false;
			for (const auto& s : sources) {
				if (hyperedge->containsSource(s)) {
					already_linked_sources.insert(s.get());
					if (!already_added) {
						affected_edges.push_back(hyperedge);
						already_added = true;
					}
				}
			}
		}

		// The sources that already reach it directly are only regrouped; any other one
		// that already reaches it (through other boxes) would be a redundant connection.
		std::vector<NodePtr> new_sources;
		for (const auto& s : sources)
			if (!already_linked_sources.count(s.get())) new_sources.push_back(s);
		if (childIsInDescendants(new_sources, target)) {
			throw std::logic_error(text(LogicText::tr("Esta conexión ya existe en el esquema.")));
		}

		// Temporarily add the target and check for cycles
		for (const auto& s : sources) {
			if (already_linked_sources.count(s.get()) == 0) {
				// This connection does not exist yet, so we need to add it temporarily.
				s->addChild(target);
				target->addParent(s);
			}
		}

		// If adding these connections has created a cycle, then it must be the case
		// that target is part of the cycle, so it suffices to check for cycles starting
		// there rather than checking the sources.
		if (checkCycles(target)) {
			// Rollback
			for (const auto& s : sources) {
				if (already_linked_sources.count(s.get()) == 0) {
					// This connection was not pre-existing, so we need to rollback.
					s->removeChild(target);
					target->removeParent(s);
				}
			}
			throw std::logic_error(text(LogicText::tr("Añadir esta conexión crearía un ciclo en el esquema.")));
		}

		// Tracks the shallowest layer touched by any node placement across this whole operation.
		// This way we will start minimizing crossings right where they need to be.
		LayerSpan touched;

		// Now that we know that no cycles are added, we can safely add the connection.
		if (!affected_edges.empty()) {
			// Remove the target from all the hyperedges in which it participates as so.
			for (const auto& hyperedge : affected_edges) {
				// We will relocate later, so we avoid it here. Since there is no relocation.
				// The layers left empty are closed up once the new edges below are placed.
				removeTargetsFromHyperedge(hyperedge, { target.get() }, false, out_altered_layers, false);
			}
			// Now, reinstate the connections from the target parents to the target since they were removed in the previous step.
			for (Node* s : inCreationOrder(already_linked_sources)) {
				s->addChild(target);
				target->addParent(s->shared_from_this());
			}

			// For each affected hyperedge, create a new hyperedge with those sources which
			// are not present in the edge to which the target is added.
			std::vector<HyperedgePtr> new_edges;
			for (const auto& hyperedge : affected_edges) {
				std::vector<NodePtr> remaining_sources;
				for (const auto& source : hyperedge->getSources()) {
					if (!already_linked_sources.count(source.get())) {
						remaining_sources.push_back(source);
					}
				}

				if (!remaining_sources.empty()) {
					// Add a new hyperedge with the remaining sources from affected hyperedges to the target.
					// This avoids data loss since the target was removed from those hyperedges before.
					HyperedgePtr new_edge = createHyperedge(remaining_sources, { target }, -1);
					inheritLineStyle(new_edge, hyperedge);
					settleEdgePlacement(new_edge, nullptr, out_altered_layers);
					new_edges.push_back(new_edge);
				}
			}

			// Since all dummy nodes created will be located minimizing crossings,
			// their layers should not affect the touched range.
			cleanUp(nullptr, out_altered_layers);
			for (const auto& new_edge : new_edges) minimizeIfSplit(new_edge);
		}

		HyperedgePtr replacement_edge = resolveOwnRedundantTargets(edge, target, &touched, out_altered_layers);
		bool edge_was_dissolved = (replacement_edge != nullptr);

		// As before, we need to remove any other, unrelated pre-existing connections which are now
		// redundant. We must exclude `replacement_edge`, if one was created above, from this scan: it
		// exactly represents the connection currently being added, and would otherwise be found and
		// destroyed by this generic check as a trivial self-match.
		removeTransitiveConnections(sources, { target }, replacement_edge, &touched, out_altered_layers);

		int edge_layer_before = edge->getLayer();
		if (!edge_was_dissolved) {
			edge->addTarget(target);
		}

		if (parents_layer + 1 > target->getLayer()) {
			// The target is shallower than its new parents allow, so it (and what hangs from it) moves down.
			relocateNodes({ target }, &touched, out_altered_layers);
			if (out_altered_layers && !edge_was_dissolved && edge_layer_before >= 0 && edge->getLayer() == edge_layer_before) {
				out_altered_layers->insert(edge_layer_before);
			}
			minimizeCrossings(10, touched.min, touched.max, { target.get() });
		}
		else {
			bool outside_disruption = (!touched.empty());

			if (!edge_was_dissolved) {
				std::vector<Node*> nodes_to_minimize;
				int min_layer = INT_MAX, max_layer = 0;
				int k = settleEdgePlacementAndCollectDummies(edge, nodes_to_minimize, min_layer, max_layer, true, &touched, out_altered_layers);

				if (out_altered_layers && edge_layer_before >= 0 && edge->getLayer() == edge_layer_before) {
					out_altered_layers->insert(edge_layer_before);
				}

				if (k < 0 && outside_disruption) {
					touched.add(min_layer + 1);
					touched.add(max_layer);
				}
				else if (k < 0) {
					// No outside disruption: this edge's own new dummies are the only thing that needs attention.
					minimizeCrossingsForNodes(nodes_to_minimize, min_layer, max_layer);
				}
			}

			if (outside_disruption) {
				// touched already reflects everything merged in above: outside disruption plus
				// (if k < 0) this edge's own footprint, so it's used directly as the final range.
				minimizeCrossings(3, touched.min, touched.max, { target.get() });
			}
		}
	}

	// ============================================================================
	// Removal management
	// ============================================================================
	void Hypergraph::removeNode(const NodePtr& node, std::set<int>* out_altered_layers) {
		if (!node) return;

		const auto parents = node->getParents();
		const auto children = node->getChildren();

		// Its equivalents stay equivalent among themselves, and may go back up once it is gone.
		const std::vector<NodePtr> former_equivalents = leaveEquivalence(node);

		// Snapshot the hyperedges before modifying them.
		HyperedgeMap snapshot = all_hyperedges_;

		if (children.empty()) {
			// If it has no children, just remove all connections in which this node 
			// participates, which must be as a target since it has no children.
			for (const auto& [edge, _] : snapshot) {
				if (edge->containsTarget(node)) {
					removeTargetsFromHyperedge(edge, { node.get() }, false, out_altered_layers); // No relocation will be needed
				}
			}
		}
		else {
			if (parents.empty()) {
				// If it has no parents but has children, just remove it from source in all
				// conections in which it participates as so and relocate the targets accordingly.
				std::unordered_set<Node*> relocations; // for quick lookup
				std::vector<NodePtr> relocations_vec; // to avoid copying the nodes when we need to relocate them later on.
				for (const auto& [edge, _] : snapshot) {
					if (edge->containsSource(node)) {
						auto targets = edge->getTargets(); // Snapshot the targets before modifying the edge.
						removeSourcesFromHyperedge(edge, { node.get() }, false, out_altered_layers); // We will relocate at the very end.
						for (const auto& t : targets) {
							if (relocations.insert(t.get()).second) {
								relocations_vec.push_back(t);
							}
						}
					}
				}

				relocateAndMinimize(relocations_vec, out_altered_layers);
			}
			else {
				// If it has both parents and children, the parents need to assume the connections 
				// to the children to avoid losing information.

				// First, remove it from targets and sources. In both cases, we avoid early relocation
				// since more updates will come after. Nor are the layers left empty closed up yet: the
				// connections from the parents to the children below may cross them again.
				for (const auto& [edge, _] : snapshot) {
					if (edge->containsSource(node)) {
						removeSourcesFromHyperedge(edge, { node.get() }, false, out_altered_layers, false);
					}

					if (edge->containsTarget(node)) {
						removeTargetsFromHyperedge(edge, { node.get() }, false, out_altered_layers, false);
					}
				}

				// Each parent takes on the children it can no longer reach another way: a child
				// still below it through some other box (a diamond p -> v -> c, p -> w -> c) needs
				// no connection of its own, which would only repeat what the diagram already says
				// (a Harris matrix shows no implied connection). Parents that need the same
				// children share one connection, as all of them did before; they are grouped in
				// the order of `parents` and `children`, so the result does not depend on memory
				// addresses.
				std::vector<std::pair<std::vector<NodePtr>, std::vector<NodePtr>>> groups; // (parents, children)
				for (const auto& p : parents) {
					const auto below = p->getAllDescendants();
					std::vector<NodePtr> needed;
					for (const auto& c : children)
						if (!below.count(c.get())) needed.push_back(c);
					if (needed.empty()) continue;
					auto group = std::find_if(groups.begin(), groups.end(),
						[&](const auto& g) { return g.second == needed; });
					if (group == groups.end()) groups.push_back({ { p }, std::move(needed) });
					else group->first.push_back(p);
				}
				std::vector<HyperedgePtr> new_edges;
				for (const auto& [group_parents, group_children] : groups)
					new_edges.push_back(createHyperedge(group_parents, group_children, -1));

				// Every new connection is placed before anything closes up a layer (the relocation
				// below does, and so does the cleanUp after it), and the node leaves its layer.
				for (const auto& edge : new_edges) settleEdgePlacement(edge, nullptr, out_altered_layers);
				all_nodes_.erase(std::remove(all_nodes_.begin(), all_nodes_.end(), node), all_nodes_.end());
				removeNodeFromLayer(node->getLayer(), node);

				// Every child lost a parent, so any of them may move up. A relocation re-settles
				// (and sifts below) the connections of the boxes it moves; the others are sifted
				// on their own, as when they were placed.
				std::vector<HyperedgePtr> in_place;
				for (const auto& edge : new_edges) {
					bool moves = false;
					for (const auto& t : edge->getTargets()) moves = moves || resolveTargetLayer(t) != t->getLayer();
					if (!moves) in_place.push_back(edge);
				}
				LayerSpan touched;
				const bool relocated = relocateNodes(children, &touched, out_altered_layers);
				cleanUp(&touched, out_altered_layers);

				// Only now, with every layer in place, are crossings minimized.
				if (relocated) {
					std::vector<Node*> affected;
					for (const auto& c : children) affected.push_back(c.get());
					minimizeCrossings(10, touched.min, touched.max, affected);
				}
				for (const auto& edge : in_place) minimizeIfSplit(edge);
			}
		}

		// Finally, remove the node from the graph and from its layer.
		all_nodes_.erase(std::remove(all_nodes_.begin(), all_nodes_.end(), node), all_nodes_.end());
		removeNodeFromLayer(node->getLayer(), node);
		cleanUp();
		relocateAndMinimize(former_equivalents, out_altered_layers);
	}

	void Hypergraph::removeConnection(const NodePtr& parent, const NodePtr& child, std::set<int>* out_altered_layers) {
		if (!parent || !child) return;

		// Check that the connection actually exists before trying to remove it.
		bool is_parent = false;
		for (const auto& p : child->getParents()) {
			if (p == parent) {
				is_parent = true;
				break;
			}
		}

		if (!is_parent) {
			throw std::logic_error(text(LogicText::tr("La conexión indicada no existe en el esquema.")));
		}

		// Snapshot before modifying
		HyperedgeMap snapshot = all_hyperedges_;

		for (const auto& [edge, _] : snapshot) {
			if (edge->containsSource(parent) && edge->containsTarget(child)) {
				auto remaining_sources = edge->getSources();
				remaining_sources.erase(std::remove(remaining_sources.begin(), remaining_sources.end(), parent), remaining_sources.end());
				// With sources left, a new edge takes their connection to the child below: the
				// layers left empty are closed up only once it is placed.
				removeTargetsFromHyperedge(edge, { child.get() }, false, out_altered_layers, remaining_sources.empty());
				if (remaining_sources.empty()) {
					// The child may move up (a leaf too: its new layer is sifted, not just left
					// where choosePositionForRelocatedNode guessed).
					relocateAndMinimize({ child }, out_altered_layers);
					return;
				}

				const auto& new_edge = createHyperedge(remaining_sources, { child }, -1);
				inheritLineStyle(new_edge, edge);
				// The relocation re-settles new_edge (it reaches the child) and closes up the layers
				// left empty before it sifts, so its dummies are sifted too.
				if (!relocateAndMinimize({ child }, out_altered_layers)) {
					settleEdgePlacement(new_edge, nullptr, out_altered_layers);
					cleanUp(nullptr, out_altered_layers);
					// If the new edge is long, place its new dummy nodes.
					minimizeIfSplit(new_edge, /*include_real_sources=*/false);
				}
				return; // There cannot be any other edge connecting the same parent and child, so we may stop after the first one.
			}
		}
	}

	static bool allSourcesDead(const HyperedgePtr& seg, const std::unordered_set<Node*>& dead_dummies, const std::unordered_set<Node*>& removed_sources)
	{
		for (const auto& s : seg->getSources()) {
			if (dead_dummies.count(s.get()))  continue;
			if (removed_sources.count(s.get())) continue;
			return false;
		}
		return true;
	}

	void Hypergraph::removeSourcesFromHyperedge(const HyperedgePtr& original_edge, const std::unordered_set<Node*>& sources_to_remove, bool relocation, std::set<int>* out_altered_layers, bool clean_up)
	{
		if (sources_to_remove.empty() || original_edge->isSegment()) return;

		for (Node* s : sources_to_remove) {
			if (!original_edge->containsSource(s->shared_from_this())) {
				throw std::logic_error(text(LogicText::tr("La conexión indicada no existe en el esquema.")));
			}
		}

		for (Node* s : sources_to_remove)
			original_edge->removeSource(s->shared_from_this());

		// Also remove real parent/child links on the real nodes.
		for (const auto& t : original_edge->getTargets()) {
			for (Node* s : sources_to_remove) {
				s->removeChild(t);
				t->removeParent(s->shared_from_this());
			}
		}

		if (original_edge->getSources().empty()) {
			// Edge has no sources left — dissolve everything. Whole-edge removal never counts
			// as an altered layer, regardless of how many sources/targets it used to span.
			dissolveSegments({ original_edge.get() });
			all_hyperedges_.erase(original_edge);
			if (original_edge->getLayer() >= 0) {
				removeHyperedgeFromLayer(original_edge->getLayer(), original_edge);
			}

			if (relocation) relocateAndMinimize(original_edge->getTargets(), out_altered_layers);
			if (clean_up) cleanUp();
			return;
		}

		if (all_hyperedges_[original_edge].empty()) {
			// The edge was already short and stays short: no segment/layer restructuring needed,
			// but it just lost a source while remaining registered at its existing layer, which
			// is exactly the kind of change that can shift its span and affect that layer's MIP.
			if (out_altered_layers && original_edge->getLayer() >= 0) {
				out_altered_layers->insert(original_edge->getLayer());
			}
			return;
		}
		int k = edgeIsShort(original_edge);
		if (k >= 0) {
			// The edge is now short. The targets don't update their layer, since the remaining
			// sources are in the immediate shallower layer.
			collapseToShortLayer(original_edge, k, out_altered_layers);
			if (clean_up) cleanUp();
			return;
		}

		// Group segments by layer for up-bottom traversal.
		// Dead targets propagate downwards: a dead real target kills the dummy below it, 
		// which may kill the segment below that and so on.
		std::map<int, HyperedgePtr> segs_by_layer;
		for (const auto& seg : all_hyperedges_[original_edge]) {
			segs_by_layer[seg->getLayer()] = seg;
		}

		// Track dead dummies and segments in an up-bottom manner.
		std::unordered_set<Node*> dead_dummies;
		std::unordered_set<Hyperedge*> dead_segments;
		for (auto& [layer, seg] : segs_by_layer) {
			size_t sources_before = seg->getSources().size();

			// The links go with the ends: a dummy below records its real sources
			// (and every dummy its dummy neighbours), and must forget the ones
			// that leave, or it keeps a link to a box that is no longer on the line.
			for (const auto& t : seg->getTargets()) {
				if (!t->isDummy()) continue;
				for (Node* s : sources_to_remove) t->removeParent(s->shared_from_this());
				for (Node* d : dead_dummies) t->removeParent(d->shared_from_this());
			}
			for (Node* d : dead_dummies)
				for (const auto& t : seg->getTargets()) d->removeChild(t);

			for (Node* s : sources_to_remove)
				seg->removeSource(s->shared_from_this());
			for (Node* d : dead_dummies)
				seg->removeSource(d->shared_from_this());

			bool lost_a_source = seg->getSources().size() != sources_before;

			if (allSourcesDead(seg, dead_dummies, sources_to_remove)) {
				// This whole segment is dead.
				dead_segments.insert(seg.get());

				// Any dummy targets of this segment are now dead too —
				// they were only reachable via this segment's sources.
				for (const auto& t : seg->getTargets())
					if (t->isDummy()) dead_dummies.insert(t.get());
			}
			else if (lost_a_source && out_altered_layers) {
				// Segment survives but its source set (and therefore its span) shrank.
				out_altered_layers->insert(layer);
			}
		}

		// Remove dead segments from LayerData and all_hyperedges_
		for (auto& [layer, seg] : segs_by_layer) {
			if (!dead_segments.count(seg.get())) continue;
			removeHyperedgeFromLayer(layer, seg);
		}
		auto& segments = all_hyperedges_[original_edge];
		segments.erase(
			std::remove_if(segments.begin(), segments.end(),
				[&](const HyperedgePtr& e) {
					return dead_segments.count(e.get()) > 0;
				}),
			segments.end());

		// Remove dead dummies from LayerData and all_nodes_. 
		std::map<int, std::unordered_set<Node*>> dead_by_layer;
		for (Node* d : dead_dummies)
			dead_by_layer[d->getLayer()].insert(d);

		for (const auto& [layer, nodes] : dead_by_layer)
			removeNodeFromLayer(layer, nodes);

		all_nodes_.erase(
			std::remove_if(all_nodes_.begin(), all_nodes_.end(),
				[&](const NodePtr& n) {
					return dead_dummies.count(n.get()) > 0;
				}),
			all_nodes_.end());

		// ----------------------------------------------------------------
		// Removed sources may have been the deepest parent of some 
		// targets, so those targets (and their descendants) may need
		// to relocate upward.
		// ----------------------------------------------------------------
		if (relocation) relocateAndMinimize(original_edge->getTargets(), out_altered_layers);
		if (clean_up) cleanUp();
	}

	static bool allTargetsDead(const HyperedgePtr& seg, const std::unordered_set<Node*>& dead_dummies, const std::unordered_set<Node*>& removed_targets)
	{
		for (const auto& t : seg->getTargets()) {
			if (dead_dummies.count(t.get()))    continue;
			if (removed_targets.count(t.get())) continue;
			return false;
		}
		return true;
	}

	void Hypergraph::removeTargetsFromHyperedge(const HyperedgePtr& original_edge, const std::unordered_set<Node*>& targets_to_remove, bool relocation, std::set<int>* out_altered_layers, bool clean_up)
	{
		if (targets_to_remove.empty() || original_edge->isSegment()) return;
		std::vector<NodePtr> targets_to_relocate; // to batch relocate at the end if needed.

		for (Node* t : targets_to_remove) {
			if (!original_edge->containsTarget(t->shared_from_this())) {
				throw std::logic_error(text(LogicText::tr("La conexión indicada no existe en el esquema.")));
			}
		}

		// Remove targets from the original edge (and relocate them later in creation order).
		for (Node* t : inCreationOrder(targets_to_remove)) {
			original_edge->removeTarget(t->shared_from_this());
			targets_to_relocate.push_back(t->shared_from_this());
		}

		// Remove real parent/child links on real nodes.
		for (const auto& s : original_edge->getSources()) {
			for (Node* t : targets_to_remove) {
				s->removeChild(t->shared_from_this());
				t->removeParent(s);
			}
		}

		// Every way out: the removed targets lost these sources as parents, whatever shape the edge
		// is left in, so they (and what hangs from them) may move up.
		const auto relocate = [&] {
			if (relocation) relocateAndMinimize(targets_to_relocate, out_altered_layers);
			if (clean_up) cleanUp();
			};

		if (original_edge->getTargets().empty()) {
			// Edge has no targets left — dissolve everything. Whole-edge removal never counts
			// as an altered layer.
			dissolveSegments({ original_edge.get() });
			all_hyperedges_.erase(original_edge);
			if (original_edge->getLayer() >= 0) {
				removeHyperedgeFromLayer(original_edge->getLayer(), original_edge);
			}
			relocate();
			return;
		}

		if (all_hyperedges_[original_edge].empty()) {
			// The edge was already short and stays short: it just lost a target while remaining
			// registered at its existing layer, which can shift its span and affect that layer's MIP.
			if (out_altered_layers && original_edge->getLayer() >= 0) {
				out_altered_layers->insert(original_edge->getLayer());
			}
			relocate();
			return;
		}
		int k = edgeIsShort(original_edge);
		if (k >= 0) {
			// The edge is now short, so just collapse the segments and add it to the new layer.
			collapseToShortLayer(original_edge, k, out_altered_layers);
			relocate();
			return;
		}

		// Group segments by layer for bottom-up traversal.
		// Unlike source removal (top-down), dead targets propagate upward:
		// a dead real target kills the dummy above it, which may kill the segment above that.
		std::map<int, HyperedgePtr> segs_by_layer;
		for (const auto& seg : all_hyperedges_[original_edge])
			segs_by_layer[seg->getLayer()] = seg;

		std::unordered_set<Node*> dead_dummies;
		std::unordered_set<Hyperedge*> dead_segments;

		// Iterate bottom-to-top (reverse layer order).
		for (auto it = segs_by_layer.rbegin(); it != segs_by_layer.rend(); ++it) {
			auto& [layer, seg] = *it;

			size_t targets_before = seg->getTargets().size();

			// The links go with the ends: a dummy above records its real targets
			// (and every dummy its dummy neighbours), and must forget the ones
			// that leave, or it keeps a link to a box that is no longer on the
			// line (a "phantom" child: clone() then finds no copy of it).
			for (const auto& src : seg->getSources()) {
				if (!src->isDummy()) continue;
				for (Node* t : targets_to_remove) src->removeChild(t->shared_from_this());
				for (Node* d : dead_dummies) src->removeChild(d->shared_from_this());
			}
			for (Node* d : dead_dummies)
				for (const auto& src : seg->getSources()) d->removeParent(src);

			// Remove the real targets that are being dropped from this segment.
			for (Node* t : targets_to_remove)
				seg->removeTarget(t->shared_from_this());

			// Remove dummies that died in the segment below (they were targets here).
			for (Node* d : dead_dummies)
				seg->removeTarget(d->shared_from_this());

			bool lost_a_target = seg->getTargets().size() != targets_before;

			if (allTargetsDead(seg, dead_dummies, targets_to_remove)) {
				dead_segments.insert(seg.get());

				// Any dummy sources of this segment are now dead too —
				// they only existed to feed targets that are all gone.
				for (const auto& s : seg->getSources())
					if (s->isDummy()) dead_dummies.insert(s.get());
			}
			else if (lost_a_target && out_altered_layers) {
				// Segment survives but its target set (and therefore its span) shrank.
				out_altered_layers->insert(layer);
			}
		}

		// Remove dead segments from LayerData.
		for (auto& [layer, seg] : segs_by_layer) {
			if (!dead_segments.count(seg.get())) continue;
			removeHyperedgeFromLayer(layer, seg);
		}

		// Remove dead segments from all_hyperedges_.
		auto& segments = all_hyperedges_[original_edge];
		segments.erase(
			std::remove_if(segments.begin(), segments.end(),
				[&](const HyperedgePtr& e) {
					return dead_segments.count(e.get()) > 0;
				}),
			segments.end());

		// Remove dead dummies from LayerData and all_nodes_.
		std::map<int, std::unordered_set<Node*>> dead_by_layer;
		for (Node* d : dead_dummies)
			dead_by_layer[d->getLayer()].insert(d);

		for (const auto& [layer, nodes] : dead_by_layer)
			removeNodeFromLayer(layer, nodes);

		all_nodes_.erase(
			std::remove_if(all_nodes_.begin(), all_nodes_.end(),
				[&](const NodePtr& n) {
					return dead_dummies.count(n.get()) > 0;
				}),
			all_nodes_.end());

		// ----------------------------------------------------------------
		// Removed targets may now have fewer parents, so their deepest 
		// parent may have changed and they (and descendants) must relocate 
		// upward. Collect all affected nodes and batch-relocate.
		// ----------------------------------------------------------------
		relocate();
	}

	// ============================================================================
	// Node fusion management
	// ============================================================================
	void Hypergraph::fuseNodes(const NodePtr& node1, const NodePtr& node2, const NodeAttributes& new_attributes, std::set<int>* out_altered_layers) {
		if (!node1 || !node2) return;
		if (node1 == node2) {
			throw std::invalid_argument(text(LogicText::tr("Una caja no puede fusionarse consigo misma.")));
		}

		// Always keep the shallower node as the surviving object, and absorb the deeper one.
		// This ensures a relocation is always needed in case nodes layers differ.
		const NodePtr& survivor = (node1->getLayer() <= node2->getLayer()) ? node1 : node2;
		const NodePtr& absorbed = (survivor == node1) ? node2 : node1;

		// The fused node joins both nodes' chains: no path may join them, counting each chain
		// as one node (two members of the same chain can never reach each other).
		const int chain1 = chainIndexOf(node1.get());
		if ((chain1 < 0 || chain1 != chainIndexOf(node2.get())) &&
			(classReaches(node1.get(), node2.get()) || classReaches(node2.get(), node1.get()))) {
			throw std::logic_error(text(LogicText::tr("Fusionar estas cajas crearía un ciclo en el esquema.")));
		}

		// Store the previous configuration of the nodes to be able to rollback in case of cycle creation.
		const auto parents_absorbed = absorbed->getParents();
		const auto children_absorbed = absorbed->getChildren();
		std::unordered_set<Node*> parents_survivor_set; // for quick lookup later on.
		std::unordered_set<Node*> children_survivor_set; // for quick lookup later on.
		for (const auto& p : survivor->getParents()) parents_survivor_set.insert(p.get());
		for (const auto& c : survivor->getChildren()) children_survivor_set.insert(c.get());

		// Temporarily fuse the nodes moving all parents and children to one while disconnecting the other
		for (const auto& p : parents_absorbed) {
			if (!parents_survivor_set.count(p.get())) {
				p->replaceChild(absorbed, survivor);
				survivor->addParent(p);
			}
			else {
				p->removeChild(absorbed);
			}
		}

		for (const auto& c : children_absorbed) {
			if (!children_survivor_set.count(c.get())) {
				c->replaceParent(absorbed, survivor);
				survivor->addChild(c);
			}
			else {
				c->removeParent(absorbed);
			}
		}

		if (checkCycles(survivor)) {
			// Rollback
			for (const auto& p : parents_absorbed) {
				if (!parents_survivor_set.count(p.get())) {
					p->replaceChild(survivor, absorbed);
					survivor->removeParent(p);
				}
				else {
					p->addChild(absorbed);
				}
			}

			for (const auto& c : children_absorbed) {
				if (!children_survivor_set.count(c.get())) {
					c->replaceParent(survivor, absorbed);
					survivor->removeChild(c);
				}
				else {
					c->addParent(absorbed);
				}
			}
			throw std::logic_error(text(LogicText::tr("Fusionar estas cajas crearía un ciclo en el esquema.")));
		}

		// Now we know that no cycles are added, we can safely fuse the nodes.
		fuseEquivalences(survivor, absorbed); // while absorbed still has its place
		survivor->setAttributes(new_attributes);
		if (survivor->getLayer() != absorbed->getLayer()) {
			survivor->setDesiredLayer(absorbed->getDesiredLayer());
		}
		else {
			survivor->setDesiredLayer(std::max(survivor->getDesiredLayer(), absorbed->getDesiredLayer()));
		}

		// Modify all hyperedges in which the absorbed node participated to replace it with the survivor.
		// The originals among them are remembered: when the survivor ends up holding the same
		// connection twice, the copy inherited from the absorbed node is the one that yields on a tie.
		std::vector<HyperedgePtr> modified_edges;
		std::unordered_set<HyperedgePtr, HyperedgePtrHash> inherited_edges;
		for (const auto& edge : getAllHyperedges()) {
			if (!edge->isSegment() && (edge->containsSource(absorbed) || edge->containsTarget(absorbed)))
				inherited_edges.insert(edge);
			if (edge->containsSource(absorbed)) {
				if (edge->containsSource(survivor)) {
					// If survivor is already a source of this edge, we just need to remove absorbed from the sources without replacement.
					edge->removeSource(absorbed);
				}
				else {
					edge->replaceSource(absorbed, survivor);
				}
				// A dummy records its real source itself (the real box does not know its dummies, so
				// moving absorbed's own links above did not reach it): it now hangs from survivor.
				if (edge->isSegment())
					for (const auto& t : edge->getTargets())
						if (t->isDummy()) { t->removeParent(absorbed); t->addParent(survivor); }
				// Either way, this edge's source set just changed and reports that change in altered layers.
				if (out_altered_layers && edge->getLayer() >= 0) {
					out_altered_layers->insert(edge->getLayer());
				}
				if (!edge->isSegment()) modified_edges.push_back(edge);
				continue;
			}
			if (edge->containsTarget(absorbed)) {
				if (edge->containsTarget(survivor)) {
					// If survivor is already a target of this edge, we just need to remove absorbed from the targets without replacement.
					edge->removeTarget(absorbed);
				}
				else {
					edge->replaceTarget(absorbed, survivor);
				}
				// Likewise a dummy records its real target: it now leads to survivor.
				if (edge->isSegment())
					for (const auto& src : edge->getSources())
						if (src->isDummy()) { src->removeChild(absorbed); src->addChild(survivor); }
				// Same here, this edge's target set has changed and reports it in altered layers.
				if (out_altered_layers && edge->getLayer() >= 0) {
					out_altered_layers->insert(edge->getLayer());
				}
				if (!edge->isSegment()) modified_edges.push_back(edge);
				continue;
			}
			if (!edge->isSegment() && (edge->containsSource(survivor) || edge->containsTarget(survivor))) {
				modified_edges.push_back(edge);
			}
		}

		// Remove the absorbed node from the graph and from its layer.
		all_nodes_.erase(std::remove(all_nodes_.begin(), all_nodes_.end(), absorbed), all_nodes_.end());
		removeNodeFromLayer(absorbed->getLayer(), absorbed);

		// Now it may be possible that some hyperedges have been "duplicated" in the sense
		// that they have the same sources and targets after the fusion, so we need to remove 
		// those redundancies.
		std::map<std::pair<std::set<Node*>, std::set<Node*>>, HyperedgePtr> seen;
		std::vector<Hyperedge*> to_dissolve; // in creation order (modified_edges is)

		for (const auto& edge : modified_edges) {
			auto sources = edge->getSources();
			auto targets = edge->getTargets();
			std::set<Node*> src_set, tgt_set;
			for (const auto& s : sources) src_set.insert(s.get());
			for (const auto& t : targets) tgt_set.insert(t.get());

			auto key = std::make_pair(src_set, tgt_set);
			auto it = seen.find(key);
			if (it == seen.end()) {
				seen[key] = edge;
			}
			else {
				// we have a duplicate, dissolve it.
				to_dissolve.push_back(edge.get());
			}
		}

		for (auto* e : to_dissolve) {
			dissolveSegments({ e });
			auto ptr = e->shared_from_this();
			if (ptr->getLayer() >= 0)
				removeHyperedgeFromLayer(ptr->getLayer(), ptr);
			all_hyperedges_.erase(ptr);
		}

		// Relocate the surviving node. Since it was chosen as the shallower of the two, absorbing
		// the deeper node's parents can only ever push it deeper (never shallower).
		// If no relocation is needed, that implicitly means both nodes were already at the same layer 
		// and the fusion doesn't change any other layer number either, so nothing else needs relocating.
		LayerSpan touched;
		// relocateNodes re-settles every edge touching survivor (as source or target: it is
		// one of its seeds), which covers every surviving entry in modified_edges, since
		// each one touches survivor directly.
		const bool relocated = relocateNodes({ survivor }, &touched, out_altered_layers);

		// The fused node joins the neighbourhoods of both nodes, so connections that were fine
		// before can now be implied by a longer path through it. Remove them to restore the
		// Hasse-diagram invariant. This must run after the relocation: only then is the layering
		// consistent again, which the edge trimming (re-splitting, dummy removal) relies on.
		// Removing implied connections never changes any node's depth-rule layer (every removed
		// parent is shallower than another parent that remains), so no further relocation is needed.
		bool trimmed = removeConnectionsMadeRedundantThrough(survivor, &touched, out_altered_layers);

		// Each connection must belong to a single hyperedge, but the survivor may now reach (or be
		// reached from) the same neighbour through a hyperedge inherited from each fused node.
		// Hyperedges that became fully identical were already dissolved above; this handles the
		// partial overlaps. Done after the transitive trimming so it never spends work on
		// connections that were about to disappear anyway.
		trimmed |= removeDuplicateConnections(survivor, inherited_edges, &touched, out_altered_layers);

		if (relocated) {
			minimizeCrossings(10, touched.min, touched.max, { survivor.get() });
		}
		else if (trimmed && !touched.empty()) {
			// Trimmed edges were re-split with new dummies: same treatment as addConnection gives
			// its transitive removals.
			minimizeCrossings(3, touched.min, touched.max, { survivor.get() });
		}
		else {
			minimizeCrossingsForNodes({ survivor.get() }, survivor->getLayer(), survivor->getLayer());
		}
	}

	// ============================================================================
	// Node layer management
	// ============================================================================
	void Hypergraph::relabelLayerContents(const LayerData& data, int new_layer) {
		for (const auto& node : data.nodes) {
			node->setLayer(new_layer);
			// desired_layer_ is only ever -1 or exactly equal to the node's current layer, 
			// so if it's active it must currently equal the layer being relabelled.
			if (node->getDesiredLayer() != -1) {
				node->setDesiredLayer(new_layer);
			}
		}
		for (const auto& edge : data.outgoing_edges) {
			edge->setLayer(new_layer);
		}
	}

	void Hypergraph::renumberLayersFrom(int from_layer) {
		if (layers_.empty()) return;

		std::map<int, LayerData> shifted;
		for (auto& [old_layer, data] : layers_) {
			int new_layer = (old_layer >= from_layer) ? old_layer + 1 : old_layer;
			if (new_layer != old_layer) relabelLayerContents(data, new_layer);
			shifted[new_layer] = std::move(data);
		}

		layers_ = std::move(shifted);
	}

	void Hypergraph::relocateNodeToLayer(const NodePtr& node, int desired_layer, std::set<int>* out_altered_layers) {
		if (!node || layers_.empty()) return;

		int last_layer = prev(layers_.end())->first;
		// The node's whole chain moves with it. Relocating only ever changes layers: parents and
		// children stay the same.
		const auto members = equivalentNodes(node);
		bool no_parents = true, no_children = true;
		int depth_rule_layer = 0;
		for (const auto& m : members) {
			no_parents = no_parents && m->getParents().empty();
			no_children = no_children && m->getChildren().empty();
			depth_rule_layer = std::max(depth_rule_layer, depthRuleLayer(*m));
		}
		// Whether the chain is all there is in that layer.
		auto onlyTheChainIn = [&](int layer) {
			return node->getLayer() == layer && layers_.at(layer).nodes.size() == members.size();
		};
		// The override asked for is the node's: its equivalents' old ones would only hold it back.
		auto clearEquivalentsOverrides = [&] {
			for (const auto& m : members)
				if (m != node) m->setDesiredLayer(-1);
		};
		LayerSpan touched;

		if (desired_layer == -1) {
			// Special case, this means we want to create another layer (shallower than 0)
			// and place the node in it. All layer numbers need to be incremented by 1.

			if (!no_parents) {
				throw std::logic_error(text(LogicText::tr("La caja no puede quedar al mismo nivel ni por encima de una caja de la que cuelga.")));
			}

			if (onlyTheChainIn(0)) {
				// Moving the node could potentially cause a gap, so we do not allow it.
				throw std::logic_error(text(LogicText::tr("La caja ya está en el nivel más alto.")));
			}

			// Shift all layer numbers by 1.
			renumberLayersFrom(0);

			// Make sure the previous root nodes at layer 0 (now at layer 1) stay at layer 1.
			for (const auto& root : layers_.at(1).nodes) {
				root->setDesiredLayer(1);
			}
			for (const auto& m : members) m->setDesiredLayer(-1);

			relocateNodes({ node }, &touched, out_altered_layers); // This will for sure relocate it.
		}
		else if (desired_layer > last_layer) {
			// Another special case, we want to create another layer (deeper than the last)
			// and place the node in it.

			if (no_parents && onlyTheChainIn(last_layer)) {
				// Moving the node could potentially originate a gap, so we do not allow it.
				throw std::logic_error(text(LogicText::tr("La caja ya está en el nivel más bajo.")));
			}

			node->setDesiredLayer(last_layer + 1);
			clearEquivalentsOverrides();
			relocateNodes({ node }, &touched, out_altered_layers);
		}
		else {
			if (desired_layer < depth_rule_layer) {
				throw std::logic_error(members.size() > 1
					? text(LogicText::tr("Las cajas equivalentes no pueden quedar al mismo nivel ni por encima de una caja de la que cuelgue alguna."))
					: text(LogicText::tr("La caja no puede quedar al mismo nivel ni por encima de una caja de la que cuelga.")));
			}

			// Checked before touching anything, so a refused move leaves the node as it was.
			if (desired_layer == node->getLayer()) {
				throw std::invalid_argument(text(LogicText::tr("La caja ya está en ese nivel.")));
			}

			node->setDesiredLayer(desired_layer == depth_rule_layer ? -1 : desired_layer);
			clearEquivalentsOverrides();
			// The override (or the depth rule) now says desired_layer for the whole chain.
			relocateNodes({ node }, &touched, out_altered_layers);
		}

		// The relocation ends with cleanUp(), which may drop a layer the node left empty and
		// shift every layer below it up by one: the node's own layer is always current, and the
		// span can only be one layer too deep because of it, so the node's layer is merged in.
		touched.add(node->getLayer());

		if (!no_parents || !no_children) {
			// A root with its subtree, a leaf with the dummies of its incoming edges, or both: sift
			// the layers something was placed at, the node's own layer included, so it only
			// moves away from where choosePositionForRelocatedNode put it if that removes
			// crossings.
			minimizeCrossings(3, touched.min, touched.max, { node.get() });
		}
		// An isolated node just lands where choosePositionForRelocatedNode put it: nothing
		// else was placed.
	}

	// ============================================================================
	// Helper methods for connection management
	// ============================================================================
	 
	void Hypergraph::resyncSegmentEndpoints(const HyperedgePtr& segment, const std::vector<NodePtr>& new_sources, const std::vector<NodePtr>& new_targets, std::set<int>* out_altered_layers) {
		auto old_sources = segment->getSources();
		auto old_targets = segment->getTargets();

		std::unordered_set<Node*> old_src_set, new_src_set, old_tgt_set, new_tgt_set;
		for (const auto& s : old_sources) old_src_set.insert(s.get());
		for (const auto& s : new_sources) new_src_set.insert(s.get());
		for (const auto& t : old_targets) old_tgt_set.insert(t.get());
		for (const auto& t : new_targets) new_tgt_set.insert(t.get());

		std::vector<NodePtr> removed_sources, added_sources, kept_sources;
		for (const auto& s : old_sources)
			(new_src_set.count(s.get()) ? kept_sources : removed_sources).push_back(s);
		for (const auto& s : new_sources)
			if (!old_src_set.count(s.get())) added_sources.push_back(s);

		std::vector<NodePtr> removed_targets, added_targets, kept_targets;
		for (const auto& t : old_targets)
			(new_tgt_set.count(t.get()) ? kept_targets : removed_targets).push_back(t);
		for (const auto& t : new_targets)
			if (!old_tgt_set.count(t.get())) added_targets.push_back(t);

		if (removed_sources.empty() && added_sources.empty() &&
			removed_targets.empty() && added_targets.empty())
			return; // Nothing changed for this segment; leave it (and its links) untouched.

		auto link = [](const NodePtr& s, const NodePtr& t) {
			bool sd = s->isDummy(), td = t->isDummy();
			if (sd && td) { s->addChild(t); t->addParent(s); }
			else if (sd) { s->addChild(t); }
			else if (td) { t->addParent(s); }
			};
		auto unlink = [](const NodePtr& s, const NodePtr& t) {
			bool sd = s->isDummy(), td = t->isDummy();
			if (sd && td) { s->removeChild(t); t->removeParent(s); }
			else if (sd) { s->removeChild(t); }
			else if (td) { t->removeParent(s); }
			};

		// Break links involving anything that is leaving the segment.
		for (const auto& s : removed_sources)
			for (const auto& t : old_targets)
				unlink(s, t);
		for (const auto& t : removed_targets)
			for (const auto& s : kept_sources)
				unlink(s, t);

		// Apply the structural change to the segment itself.
		for (const auto& s : removed_sources) segment->removeSource(s);
		for (const auto& t : removed_targets) segment->removeTarget(t);
		for (const auto& s : added_sources) segment->addSource(s);
		for (const auto& t : added_targets) segment->addTarget(t);

		// Establish links involving anything that is newly joining the segment.
		for (const auto& s : added_sources)
			for (const auto& t : new_targets)
				link(s, t);
		for (const auto& t : added_targets)
			for (const auto& s : kept_sources)
				link(s, t);

		// Reaching this point already guarantees at least one of removed/added sources/targets
		// is non-empty which changes edge's span and therefore affects this layer's MIP.
		if (out_altered_layers) {
			out_altered_layers->insert(segment->getLayer());
		}
	}

	void Hypergraph::splitLongEdge(const HyperedgePtr& long_edge, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		if (long_edge->isSegment()) return;

		std::unordered_map<int, HyperedgePtr> old_segments_by_layer;
		std::unordered_map<int, NodePtr> old_dummies_by_layer; // keyed by the layer the dummy sits at (L+1)
		for (const auto& seg : all_hyperedges_[long_edge]) {
			old_segments_by_layer[seg->getLayer()] = seg;
			for (const auto& t : seg->getTargets())
				if (t->isDummy()) old_dummies_by_layer[t->getLayer()] = t;
		}

		// ----------------------------------------------------------------
		// Group sources and targets by layer
		// ----------------------------------------------------------------
		std::map<int, std::vector<NodePtr>> sources_by_layer;
		for (const auto& source : long_edge->getSources())
			sources_by_layer[source->getLayer()].push_back(source);

		std::map<int, std::vector<NodePtr>> targets_by_layer;
		for (const auto& target : long_edge->getTargets())
			targets_by_layer[target->getLayer()].push_back(target);

		int min_src_layer = sources_by_layer.begin()->first;
		int min_tgt_layer = targets_by_layer.begin()->first;
		int max_src_layer = sources_by_layer.rbegin()->first;
		int max_tgt_layer = targets_by_layer.rbegin()->first;

		if (min_src_layer >= max_tgt_layer - 1) {
			// No splitting needed any more: dissolve whatever split existed before.
			if (!old_segments_by_layer.empty()) dissolveSegments({ long_edge.get() });
			return;
		}

		// If it needs to be split, the edge should me removed from its current layer (if any).
		if (long_edge->getLayer() >= 0) {
			removeHyperedgeFromLayer(long_edge->getLayer(), long_edge);
		}

		std::vector<HyperedgePtr> new_segments;
		std::unordered_set<Hyperedge*> reused_segments;
		std::unordered_set<Node*> reused_dummies;

		// carry_dummy: produced by the previous segment, feeds into the next.
		NodePtr carry_dummy = nullptr;

		for (int L = min_src_layer; L < max_tgt_layer; ++L) {

			// ------------------------------------------------------------
			// Segment sources: native real sources on L + carry dummy.
			// ------------------------------------------------------------
			std::vector<NodePtr> seg_sources;

			if (L <= max_src_layer && sources_by_layer.count(L))
				for (const auto& s : sources_by_layer[L])
					seg_sources.push_back(s);

			if (carry_dummy)
				seg_sources.push_back(carry_dummy);

			if (seg_sources.empty()) continue;

			// ------------------------------------------------------------
			// Segment targets: real targets on L+1 + new carry dummy if
			// there is still anything remaining beyond L+1.
			// ------------------------------------------------------------
			std::vector<NodePtr> seg_targets;

			if (L + 1 >= min_tgt_layer && targets_by_layer.count(L + 1))
				for (const auto& t : targets_by_layer[L + 1])
					seg_targets.push_back(t);

			if (L + 1 < max_tgt_layer) {
				// Reuse the previous split's dummy at this layer if there was one:
				// it keeps its identity  instead of being destroyed and replaced.
				auto dummy_it = old_dummies_by_layer.find(L + 1);
				if (dummy_it != old_dummies_by_layer.end()) {
					carry_dummy = dummy_it->second;
					reused_dummies.insert(carry_dummy.get());
				}
				else {
					carry_dummy = std::make_shared<Node>();
					stamp(*carry_dummy);
					all_nodes_.push_back(carry_dummy);
					addNodeToLayer(L + 1, -1, carry_dummy, out_new_layers);
				}
				seg_targets.push_back(carry_dummy);
			}
			else {
				carry_dummy = nullptr;
			}

			// ------------------------------------------------------------
			// Reuse the previous split's segment at this layer if there was
			// one, re-pointing its endpoints in place; otherwise create a
			// fresh segment hyperedge for this L -> L+1 transition. Either
			// way the parent/child wiring ends up identical.
			// ------------------------------------------------------------
			auto seg_it = old_segments_by_layer.find(L);
			HyperedgePtr seg;
			if (seg_it != old_segments_by_layer.end()) {
				seg = seg_it->second;
				reused_segments.insert(seg.get());
				resyncSegmentEndpoints(seg, seg_sources, seg_targets, out_altered_layers);
			}
			else {
				seg = createHyperedge(long_edge, seg_sources, seg_targets, L, out_altered_layers);
			}

			new_segments.push_back(seg);
		}

		// ----------------------------------------------------------------
		// Anything left over from the previous split that wasn't reused no
		// longer belongs to this edge's chain (the split shrank or shifted)
		// and must be torn down: its segment removed from its layer, and any
		// dummy that isn't feeding into the new split erased entirely.
		// ----------------------------------------------------------------
		std::map<int, std::unordered_set<Hyperedge*>> stale_segments_by_layer;
		for (const auto& [layer, seg] : old_segments_by_layer)
			if (!reused_segments.count(seg.get())) stale_segments_by_layer[layer].insert(seg.get());

		std::map<int, std::unordered_set<Node*>> stale_dummies_by_layer;
		std::unordered_set<Node*> stale_dummy_set;
		for (const auto& [layer, dummy] : old_dummies_by_layer) {
			if (reused_dummies.count(dummy.get())) continue;
			stale_dummies_by_layer[layer].insert(dummy.get());
			stale_dummy_set.insert(dummy.get());
		}

		for (const auto& [layer, edges] : stale_segments_by_layer)
			removeHyperedgeFromLayer(layer, edges);
		for (const auto& [layer, nodes] : stale_dummies_by_layer)
			removeNodeFromLayer(layer, nodes);

		if (!stale_dummy_set.empty()) {
			all_nodes_.erase(
				std::remove_if(all_nodes_.begin(), all_nodes_.end(),
					[&](const NodePtr& n) { return stale_dummy_set.count(n.get()) > 0; }),
				all_nodes_.end());
		}

		all_hyperedges_[long_edge] = new_segments;
	}

	void Hypergraph::dissolveSegments(const std::unordered_set<Hyperedge*>& long_edges) {
		if (long_edges.empty()) return;

		std::map<int, std::unordered_set<Node*>> dummy_removes; // for quick lookup when removing from LayerData
		std::map<int, std::unordered_set<Hyperedge*>> segment_removes; // for quick lookup when removing from LayerData
		std::unordered_set<Node*> dummy_set; // for quick lookup when removing from all_nodes_

		// Collect segments and dummy nodes to be removed.
		for (const auto& edge : long_edges) {
			if (!edge) continue;
			auto& segments = all_hyperedges_[edge->shared_from_this()];
			for (const auto& seg : segments) {
				for (const auto& s : seg->getSources()) {
					if (s->isDummy()) {
						dummy_removes[s->getLayer()].insert(s.get());
						dummy_set.insert(s.get());
					}
				}
				for (const auto& t : seg->getTargets()) {
					if (t->isDummy()) {
						dummy_removes[t->getLayer()].insert(t.get());
						dummy_set.insert(t.get());
					}
				}
				segment_removes[seg->getLayer()].insert(seg.get());
			}
			segments.clear(); // Remove segments from all_hyperedges_
		}

		if (segment_removes.empty()) return;

		// Remove from all_nodes and from LayerData.
		all_nodes_.erase(
			std::remove_if(all_nodes_.begin(), all_nodes_.end(),
				[&](const NodePtr& n) {
					return dummy_set.count(n.get()) > 0;
				}),
			all_nodes_.end());

		for (const auto& [layer, edges] : segment_removes) {
			removeHyperedgeFromLayer(layer, edges);
		}
		for (const auto& [layer, nodes] : dummy_removes) {
			removeNodeFromLayer(layer, nodes);
		}
	}

	void Hypergraph::removeTransitiveConnections(
		const std::vector<NodePtr>& parents,
		const std::vector<NodePtr>& children,
		const HyperedgePtr& edge_to_skip,
		LayerSpan* out_new_layers,
		std::set<int>* out_altered_layers)
	{
		if (children.empty()) return;

		std::unordered_set<Node*> parents_and_ancestors = getAllAncestors(parents);
		for (const auto& p : parents) parents_and_ancestors.insert(p.get());
		std::unordered_set<Node*> children_and_descendants = getAllDescendants(children);
		for (const auto& c : children) children_and_descendants.insert(c.get());

		removeConnectionPairs({ { &parents_and_ancestors, &children_and_descendants } },
			edge_to_skip, out_new_layers, out_altered_layers);
	}

	bool Hypergraph::removeConnectionPairs(
		const std::vector<ConnectionBlock>& blocks,
		const HyperedgePtr& edge_to_skip,
		LayerSpan* out_new_layers,
		std::set<int>* out_altered_layers)
	{
		bool any_block = false;
		for (const auto& b : blocks)
			if (!b.sources->empty() && !b.targets->empty()) any_block = true;
		if (!any_block) return false;
		bool changed = false;

		HyperedgeMap snapshot = all_hyperedges_;
		for (const auto& [edge, _] : snapshot) {
			if (edge_to_skip && edge == edge_to_skip) continue; // Don't destroy the connection we're currently adding.

			// For each source of the edge, the targets it must lose (union over every block it is in).
			// Sources losing exactly the same targets are grouped so each group costs one operation.
			// Groups are keyed, and so handled, by the creation order of the targets they lose.
			struct Group { std::unordered_set<Node*> lost, sources; };
			std::map<std::vector<std::uint64_t>, Group> sources_by_lost_targets;
			const auto targets = edge->getTargets();
			for (const auto& s : edge->getSources()) {
				std::set<Node*, ByCreation> lost;
				for (const auto& b : blocks) {
					if (!b.sources->count(s.get())) continue;
					for (const auto& t : targets)
						if (b.targets->count(t.get())) lost.insert(t.get());
				}
				if (lost.empty()) continue;
				std::vector<std::uint64_t> key;
				for (Node* t : lost) key.push_back(t->creationOrder());
				Group& group = sources_by_lost_targets[key];
				group.lost.insert(lost.begin(), lost.end());
				group.sources.insert(s.get());
			}

			if (sources_by_lost_targets.empty()) continue;
			changed = true;

			for (const auto& [key, group] : sources_by_lost_targets)
				removePairsFromEdge(edge, group.sources, group.lost, out_new_layers, out_altered_layers);
		}
		return changed;
	}

	HyperedgePtr Hypergraph::removePairsFromEdge(
		const HyperedgePtr& edge,
		const std::unordered_set<Node*>& sources,
		const std::unordered_set<Node*>& targets,
		LayerSpan* out_new_layers,
		std::set<int>* out_altered_layers)
	{
		if (sources.empty() || targets.empty()) return nullptr;

		std::vector<NodePtr> remaining_targets;
		for (const auto& t : edge->getTargets())
			if (!targets.count(t.get())) remaining_targets.push_back(t);

		// Either these sources leave the edge entirely (they lose all its targets), 
		// or they leave it and keep their other targets through a new, trimmed edge.
		// In the second case the layers left empty are closed up only once that edge is placed.
		removeSourcesFromHyperedge(edge, sources, false, out_altered_layers, remaining_targets.empty());
		if (remaining_targets.empty()) return nullptr;

		std::vector<NodePtr> sources_vec;
		sources_vec.reserve(sources.size());
		for (Node* n : sources) sources_vec.push_back(n->shared_from_this());
		std::sort(sources_vec.begin(), sources_vec.end(), ByCreation{});

		const auto& new_edge = createHyperedge(sources_vec, remaining_targets, -1);
		inheritLineStyle(new_edge, edge);
		settleEdgePlacement(new_edge, out_new_layers, out_altered_layers);
		cleanUp(out_new_layers, out_altered_layers);
		return new_edge;
	}

	bool Hypergraph::removeConnectionsMadeRedundantThrough(const NodePtr& node, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		std::unordered_set<Node*> ancestors;
		std::unordered_set<Node*> above_parents;
		for (const auto& p : node->getParents()) {
			auto a = p->getAllAncestors();
			above_parents.insert(a.begin(), a.end());
			ancestors.insert(p.get());
		}
		ancestors.insert(above_parents.begin(), above_parents.end());

		std::unordered_set<Node*> descendants;
		std::unordered_set<Node*> below_children;
		for (const auto& c : node->getChildren()) {
			auto d = c->getAllDescendants();
			below_children.insert(d.begin(), d.end());
			descendants.insert(c.get());
		}
		descendants.insert(below_children.begin(), below_children.end());

		const std::unordered_set<Node*> only_node{ node.get() };

		// A single scan over the hyperedges removes, at once:
		return removeConnectionPairs({
			// 1. ancestor -> descendant, implied by ancestor ~> node ~> descendant.
			{ &ancestors, &descendants },
			// 2. ancestor -> node, implied by ancestor ~> some parent -> node.
			{ &above_parents, &only_node },
			// 3. node -> descendant, implied by node -> some child ~> descendant.
			{ &only_node, &below_children },
		}, nullptr, out_new_layers, out_altered_layers);
	}

	bool Hypergraph::removeDuplicateConnections(const NodePtr& node,
		const std::unordered_set<HyperedgePtr, HyperedgePtrHash>& yielding_edges,
		LayerSpan* out_new_layers, std::set<int>* out_altered_layers)
	{
		bool changed = false;

		// as_source: node is a source of both hyperedges and they share targets (node -> d twice).
		// Otherwise node is a target of both and they share sources (s -> node twice).
		for (const bool as_source : { true, false }) {
			// Resolving one clash can create or dissolve hyperedges, so look again after each one.
			bool resolved_one = true;
			while (resolved_one) {
				resolved_one = false;

				std::vector<HyperedgePtr> edges;
				for (const auto& [e, _] : all_hyperedges_)
					if (as_source ? e->containsSource(node) : e->containsTarget(node))
						edges.push_back(e);

				auto own_side = [as_source](const HyperedgePtr& e) { return as_source ? e->getSources() : e->getTargets(); };
				auto other_side = [as_source](const HyperedgePtr& e) { return as_source ? e->getTargets() : e->getSources(); };

				for (size_t i = 0; i < edges.size() && !resolved_one; ++i) {
					std::unordered_set<Node*> counterparts_i;
					for (const auto& n : other_side(edges[i])) counterparts_i.insert(n.get());

					for (size_t j = i + 1; j < edges.size() && !resolved_one; ++j) {
						std::unordered_set<Node*> shared;
						for (const auto& n : other_side(edges[j]))
							if (counterparts_i.count(n.get())) shared.insert(n.get());
						if (shared.empty()) continue;

						// Rank each candidate to give up the shared connections; lower yields first.
						auto rank = [&](const HyperedgePtr& e) {
							const size_t own = own_side(e).size();
							const size_t other = other_side(e).size();
							const bool disappears = own == 1 && other == shared.size();
							const bool needs_new_edge = own > 1 && other > shared.size();
							const bool inherited = yielding_edges.count(e) > 0;
							return std::make_tuple(!disappears, needs_new_edge, own * other, !inherited);
						};
						const HyperedgePtr& yielding = (rank(edges[j]) < rank(edges[i])) ? edges[j] : edges[i];

						const std::unordered_set<Node*> only_node{ node.get() };
						if (as_source) removePairsFromEdge(yielding, only_node, shared, out_new_layers, out_altered_layers);
						else           removePairsFromEdge(yielding, shared, only_node, out_new_layers, out_altered_layers);

						// The shared connections still exist through the other hyperedge, but removing
						// them from the yielding one also dropped the nodes' links: put them back.
						for (Node* n : inCreationOrder(shared)) {
							const NodePtr other = n->shared_from_this();
							if (as_source) { node->addChild(other); other->addParent(node); }
							else           { other->addChild(node); node->addParent(other); }
						}
						changed = resolved_one = true;
					}
				}
			}
		}
		return changed;
	}

	HyperedgePtr Hypergraph::resolveOwnRedundantTargets(const HyperedgePtr& edge, const NodePtr& target, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		std::unordered_set<Node*> target_and_descendants = getAllDescendants({ target });
		target_and_descendants.insert(target.get());

		std::unordered_set<Node*> own_redundant_targets;
		for (const auto& t : edge->getTargets()) {
			if (target_and_descendants.count(t.get())) {
				own_redundant_targets.insert(t.get());
			}
		}

		if (own_redundant_targets.empty()) return nullptr;

		bool edge_was_dissolved = (own_redundant_targets.size() == edge->getTargets().size());
		// A dissolved edge is replaced below: the layers it leaves empty are closed up after that.
		removeTargetsFromHyperedge(edge, own_redundant_targets, false, out_altered_layers, !edge_was_dissolved);

		if (!edge_was_dissolved) return nullptr;

		// edge had nothing left to keep it alive and has just been dissolved by the call above;
		// build a fresh replacement to carry the pending connection to target. Sources are still
		// valid here because removeTargetsFromHyperedge never touches an edge's source list.
		const auto& sources = edge->getSources();
		const auto& new_edge = createHyperedge(sources, { target }, -1);
		inheritLineStyle(new_edge, edge);
		settleEdgePlacement(new_edge, out_new_layers, out_altered_layers);
		cleanUp(out_new_layers, out_altered_layers);
		return new_edge;
	}

	int Hypergraph::resolveTargetLayer(const NodePtr& node) {
		// The whole chain shares one layer: the deepest any of its members asks for.
		const auto members = equivalentNodes(node);
		int depth_rule_layer = 0;
		for (const auto& m : members) depth_rule_layer = std::max(depth_rule_layer, depthRuleLayer(*m));

		int desired = -1;
		for (const auto& m : members)
			if (m->getDesiredLayer() > depth_rule_layer) desired = std::max(desired, m->getDesiredLayer());

		// Overrides that no longer do anything (or are no longer valid) are cleared.
		for (const auto& m : members)
			if (m->getDesiredLayer() != -1 && m->getDesiredLayer() != desired) m->setDesiredLayer(-1);

		return desired == -1 ? depth_rule_layer : desired;
	}

	// Two phases. The layers first: every box whose layer may have changed is
	// settled, parents before children, and a chain of equivalent boxes as one
	// unit, each at most once and each from where its parents finally are. Then
	// the lines of the boxes that moved are rebuilt, once.
	bool Hypergraph::relocateNodes(const std::vector<NodePtr>& nodes, LayerSpan* out_new_layers, std::set<int>* out_altered_layers) {
		std::vector<NodePtr> seeds;
		for (const auto& n : withEquivalents(nodes))
			if (n && !n->isDummy()) seeds.push_back(n);

		// Nothing to do unless one of them is off its layer (the common case: an
		// edit that keeps every box where it was).
		bool any_off = false;
		for (const auto& n : seeds) any_off = (resolveTargetLayer(n) != n->getLayer()) || any_off;
		if (!any_off) return false;

		// ── Phase 1: layers ───────────────────────────────────────────────────
		// The candidates: the seeds and everything hanging from them, with the
		// whole chain of each (equivalent boxes share a layer, so a chain follows
		// any member, and what hangs from the chain follows it). Real boxes only:
		// a real box's parents and children are real (dummies keep their own links).
		std::unordered_set<Node*> candidates;
		std::vector<Node*> frontier;
		auto add = [&](Node* n) { if (candidates.insert(n).second) frontier.push_back(n); };
		for (const auto& n : seeds) add(n.get());
		while (!frontier.empty()) {
			Node* n = frontier.back();
			frontier.pop_back();
			for (const auto& c : n->getChildren()) if (c) add(c.get());
			for (const auto& m : equivalentNodes(n->shared_from_this())) add(m.get());
		}

		// Units: a chain is one, named by its first member; any other box is its own.
		std::unordered_map<Node*, Node*> unit_of;
		std::map<Node*, std::vector<NodePtr>, ByCreation> members_of;
		for (Node* n : candidates) {
			if (unit_of.count(n)) continue;
			std::vector<NodePtr> members = equivalentNodes(n->shared_from_this());
			Node* unit = members.front().get();
			for (const auto& m : members) unit_of[m.get()] = unit;
			members_of[unit] = std::move(members);
		}

		// The units each one hangs from, among the candidates (the others stay put).
		std::unordered_map<Node*, std::set<Node*, ByCreation>> children_of;
		std::unordered_map<Node*, int> waiting;
		for (const auto& [unit, members] : members_of) {
			waiting[unit];
			for (const auto& m : members)
				for (const auto& p : m->getParents()) {
					const auto it = unit_of.find(p.get());
					if (it == unit_of.end() || it->second == unit) continue;
					if (children_of[it->second].insert(unit).second) ++waiting[unit];
				}
		}

		// A unit is looked at once every unit it hangs from is settled: a seed
		// always, any other only if a unit it hangs from moved. The unit graph has
		// no cycles (checkCycles treats a chain as one box), so every unit is reached.
		std::unordered_set<Node*> dirty;
		for (const auto& n : seeds) dirty.insert(unit_of.at(n.get()));
		std::set<Node*, ByCreation> ready;
		for (const auto& [unit, count] : waiting) if (count == 0) ready.insert(unit);
		std::vector<NodePtr> moved;
		while (!ready.empty()) {
			Node* unit = *ready.begin();
			ready.erase(ready.begin());
			if (dirty.count(unit)) {
				const auto& members = members_of.at(unit);
				const int depth = resolveTargetLayer(members.front()); // the chain's layer
				// Each member on its own: a chain just formed (addEquivalence) may still have
				// them on different layers.
				bool unit_moved = false;
				for (const auto& m : members) {
					if (m->getLayer() == depth) continue;
					removeNodeFromLayer(m->getLayer(), m);
					addNodeToLayer(depth, choosePositionForRelocatedNode(depth, m), m, out_new_layers);
					moved.push_back(m);
					unit_moved = true;
				}
				if (unit_moved)
					for (Node* child : children_of[unit]) dirty.insert(child);
			}
			for (Node* child : children_of[unit])
				if (--waiting[child] == 0) ready.insert(child);
		}

		// ── Phase 2: lines ────────────────────────────────────────────────────
		// The lines that start or end at a box that moved, and those of the seeds
		// (which the caller may just have changed), placed or split again.
		std::unordered_set<Node*> ends;
		for (const auto& n : moved) ends.insert(n.get());
		for (const auto& n : seeds) ends.insert(n.get());
		std::unordered_set<Hyperedge*> affected_edges;
		for (const auto& [edge, _] : all_hyperedges_) {
			bool touches = false;
			for (const auto& s : edge->getSources()) touches = touches || ends.count(s.get()) > 0;
			for (const auto& t : edge->getTargets()) touches = touches || ends.count(t.get()) > 0;
			if (touches) affected_edges.insert(edge.get());
		}
		for (Hyperedge* edge : inCreationOrder(affected_edges))
			resettleEdge(edge->shared_from_this(), out_new_layers, out_altered_layers);

		// Each member of a chain landed where its own x pointed: gather them again.
		keepEquivalencesTogether();
		cleanUp(out_new_layers, out_altered_layers);
		return !moved.empty();
	}

	void Hypergraph::compactLayerNumbers() {
		if (layers_.empty()) return;

		// Cheap check first: if the keys are already 0, 1, 2, ... with no gaps, there's
		// nothing to do, and this is the common case after every operation that didn't
		// touch a layer boundary.
		int expected = 0;
		bool dense = true;
		for (const auto& [layer, data] : layers_) {
			if (layer != expected) { dense = false; break; }
			++expected;
		}
		if (dense) return;

		std::map<int, LayerData> compacted;
		int new_layer = 0;
		for (auto& [old_layer, data] : layers_) {
			if (new_layer != old_layer) relabelLayerContents(data, new_layer);
			compacted[new_layer] = std::move(data);
			++new_layer;
		}

		layers_ = std::move(compacted);
	}

	void Hypergraph::cleanUp(LayerSpan* span, std::set<int>* altered) {
		std::vector<int> empty;
		for (const auto& [l, data] : layers_)
			if (data.nodes.empty() && data.outgoing_edges.empty())
				empty.push_back(l);
		for (int l : empty)
			layers_.erase(l);

		// Each layer left takes its rank among them (see compactLayerNumbers).
		std::map<int, int> renumbered;
		int next = 0;
		for (const auto& [l, data] : layers_) renumbered[l] = next++;
		compactLayerNumbers();

		if (altered) {
			std::set<int> kept;
			for (int l : *altered)
				if (const auto it = renumbered.find(l); it != renumbered.end()) kept.insert(it->second);
			*altered = std::move(kept);
		}
		if (span && !span->empty()) {
			LayerSpan kept;
			const auto lo = renumbered.lower_bound(span->min);
			const auto hi = renumbered.upper_bound(span->max);
			if (lo != renumbered.end() && hi != renumbered.begin() && lo->first <= std::prev(hi)->first) {
				kept.add(lo->second);
				kept.add(std::prev(hi)->second);
			}
			*span = kept;
		}
	}

	static bool isNodeInNeighboursHelper(const NodePtr& node, const NodePtr& target, int target_layer, bool search_up, std::unordered_set<Node*>& visited) {
		const auto neighbours = search_up ? node->getParents() : node->getChildren();
		for (const auto& neighbour : neighbours) {
			if (visited.count(neighbour.get()) > 0) continue;

			int neighbour_layer = neighbour->getLayer();

			// Pruning: when searching up, skip branches shallower than target.
			//          when searching down, skip branches deeper than target.
			if (search_up && neighbour_layer < target_layer) continue;
			if (!search_up && neighbour_layer > target_layer) continue;

			if (neighbour_layer == target_layer) {
				if (neighbour == target) return true;
				continue;
			}

			visited.insert(neighbour.get());
			if (isNodeInNeighboursHelper(neighbour, target, target_layer, search_up, visited))
				return true;
		}
		return false;
	}

	bool Hypergraph::parentIsInAncestors(const std::vector<NodePtr>& children, const NodePtr& parent) const {
		if (!parent || children.empty()) return false;
		int target_layer = parent->getLayer();
		std::unordered_set<Node*> visited;
		for (const auto& child : children) {
			if (!child || child->getLayer() <= target_layer) continue;
			if (isNodeInNeighboursHelper(child, parent, target_layer, true, visited))
				return true;
		}
		return false;
	}

	bool Hypergraph::childIsInDescendants(const std::vector<NodePtr>& parents, const NodePtr& child) const {
		if (!child || parents.empty()) return false;
		int target_layer = child->getLayer();
		std::unordered_set<Node*> visited;
		for (const auto& parent : parents) {
			if (!parent || parent->getLayer() >= target_layer) continue;
			if (isNodeInNeighboursHelper(parent, child, target_layer, false, visited))
				return true;
		}
		return false;
	}

	// With a stack rather than recursion, so a very deep graph cannot overflow
	// the call stack; each box is walked once (the set is shared).
	static void getAllAncestorsHelper(const NodePtr& node, std::unordered_set<Node*>& ancestors) {
		std::vector<NodePtr> stack{ node };
		while (!stack.empty()) {
			const NodePtr current = std::move(stack.back());
			stack.pop_back();
			for (const auto& parent : current->getParents()) {
				if (!parent) continue;
				if (ancestors.insert(parent.get()).second) stack.push_back(parent);
			}
		}
	}

	std::unordered_set<Node*> Hypergraph::getAllAncestors(const std::vector<NodePtr>& nodes) {
		if (nodes.empty()) return {};
		std::unordered_set<Node*> ancestors = {};
		for (const auto& node : nodes) {
			if (!node || ancestors.count(node.get()) > 0) continue;
			getAllAncestorsHelper(node, ancestors);
		}
		for (const auto& node : nodes)
			ancestors.erase(node.get());
		return ancestors;
	}

	static void getAllDescendantsHelper(const NodePtr& node, std::unordered_set<Node*>& descendants) {
		std::vector<NodePtr> stack{ node };
		while (!stack.empty()) {
			const NodePtr current = std::move(stack.back());
			stack.pop_back();
			for (const auto& child : current->getChildren()) {
				if (!child) continue;
				if (descendants.insert(child.get()).second) stack.push_back(child);
			}
		}
	}

	std::unordered_set<Node*> Hypergraph::getAllDescendants(const std::vector<NodePtr>& nodes) {
		if (nodes.empty()) return {};
		std::unordered_set<Node*> descendants = {};
		for (const auto& node : nodes) {
			if (!node || descendants.count(node.get()) > 0) continue;
			getAllDescendantsHelper(node, descendants);
		}
		for (const auto& node : nodes)
			descendants.erase(node.get());
		return descendants;
	}

	// Each equivalence chain is a single node, named by its first member.
	using ChainOf = std::unordered_map<Node*, const EquivalenceChain*>;
	static Node* classNode(Node* node, const ChainOf& chain_of) {
		auto it = chain_of.find(node);
		return it == chain_of.end() ? node : it->second->members.front().get();
	}

	static bool checkCyclesUtil(Node* node, std::unordered_set<Node*>& visited, std::unordered_set<Node*>& path, const ChainOf& chain_of) {
		// The implemented algorithm for cycle detection uses DFS and keeps track of visited nodes and the current path.
		// For a more detailed explanation: https://takeuforward.org/data-structure/detect-cycle-in-a-directed-graph-using-dfs-g-19
		// I use unordered_set for path to allow O(1) lookup when checking for back edges, which is more efficient than using a vector.

		visited.insert(node);
		path.insert(node);

		// A chain's children are those of all of its members.
		std::vector<Node*> members{ node };
		if (auto it = chain_of.find(node); it != chain_of.end()) {
			members.clear();
			for (const auto& m : it->second->members) members.push_back(m.get());
		}

		for (Node* member : members) {
			for (const auto& adjNodePtr : member->getChildren()) {
				if (!adjNodePtr) continue;
				Node* adjNode = classNode(adjNodePtr.get(), chain_of);

				if (visited.count(adjNode) == 0) { // the adjacent node has not been visited yet
					if (checkCyclesUtil(adjNode, visited, path, chain_of)) {
						return true;
					}
				}
				else if (path.count(adjNode) > 0) {
					// Cycle detected (a member with a child in its own chain included).
					return true;
				}
			}
		}

		path.erase(node);
		return false;
	}

	bool Hypergraph::checkCycles(const NodePtr& node) {
		// Wrapper function for cycle detection
		std::unordered_set<Node*> visited;
		std::unordered_set<Node*> path;
		ChainOf chain_of;
		for (const auto& chain : equivalences_)
			for (const auto& m : chain.members) chain_of[m.get()] = &chain;

		return checkCyclesUtil(classNode(node.get(), chain_of), visited, path, chain_of);
	}
	// ============================================================================
	// Operation feasibility queries
	// ============================================================================

	static bool isDirectParent(const NodePtr& parent, const NodePtr& child) {
		for (const auto& p : child->getParents())
			if (p == parent) return true;
		return false;
	}

	bool Hypergraph::canAddConnection(const NodePtr& parent, const NodePtr& child) const {
		if (!parent || !child || parent == child) return false;

		if (isDirectParent(parent, child)) {
			// Only a regrouping is possible: the hyperedge linking them must hold something else.
			for (const auto& [edge, _] : all_hyperedges_) {
				if (edge->containsSource(parent) && edge->containsTarget(child))
					return edge->getSources().size() > 1 || edge->getTargets().size() > 1;
			}
			return false;
		}
		if (parentIsInAncestors({ child }, parent)) return false; // Already implied.
		return !classReaches(child.get(), parent.get()); // Would close a cycle.
	}

	bool Hypergraph::canAddSourceToEdge(const HyperedgePtr& edge, const NodePtr& source) const {
		if (!edge || !source || edge->isSegment()) return false;
		if (edge->containsSource(source) || edge->containsTarget(source)) return false;

		const auto targets = edge->getTargets();
		// Targets it already reaches directly are only regrouped; the others must not be implied.
		std::vector<NodePtr> new_targets;
		for (const auto& t : targets)
			if (!isDirectParent(source, t)) new_targets.push_back(t);
		if (parentIsInAncestors(new_targets, source)) return false; // Already implied.

		for (const auto& t : targets)
			if (classReaches(t.get(), source.get())) return false; // Would close a cycle.
		return true;
	}

	bool Hypergraph::canAddTargetToEdge(const HyperedgePtr& edge, const NodePtr& target) const {
		if (!edge || !target || edge->isSegment()) return false;
		if (edge->containsSource(target) || edge->containsTarget(target)) return false;

		const auto sources = edge->getSources();
		// Sources that already reach it directly are only regrouped; the others must not be implied.
		std::vector<NodePtr> new_sources;
		for (const auto& s : sources)
			if (!isDirectParent(s, target)) new_sources.push_back(s);
		if (childIsInDescendants(new_sources, target)) return false; // Already implied.

		for (const auto& s : sources)
			if (classReaches(target.get(), s.get())) return false; // Would close a cycle.
		return true;
	}

	bool Hypergraph::canRemoveConnection(const NodePtr& parent, const NodePtr& child) const {
		return parent && child && isDirectParent(parent, child);
	}

	bool Hypergraph::canFuseNodes(const NodePtr& node1, const NodePtr& node2) const {
		if (!node1 || !node2 || node1 == node2) return false;
		const int chain = chainIndexOf(node1.get());
		if (chain >= 0 && chain == chainIndexOf(node2.get())) return true; // one layer: no path between them
		return !classReaches(node1.get(), node2.get()) && !classReaches(node2.get(), node1.get());
	}

} // namespace hypergraph_logic