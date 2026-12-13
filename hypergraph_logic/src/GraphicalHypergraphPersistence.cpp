#include "GraphicalHypergraph.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <climits>
#include <cstdint>
#include <limits>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "Text.h"

using json = nlohmann::json;

namespace hypergraph_logic {

	// ============================================================================
	// Node attribute (de)serialization helpers
	//
	// Enums are stored by name and colours as "#RRGGBBAA" strings so saved files
	// stay human-readable and independent of the enums' underlying values.
	// ============================================================================
	namespace {

		const char* shapeToString(NodeShape shape) {
			switch (shape) {
			case NodeShape::Circle:  return "circle";
			case NodeShape::Rhombus: return "rhombus";
			case NodeShape::RoundedRectangle: return "rounded_rectangle";
			default:                 return "rectangle";
			}
		}

		NodeShape shapeFromString(const std::string& s) {
			if (s == "rectangle") return NodeShape::Rectangle;
			if (s == "circle")    return NodeShape::Circle;
			if (s == "rhombus")   return NodeShape::Rhombus;
			if (s == "rounded_rectangle") return NodeShape::RoundedRectangle;
			throw std::runtime_error("GraphicalHypergraph::fromJSON: unknown node shape: " + s);
		}

		const char* fireToString(FireState fire) {
			switch (fire) {
			case FireState::Fire:          return "fire";
			case FireState::FireWithAshes: return "fire_with_ashes";
			default:                       return "none";
			}
		}

		FireState fireFromString(const std::string& s) {
			if (s == "none")            return FireState::None;
			if (s == "fire")            return FireState::Fire;
			if (s == "fire_with_ashes") return FireState::FireWithAshes;
			throw std::runtime_error("GraphicalHypergraph::fromJSON: unknown fire state: " + s);
		}

		Color colorFromString(const std::string& s) {
			try {
				return colorFromHex(s);
			}
			catch (const std::invalid_argument&) {
				throw std::runtime_error("GraphicalHypergraph::fromJSON: invalid colour: " + s);
			}
		}

		[[noreturn]] void damaged(const std::string& what) {
			throw std::runtime_error("GraphicalHypergraph::fromJSON: " + what);
		}

		// A whole number that fits in an int. json's own get<int> converts any
		// number: it cuts a fraction off, and one too big for an int is
		// undefined behaviour.
		int intFrom(const json& value) {
			if (!value.is_number_integer()) damaged("not a whole number: " + value.dump());
			if (value.is_number_unsigned()) {
				const auto u = value.get<std::uint64_t>();
				if (u > static_cast<std::uint64_t>(INT_MAX)) damaged("number too big: " + value.dump());
				return static_cast<int>(u);
			}
			const auto v = value.get<std::int64_t>();
			if (v < INT_MIN || v > INT_MAX) damaged("number too big: " + value.dump());
			return static_cast<int>(v);
		}

		std::vector<int> intsFrom(const json& array) {
			if (!array.is_array()) damaged("not a list: " + array.dump());
			std::vector<int> out;
			out.reserve(array.size());
			for (const auto& v : array) out.push_back(intFrom(v));
			return out;
		}

		// A layer number written as an object key ("3"): all of it a number.
		int layerFromKey(const std::string& key) {
			int layer = 0;
			const char* end = key.data() + key.size();
			const auto [ptr, ec] = std::from_chars(key.data(), end, layer);
			if (key.empty() || ec != std::errc() || ptr != end) damaged("not a layer number: " + key);
			return layer;
		}

		void attributesToJSON(const NodeAttributes& a, json& entry) {
			entry["name"] = a.name;
			entry["shape"] = shapeToString(a.shape);
			entry["colour"] = colorToHex(a.colour);
			entry["font_colour"] = colorToHex(a.font_colour);
			entry["font_size"] = a.font_size;
			entry["fire"] = fireToString(a.fire);
			// Only a size the user gave the box: without one it follows its shape's default.
			if (a.width) entry["width"] = *a.width;
			if (a.height) entry["height"] = *a.height;
			if (a.ashes) entry["ashes"] = *a.ashes; // likewise for a Hogar's ashes
		}

		// Every field but the name is optional, so files saved before node attributes
		// existed still load, with the missing fields taking their default values.
		NodeAttributes attributesFromJSON(const json& entry) {
			NodeAttributes a(entry.at("name").get<std::string>());
			if (entry.contains("shape"))
				a.shape = shapeFromString(entry.at("shape").get<std::string>());
			if (entry.contains("colour"))
				a.colour = colorFromString(entry.at("colour").get<std::string>());
			if (entry.contains("font_colour"))
				a.font_colour = colorFromString(entry.at("font_colour").get<std::string>());
			if (entry.contains("font_size"))
				a.font_size = intFrom(entry.at("font_size"));
			if (entry.contains("fire"))
				a.fire = fireFromString(entry.at("fire").get<std::string>());
			if (entry.contains("width"))
				a.width = entry.at("width").get<double>();
			if (entry.contains("height"))
				a.height = entry.at("height").get<double>();
			if (entry.contains("ashes"))
				a.ashes = entry.at("ashes").get<double>();
			return a;
		}

	} // namespace

	// ============================================================================
	// ID generation
	// ============================================================================

	std::string GraphicalHypergraph::generateId() {
		static std::atomic<uint64_t> counter{ 1 };
		return "gh-" + std::to_string(counter.fetch_add(1, std::memory_order_relaxed));
	}

	// ============================================================================
	// Cloning and merging functionality
	// ============================================================================
	GraphicalHypergraph GraphicalHypergraph::clone() const {
		GraphicalHypergraph copy(name_);
		copy.id_ = id_;  // preserve identity across copies
		copy.layout_settings_ = layout_settings_;
		copy.box_sizes_ = box_sizes_;
		copy.box_defaults_ = box_defaults_;
		copy.next_creation_ = next_creation_; // the copy keeps the creation order

		// 1. Build a mapping from old Node* -> new NodePtr (fresh allocation).
		std::unordered_map<Node*, NodePtr> node_map;
		for (const auto& n : all_nodes_) {
			NodePtr new_node = n->isDummy()
				? std::make_shared<Node>()
				: std::make_shared<Node>(n->getAttributes());
			new_node->setLayer(n->getLayer());
			new_node->setDesiredLayer(n->getDesiredLayer());
			new_node->creation_order_ = n->creation_order_;
			node_map[n.get()] = new_node;
			copy.all_nodes_.push_back(new_node);
		}

		// 2. Re-wire parent/child links using the map.
		for (const auto& n : all_nodes_) {
			NodePtr& new_node = node_map[n.get()];
			for (const auto& p : n->getParents())
				new_node->addParent(node_map.at(p.get()));
			for (const auto& c : n->getChildren())
				new_node->addChild(node_map.at(c.get()));
		}

		// 3. Build a mapping from old Hyperedge* -> new HyperedgePtr.
		//    Originals first so that origin weak_ptrs can be set correctly for segments.
		std::unordered_map<Hyperedge*, HyperedgePtr> edge_map;
		for (const auto& [orig, segs] : all_hyperedges_) {

			// Translate sources and targets of the original edge inline.
			std::vector<NodePtr> new_sources;
			for (const auto& s : orig->getSources())
				new_sources.push_back(node_map.at(s.get()));
			std::vector<NodePtr> new_targets;
			for (const auto& t : orig->getTargets())
				new_targets.push_back(node_map.at(t.get()));

			auto new_orig = std::make_shared<Hyperedge>(new_sources, new_targets);
			new_orig->creation_order_ = orig->creation_order_; // before it keys all_hyperedges_
			new_orig->setLayer(orig->getLayer());
			std::vector<NodePtr> uncertain_sources, uncertain_targets;
			for (const auto& s : orig->getSources())
				if (orig->isSourceUncertain(s.get())) uncertain_sources.push_back(node_map.at(s.get()));
			for (const auto& t : orig->getTargets())
				if (orig->isTargetUncertain(t.get())) uncertain_targets.push_back(node_map.at(t.get()));
			new_orig->setUncertainEnds(uncertain_sources, uncertain_targets);
			edge_map[orig.get()] = new_orig;
			copy.all_hyperedges_[new_orig] = {};

			for (const auto& seg : segs) {

				std::vector<NodePtr> seg_sources;
				for (const auto& s : seg->getSources())
					seg_sources.push_back(node_map.at(s.get()));
				std::vector<NodePtr> seg_targets;
				for (const auto& t : seg->getTargets())
					seg_targets.push_back(node_map.at(t.get()));

				auto new_seg = std::make_shared<Hyperedge>(
					WeakHyperedgePtr(new_orig), seg_sources, seg_targets);
				new_seg->setLayer(seg->getLayer());
				new_seg->creation_order_ = seg->creation_order_;
				edge_map[seg.get()] = new_seg;
				copy.all_hyperedges_[new_orig].push_back(new_seg);
			}
		}

		// 4. Reconstruct layers_ preserving node order and edge order.
		for (const auto& [idx, data] : layers_) {
			LayerData& ld = copy.layers_[idx];
			for (const auto& n : data.nodes)
				ld.nodes.push_back(node_map.at(n.get()));
			for (const auto& e : data.outgoing_edges)
				ld.outgoing_edges.push_back(edge_map.at(e.get()));
		}

		// 5. Copy layout data, translating raw pointers via the maps.
		copy.layer_layout_ = layer_layout_;

		for (const auto& [raw, layout] : node_layout_) {
			NodeLayout new_layout;
			new_layout.x = layout.x;
			new_layout.node = node_map.at(raw);
			for (const auto& port : layout.source_ports)
				new_layout.source_ports.push_back({ edge_map.at(port.edge).get(), port.x, port.y, port.uncertain });
			for (const auto& port : layout.target_ports)
				new_layout.target_ports.push_back({ edge_map.at(port.edge).get(), port.x, port.y, port.uncertain });
			copy.node_layout_[node_map.at(raw).get()] = new_layout;
		}
		for (const auto& [raw, y] : edge_layout_)
			copy.edge_layout_[edge_map.at(raw).get()] = y;

		// 6. Equivalence chains.
		for (const auto& chain : equivalences_) {
			EquivalenceChain new_chain;
			for (const auto& m : chain.members) {
				new_chain.members.push_back(node_map.at(m.get()));
				new_chain.group[new_chain.members.back().get()] = chain.group.at(m.get());
			}
			copy.equivalences_.push_back(std::move(new_chain));
		}

		copy.shareBoxSizes();
		return copy;
	}

	void GraphicalHypergraph::mergeFrom(GraphicalHypergraph&& other, bool left) {
		adoptCreationOrderOf(other); // before its hyperedges key all_hyperedges_
		for (const auto& node : other.all_nodes_)
			all_nodes_.push_back(node);
		for (auto& chain : other.equivalences_)
			equivalences_.push_back(std::move(chain));

		for (auto& [orig, segs] : other.all_hyperedges_)
			all_hyperedges_[orig] = std::move(segs);

		for (auto& [layer_idx, src_data] : other.layers_) {
			LayerData& dst = layers_[layer_idx];
			if (left) {
				dst.nodes.insert(dst.nodes.begin(),
					src_data.nodes.begin(), src_data.nodes.end());
				dst.outgoing_edges.insert(dst.outgoing_edges.begin(),
					src_data.outgoing_edges.begin(), src_data.outgoing_edges.end());
			}
			else {
				dst.nodes.insert(dst.nodes.end(),
					src_data.nodes.begin(), src_data.nodes.end());
				dst.outgoing_edges.insert(dst.outgoing_edges.end(),
					src_data.outgoing_edges.begin(), src_data.outgoing_edges.end());
			}
		}

		for (auto& [raw, layout] : other.node_layout_)
			node_layout_[raw] = std::move(layout);
		for (auto& [raw, y] : other.edge_layout_)
			edge_layout_[raw] = y;
		for (const auto& [idx, y] : other.layer_layout_)
			layer_layout_.emplace(idx, y);
		shareBoxSizes(); // the boxes taken in follow this graph's sizes from now on
	}

	void GraphicalHypergraph::mergeFrom(GraphicalHypergraph&& other,
		const std::function<size_t(int layer)>& insert_at)
	{
		adoptCreationOrderOf(other); // before its hyperedges key all_hyperedges_
		for (const auto& node : other.all_nodes_)
			all_nodes_.push_back(node);
		for (auto& chain : other.equivalences_)
			equivalences_.push_back(std::move(chain));

		for (auto& [orig, segs] : other.all_hyperedges_)
			all_hyperedges_[orig] = std::move(segs);

		for (auto& [layer_idx, src_data] : other.layers_) {
			LayerData& dst = layers_[layer_idx];
			const size_t at = std::min(insert_at(layer_idx), dst.nodes.size());
			dst.nodes.insert(dst.nodes.begin() + static_cast<std::ptrdiff_t>(at),
				src_data.nodes.begin(), src_data.nodes.end());
			dst.outgoing_edges.insert(dst.outgoing_edges.end(),
				src_data.outgoing_edges.begin(), src_data.outgoing_edges.end());
		}

		for (auto& [raw, layout] : other.node_layout_)
			node_layout_[raw] = std::move(layout);
		for (auto& [raw, y] : other.edge_layout_)
			edge_layout_[raw] = y;
		for (const auto& [idx, y] : other.layer_layout_)
			layer_layout_.emplace(idx, y);
		shareBoxSizes(); // the boxes taken in follow this graph's sizes from now on
	}

	// ============================================================================
	// toJSON — core (json& overload)
	//
	// Serializes the complete state of the GraphicalHypergraph into the supplied
	// json object. The caller decides whether to write it to a file or embed it
	// directly in a larger document (e.g. a Project save file).
	//
	// Schema — see toJSON(const std::string& path) for the full description.
	// ============================================================================
	void GraphicalHypergraph::toJSON(json& j) const {
		j["name"] = name_;
		j["id"] = id_;
		// The defaults it gives its new boxes, only those it has (see getBoxDefaults).
		if (!box_defaults_.empty()) {
			json defaults = json::object();
			if (box_defaults_.colour) defaults["colour"] = colorToHex(*box_defaults_.colour);
			if (box_defaults_.font_colour) defaults["font_colour"] = colorToHex(*box_defaults_.font_colour);
			if (box_defaults_.font_size) defaults["font_size"] = *box_defaults_.font_size;
			j["box_defaults"] = std::move(defaults);
		}

		// ── 1. Assign stable integer IDs to every node ────────────────────────────
		std::unordered_map<Node*, int> node_id;
		json nodes_arr = json::array();
		int nid = 0;
		for (const auto& n : all_nodes_) {
			node_id[n.get()] = nid++;
			json entry;
			entry["id"] = node_id[n.get()];
			entry["dummy"] = n->isDummy();
			if (n->isDummy())
				entry["name"] = n->getName();
			else
				attributesToJSON(n->getAttributes(), entry);
			entry["layer"] = n->getLayer();
			entry["desired_layer"] = n->getDesiredLayer();
			nodes_arr.push_back(std::move(entry));
		}
		j["nodes"] = std::move(nodes_arr);

		// ── 2. Assign stable integer IDs to every edge (originals then segments) ──
		std::unordered_map<Hyperedge*, int> edge_id;
		json edges_arr = json::array();
		int eid = 0;

		auto serialize_edge = [&](const HyperedgePtr& e, bool is_segment, int origin_id) {
			edge_id[e.get()] = eid++;
			json entry;
			entry["id"] = edge_id[e.get()];
			entry["segment"] = is_segment;
			entry["origin"] = is_segment ? json(origin_id) : json(nullptr);
			entry["layer"] = e->getLayer();
			if (!is_segment) {
				entry["continuous"] = !e->allEndsUncertain(); // false: dashed as a whole
				json uncertain_sources = json::array(), uncertain_targets = json::array();
				for (const auto& s : e->getSources())
					if (e->isSourceUncertain(s.get())) uncertain_sources.push_back(node_id.at(s.get()));
				for (const auto& t : e->getTargets())
					if (e->isTargetUncertain(t.get())) uncertain_targets.push_back(node_id.at(t.get()));
				if (!uncertain_sources.empty()) entry["uncertain_sources"] = std::move(uncertain_sources);
				if (!uncertain_targets.empty()) entry["uncertain_targets"] = std::move(uncertain_targets);
			}

			json srcs = json::array();
			for (const auto& s : e->getSources())
				srcs.push_back(node_id.at(s.get()));
			entry["sources"] = std::move(srcs);

			json tgts = json::array();
			for (const auto& t : e->getTargets())
				tgts.push_back(node_id.at(t.get()));
			entry["targets"] = std::move(tgts);

			edges_arr.push_back(std::move(entry));
		};

		for (const auto& [orig, segs] : all_hyperedges_) {
			serialize_edge(orig, false, -1);
			int orig_id = edge_id[orig.get()];
			for (const auto& seg : segs)
				serialize_edge(seg, true, orig_id);
		}
		j["edges"] = std::move(edges_arr);

		// ── 3. Layers (preserving node order and edge order) ──────────────────────
		json layers_arr = json::array();
		for (const auto& [idx, data] : layers_) {
			json layer_entry;
			layer_entry["index"] = idx;

			json layer_nodes = json::array();
			for (const auto& n : data.nodes)
				layer_nodes.push_back(node_id.at(n.get()));
			layer_entry["nodes"] = std::move(layer_nodes);

			json layer_edges = json::array();
			for (const auto& e : data.outgoing_edges)
				layer_edges.push_back(edge_id.at(e.get()));
			layer_entry["outgoing_edges"] = std::move(layer_edges);

			layers_arr.push_back(std::move(layer_entry));
		}
		j["layers"] = std::move(layers_arr);

		// ── 3b. Equivalence chains: members left to right, and their groups ──────
		// (see getCertaintyGroups). Left out when there are none.
		if (!equivalences_.empty()) {
			json chains = json::array();
			for (const auto& chain : equivalences_) {
				json members = json::array();
				for (const auto& m : chain.members) members.push_back(node_id.at(m.get()));
				chains.push_back({ {"members", std::move(members)},
					{"groups", getCertaintyGroups(chain.members.front())} });
			}
			j["equivalences"] = std::move(chains);
		}

		// ── 4. Layout data ────────────────────────────────────────────────────────
		json layout;

		json ll = json::object();
		for (const auto& [idx, y] : layer_layout_)
			ll[std::to_string(idx)] = y;
		layout["layer_layout"] = std::move(ll);

		// Written in the order of the boxes (and below, of the lines), not of the
		// maps, which follow memory addresses: the same graph always gives the
		// same text. Entries of boxes or lines no longer in the graph (the maps
		// keep them, see NodeLayout::node) are left out.
		std::vector<std::pair<int, const NodeLayout*>> placed;
		for (const auto& [raw, data] : node_layout_) {
			const auto id = node_id.find(raw);
			if (id != node_id.end() && data.node.lock().get() == raw) placed.push_back({ id->second, &data });
		}
		std::sort(placed.begin(), placed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

		json nl = json::array();
		for (const auto& [id, layout_of] : placed) {
			const NodeLayout& data = *layout_of;
			json ne;
			ne["node_id"] = id;
			ne["x"] = data.x;

			json sp = json::array();
			for (const auto& port : data.source_ports)
				if (const auto e = edge_id.find(port.edge); e != edge_id.end())
					sp.push_back({ {"edge_id", e->second}, {"x", port.x} });
			ne["source_ports"] = std::move(sp);

			json tp = json::array();
			for (const auto& port : data.target_ports)
				if (const auto e = edge_id.find(port.edge); e != edge_id.end())
					tp.push_back({ {"edge_id", e->second}, {"x", port.x} });
			ne["target_ports"] = std::move(tp);

			nl.push_back(std::move(ne));
		}
		layout["node_layout"] = std::move(nl);

		std::vector<std::pair<int, double>> heights;
		for (const auto& [raw, y] : edge_layout_) {
			const auto id = edge_id.find(raw);
			if (id != edge_id.end()) heights.push_back({ id->second, y });
		}
		std::sort(heights.begin(), heights.end());
		json el = json::array();
		for (const auto& [id, y] : heights)
			el.push_back({ {"edge_id", id}, {"y", y} });
		layout["edge_layout"] = std::move(el);

		j["layout"] = std::move(layout);
	}

	// ============================================================================
	// toJSON — file-path overload (thin wrapper)
	// ============================================================================
	void GraphicalHypergraph::toJSON(const std::string& path) const {
		json j;
		toJSON(j);
		std::ofstream file(path);
		if (!file.is_open())
			throw std::runtime_error("GraphicalHypergraph::toJSON: cannot open file: " + path);
		file << j.dump(2);
	}

	// ============================================================================
	// fromJSON — core (const json& overload)
	//
	// Reconstructs a GraphicalHypergraph from a json object previously produced
	// by toJSON(json&). Uses a two-pass approach:
	//
	//   Pass 1 — allocate all nodes and all original edges, build id->ptr maps.
	//   Pass 2 — allocate all segment edges (origin ptr is now available),
	//            wire parent/child relationships on nodes,
	//            reconstruct layers_, layout maps.
	//
	// Parent/child wiring mirrors createHyperedge exactly:
	//   - real->real pairs are derived from original edges.
	//   - All pairs involving at least one dummy are derived from segment edges,
	//     with the asymmetric rule that only the dummy side records the link,
	//     keeping real nodes unaware of the dummy routing infrastructure.
	// ============================================================================
	GraphicalHypergraph GraphicalHypergraph::fromJSON(const json& j, const LayoutSettings& settings) {
		GraphicalHypergraph g(j.at("name").get<std::string>());
		// The distances and box sizes it will be drawn with: the layout read is
		// checked against them, and is kept only if it follows them.
		g.layout_settings_ = settings.clamped();
		g.box_sizes_ = std::make_shared<const BoxSizes>(g.layout_settings_.box_sizes);
		// Restore the original identity so the JointGraphicalHypergraph can
		// recognise this graph even after a serialization round-trip.
		if (j.contains("id"))
			g.id_ = j.at("id").get<std::string>();
		// Files saved before diagrams had defaults of their own have none.
		if (j.contains("box_defaults")) {
			const json& defaults = j.at("box_defaults");
			if (defaults.contains("colour"))
				g.box_defaults_.colour = colorFromString(defaults.at("colour").get<std::string>());
			if (defaults.contains("font_colour"))
				g.box_defaults_.font_colour = colorFromString(defaults.at("font_colour").get<std::string>());
			if (defaults.contains("font_size"))
				g.box_defaults_.font_size = intFrom(defaults.at("font_size"));
		}

		// ── Pass 1a: allocate nodes ───────────────────────────────────────────────
		std::unordered_map<int, NodePtr> node_by_id;
		for (const auto& entry : j.at("nodes")) {
			int id = intFrom(entry.at("id"));
			bool dummy = entry.at("dummy").get<bool>();
			int layer = intFrom(entry.at("layer"));
			// Older files carry no desired layer: treat every node as un-overridden.
			int desired_layer = entry.contains("desired_layer") ? intFrom(entry.at("desired_layer")) : -1;

			NodePtr n = dummy ? std::make_shared<Node>()
				: std::make_shared<Node>(attributesFromJSON(entry));
			n->setLayer(layer);
			n->setDesiredLayer(desired_layer);
			if (!node_by_id.emplace(id, n).second) damaged("box id repeated: " + std::to_string(id));
			g.stamp(*n);
			g.all_nodes_.push_back(n);
		}

		// ── Pass 1b: allocate original edges ──────────────────────────────────────
		// Segments need their origin ptr, so originals must exist first.
		// toJSON guarantees originals always have lower IDs than their segments,
		// so a single forward pass over the edges array suffices here.
		std::unordered_map<int, HyperedgePtr> edge_by_id;

		const auto& edges_arr = j.at("edges");
		for (const auto& entry : edges_arr) {
			if (entry.at("segment").get<bool>()) continue;

			std::vector<NodePtr> sources, targets;
			for (int sid : intsFrom(entry.at("sources")))
				sources.push_back(node_by_id.at(sid));
			for (int tid : intsFrom(entry.at("targets")))
				targets.push_back(node_by_id.at(tid));

			auto e = std::make_shared<Hyperedge>(sources, targets);
			e->setLayer(intFrom(entry.at("layer")));
			// Files saved before line styles existed have only continuous lines.
			if (!entry.value("continuous", true)) e->setContinuous(false);
			else {
				std::vector<NodePtr> uncertain_sources, uncertain_targets;
				if (entry.contains("uncertain_sources"))
					for (int sid : intsFrom(entry.at("uncertain_sources"))) uncertain_sources.push_back(node_by_id.at(sid));
				if (entry.contains("uncertain_targets"))
					for (int tid : intsFrom(entry.at("uncertain_targets"))) uncertain_targets.push_back(node_by_id.at(tid));
				e->setUncertainEnds(uncertain_sources, uncertain_targets);
			}

			int id = intFrom(entry.at("id"));
			if (!edge_by_id.emplace(id, e).second) damaged("line id repeated: " + std::to_string(id));
			g.stamp(*e); // before it keys all_hyperedges_
			g.all_hyperedges_[e] = {};  // register with empty segment list
		}

		// ── Pass 2a: allocate segment edges ───────────────────────────────────────
		for (const auto& entry : edges_arr) {
			if (!entry.at("segment").get<bool>()) continue;

			int origin_id = intFrom(entry.at("origin"));
			HyperedgePtr& orig = edge_by_id.at(origin_id);

			std::vector<NodePtr> sources, targets;
			for (int sid : intsFrom(entry.at("sources")))
				sources.push_back(node_by_id.at(sid));
			for (int tid : intsFrom(entry.at("targets")))
				targets.push_back(node_by_id.at(tid));

			auto seg = std::make_shared<Hyperedge>(WeakHyperedgePtr(orig), sources, targets);
			seg->setLayer(intFrom(entry.at("layer")));

			int id = intFrom(entry.at("id"));
			if (!edge_by_id.emplace(id, seg).second) damaged("line id repeated: " + std::to_string(id));
			g.stamp(*seg);
			g.all_hyperedges_[orig].push_back(seg);
		}

		// ── Pass 2b: wire parent/child links ──────────────────────────────────────
		//
		// Original edges encode real->real pairs only.
		// Segment edges encode all pairs involving at least one dummy, with the
		// same asymmetric rule as createHyperedge: only the dummy side records
		// the link so that real nodes remain unaware of the dummy infrastructure.
		for (const auto& [orig, segs] : g.all_hyperedges_) {

			// real->real from the original edge.
			for (const auto& src : orig->getSources()) {
				if (src->isDummy()) continue;
				for (const auto& tgt : orig->getTargets()) {
					if (tgt->isDummy()) continue;
					src->addChild(tgt);
					tgt->addParent(src);
				}
			}

			// dummy-involving pairs from each segment edge.
			for (const auto& seg : segs) {
				for (const auto& src : seg->getSources()) {
					for (const auto& tgt : seg->getTargets()) {
						bool src_dummy = src->isDummy();
						bool tgt_dummy = tgt->isDummy();

						if (src_dummy && tgt_dummy) {
							src->addChild(tgt);
							tgt->addParent(src);
						}
						else if (src_dummy && !tgt_dummy) {
							// Only the dummy knows the real target.
							src->addChild(tgt);
						}
						else if (!src_dummy && tgt_dummy) {
							// Only the dummy knows the real source.
							tgt->addParent(src);
						}
						// real->real: already handled above via the original edge.
					}
				}
			}
		}

		// ── Pass 2c: reconstruct layers_ ─────────────────────────────────────────
		for (const auto& layer_entry : j.at("layers")) {
			int idx = intFrom(layer_entry.at("index"));
			LayerData& ld = g.layers_[idx];

			for (int nid : intsFrom(layer_entry.at("nodes")))
				ld.nodes.push_back(node_by_id.at(nid));
			for (int eid : intsFrom(layer_entry.at("outgoing_edges")))
				ld.outgoing_edges.push_back(edge_by_id.at(eid));
		}

		// ── Pass 2c': equivalence chains (files saved before they existed have none) ─
		if (j.contains("equivalences")) {
			for (const auto& entry : j.at("equivalences")) {
				EquivalenceChain chain;
				for (int nid : intsFrom(entry.at("members"))) chain.members.push_back(node_by_id.at(nid));
				const auto& groups = entry.at("groups");
				if (chain.members.size() < 2 || groups.size() != chain.members.size())
					throw std::runtime_error("GraphicalHypergraph::fromJSON: malformed equivalence chain");
				for (size_t k = 0; k < chain.members.size(); ++k)
					chain.group[chain.members[k].get()] = intFrom(groups[k]);
				g.equivalences_.push_back(std::move(chain));
			}
		}

		// ── Pass 2d: reconstruct layout maps ──────────────────────────────────────
		const auto& layout = j.at("layout");

		for (const auto& [key, val] : layout.at("layer_layout").items())
			g.layer_layout_[layerFromKey(key)] = val.get<double>();

		for (const auto& ne : layout.at("node_layout")) {
			int nid = intFrom(ne.at("node_id"));
			Node* raw = node_by_id.at(nid).get();
			NodeLayout& nl = g.node_layout_[raw];
			nl.x = ne.at("x").get<double>();
			nl.node = node_by_id.at(nid);

			for (const auto& port : ne.at("source_ports"))
				nl.source_ports.push_back({
					edge_by_id.at(intFrom(port.at("edge_id"))).get(),
					port.at("x").get<double>()
					});
			for (const auto& port : ne.at("target_ports"))
				nl.target_ports.push_back({
					edge_by_id.at(intFrom(port.at("edge_id"))).get(),
					port.at("x").get<double>()
					});
		}

		for (const auto& ee : layout.at("edge_layout")) {
			int eid = intFrom(ee.at("edge_id"));
			double y = ee.at("y").get<double>();
			g.edge_layout_[edge_by_id.at(eid).get()] = y;
		}

		g.shareBoxSizes(); // the sizes layoutProblem measures the boxes by
		// Nothing below (nor any edit or layout later) may see a graph that is
		// not well formed: a damaged or crafted file stops here.
		g.checkWellFormed();
		// A layout that cannot be drawn as it is (incomplete, not matching the
		// lines, or breaking the drawing rules for these settings) is dropped
		// rather than refusing the file: the boxes and connections are what
		// matter, and whoever opens it lays it out again (Project::load, paste).
		if (g.layoutProblem()) {
			g.layer_layout_.clear();
			g.node_layout_.clear();
			g.edge_layout_.clear();
		}

		// Port y-coordinates are not persisted: they follow from the layer y's,
		// the port x's and each node's shape.
		g.assignPortYCoordinates();
		g.refreshUncertainPorts(); // Port::uncertain comes from the connections, not the file

		return g;
	}

	// ============================================================================
	// checkWellFormed
	//
	// The checks are listed in the header. Each failure names what was wrong
	// (for whoever looks into the file) under one message for the user.
	// ============================================================================
	void GraphicalHypergraph::checkWellFormed() const {
		auto fail = [](const std::string& what) {
			throw std::runtime_error(text(LogicText::tr("El esquema guardado está dañado (%1)."), what));
		};
		auto layerText = [](int layer) { return std::to_string(layer); };

		// ── Boxes and layers ──────────────────────────────────────────────────────
		std::unordered_set<const Node*> nodes;
		if (box_defaults_.font_size && (*box_defaults_.font_size < 1 || *box_defaults_.font_size > 400))
			fail("default font size " + std::to_string(*box_defaults_.font_size));
		for (const auto& n : all_nodes_) {
			if (!n) fail("null box");
			if (!nodes.insert(n.get()).second) fail("box listed twice");
			if (!n->isDummy()) {
				const int size = n->getAttributes().font_size;
				if (size < 1 || size > 400) fail("font size " + std::to_string(size));
			}
		}
		std::unordered_set<const Node*> placed;
		int expected_layer = 0;
		for (const auto& [index, data] : layers_) {
			if (index != expected_layer) fail("layer " + layerText(index) + " where " + layerText(expected_layer) + " was expected");
			++expected_layer;
			if (data.nodes.empty()) fail("empty layer " + layerText(index));
			for (const auto& n : data.nodes) {
				if (!n || !nodes.count(n.get())) fail("unknown box in layer " + layerText(index));
				if (!placed.insert(n.get()).second) fail("box in two layers");
				if (n->getLayer() != index) fail("box in layer " + layerText(index) + " says layer " + layerText(n->getLayer()));
			}
		}
		if (placed.size() != nodes.size()) fail("box in no layer");
		for (const auto& n : all_nodes_) {
			const int desired = n->getDesiredLayer();
			if (desired < -1 || desired > n->getLayer())
				fail("desired layer " + std::to_string(desired) + " of a box in layer " + layerText(n->getLayer()));
		}

		// ── Connections ───────────────────────────────────────────────────────────
		std::unordered_set<const Hyperedge*> edges;
		for (const auto& [orig, segments] : all_hyperedges_) {
			edges.insert(orig.get());
			for (const auto& seg : segments) {
				if (!seg || !edges.insert(seg.get()).second) fail("segment listed twice");
			}
		}
		std::unordered_map<const Hyperedge*, int> registered;
		for (const auto& [index, data] : layers_) {
			for (const auto& e : data.outgoing_edges) {
				if (!e || !edges.count(e.get())) fail("unknown line in layer " + layerText(index));
				if (!registered.emplace(e.get(), index).second) fail("line registered twice");
				if (e->getLayer() != index) fail("line in layer " + layerText(index) + " says layer " + layerText(e->getLayer()));
			}
		}

		auto checkEnds = [&](const Hyperedge& e) {
			if (e.getSources().empty() || e.getTargets().empty()) fail("line without sources or targets");
			std::unordered_set<const Node*> sources, targets;
			for (const auto& s : e.getSources()) {
				if (!s || !nodes.count(s.get())) fail("line from an unknown box");
				if (!sources.insert(s.get()).second) fail("source repeated in a line");
			}
			for (const auto& t : e.getTargets()) {
				if (!t || !nodes.count(t.get())) fail("line to an unknown box");
				if (!targets.insert(t.get()).second) fail("target repeated in a line");
				if (sources.count(t.get())) fail("line from a box to itself");
			}
		};

		// Each dummy: the segment that reaches it and the one that leaves it.
		std::unordered_map<const Node*, const Hyperedge*> into_dummy, out_of_dummy;
		for (const auto& [orig, segments] : all_hyperedges_) {
			checkEnds(*orig);
			if (orig->isSegment()) fail("segment listed as a line");
			int lowest_source = INT_MIN, highest_target = INT_MAX;
			for (const auto& s : orig->getSources()) {
				if (s->isDummy()) fail("line from a dummy");
				lowest_source = std::max(lowest_source, s->getLayer());
			}
			for (const auto& t : orig->getTargets()) {
				if (t->isDummy()) fail("line to a dummy");
				highest_target = std::min(highest_target, t->getLayer());
			}
			if (lowest_source >= highest_target) fail("line going up or sideways");

			bool is_short = true;
			for (const auto& s : orig->getSources()) is_short = is_short && s->getLayer() == orig->getLayer();
			for (const auto& t : orig->getTargets()) is_short = is_short && t->getLayer() == orig->getLayer() + 1;
			if (is_short != registered.count(orig.get()) > 0) fail(is_short ? "short line not registered" : "long line registered");
			if (is_short != segments.empty()) fail(is_short ? "short line split into segments" : "long line not split");

			for (const auto& seg : segments) {
				checkEnds(*seg);
				if (!seg->isSegment() || seg->getOrigin().lock() != orig) fail("segment of another line");
				if (!registered.count(seg.get())) fail("segment not registered");
				for (const auto& s : seg->getSources()) {
					if (s->getLayer() != seg->getLayer()) fail("segment longer than a layer");
					if (s->isDummy()) {
						if (!out_of_dummy.emplace(s.get(), seg.get()).second) fail("dummy leaving by two segments");
					}
					else if (!orig->containsSource(s)) fail("segment from a box its line does not start at");
				}
				for (const auto& t : seg->getTargets()) {
					if (t->getLayer() != seg->getLayer() + 1) fail("segment longer than a layer");
					if (t->isDummy()) {
						if (!into_dummy.emplace(t.get(), seg.get()).second) fail("dummy reached by two segments");
					}
					else if (!orig->containsTarget(t)) fail("segment to a box its line does not end at");
				}
			}
		}
		for (const auto& n : all_nodes_) {
			if (!n->isDummy()) continue;
			const auto in = into_dummy.find(n.get());
			const auto out = out_of_dummy.find(n.get());
			if (in == into_dummy.end() || out == out_of_dummy.end()) fail("dummy not on a line");
			if (in->second->getOrigin().lock() != out->second->getOrigin().lock()) fail("dummy shared by two lines");
		}

		// ── Equivalence chains ────────────────────────────────────────────────────
		std::unordered_set<const Node*> chained;
		for (const auto& chain : equivalences_) {
			if (chain.members.size() < 2) fail("equivalence chain of one box");
			const int layer = chain.members.front() ? chain.members.front()->getLayer() : -1;
			std::vector<std::ptrdiff_t> positions;
			for (const auto& m : chain.members) {
				if (!m || !nodes.count(m.get()) || m->isDummy()) fail("equivalence of an unknown box");
				if (!chained.insert(m.get()).second) fail("box in two equivalence chains");
				if (m->getLayer() != layer) fail("equivalent boxes in different layers");
				if (!chain.group.count(m.get())) fail("equivalent box without a certainty group");
				const auto& row = layers_.at(layer).nodes;
				positions.push_back(std::find(row.begin(), row.end(), m) - row.begin());
			}
			const auto& row = layers_.at(layer).nodes;
			for (size_t k = 1; k < positions.size(); ++k) {
				if (positions[k] <= positions[k - 1]) fail("equivalent boxes out of order");
				for (auto q = positions[k - 1] + 1; q < positions[k]; ++q)
					if (!row[static_cast<size_t>(q)]->isDummy()) fail("a box between equivalent boxes");
			}
		}

	}

	// ============================================================================
	// layoutProblem
	//
	// Whether the layout read can be drawn as it is (see checkWellFormed for
	// what that takes). Only run on a graph checkWellFormed accepted.
	// ============================================================================
	std::optional<std::string> GraphicalHypergraph::layoutProblem() const {
		auto fail = [](const std::string& what) { throw what; };
		auto layerText = [](int layer) { return std::to_string(layer); };
		const LayoutSettings& settings = layout_settings_;
		// Room for rounding in the sums that made the coordinates.
		constexpr double EPS = 1e-6;
		// Farther than any drawing reaches: a coordinate beyond it is damage,
		// and would overflow the view's arithmetic.
		constexpr double FAR = 1e9;
		auto sane = [&](double v) { return std::isfinite(v) && std::abs(v) <= FAR; };

		std::unordered_set<const Node*> nodes;
		for (const auto& n : all_nodes_) nodes.insert(n.get());
		std::unordered_set<const Hyperedge*> edges;
		std::unordered_map<const Hyperedge*, int> registered;
		for (const auto& [orig, segments] : all_hyperedges_) {
			edges.insert(orig.get());
			for (const auto& seg : segments) edges.insert(seg.get());
		}
		for (const auto& [index, data] : layers_)
			for (const auto& e : data.outgoing_edges) registered.emplace(e.get(), index);

		try {
		if (layer_layout_.empty() && node_layout_.empty() && edge_layout_.empty()) return "no layout";

		// ── What there is: a height for every layer and line, a place for every
		//    box, and each box's ports exactly the lines it starts and ends ──────
		for (const auto& [index, data] : layers_) {
			const auto y = layer_layout_.find(index);
			if (y == layer_layout_.end() || !sane(y->second)) fail("layer " + layerText(index) + " without a height");
		}
		if (layer_layout_.size() != layers_.size()) fail("height of a layer that does not exist");
		for (const auto& [edge, y] : edge_layout_) {
			if (!edges.count(edge) || !sane(y)) fail("height of an unknown line");
		}
		for (const auto& [edge, layer] : registered) {
			if (!edge_layout_.count(const_cast<Hyperedge*>(edge))) fail("line without a height");
		}
		for (const auto& [raw, layout] : node_layout_) {
			if (!nodes.count(raw) || layout.node.lock().get() != raw) fail("place of an unknown box");
		}
		for (const auto& n : all_nodes_) {
			const auto it = node_layout_.find(n.get());
			if (it == node_layout_.end() || !sane(it->second.x)) fail("box without a place");
			// The ports are the lines registered in its layer that start at it,
			// and those registered in the layer above that end at it (see
			// PortAssigner::buildPorts), each once.
			std::multiset<const Hyperedge*> want_sources, want_targets, have_sources, have_targets;
			for (const auto& e : layers_.at(n->getLayer()).outgoing_edges)
				if (e->containsSource(n)) want_sources.insert(e.get());
			if (n->getLayer() > 0)
				for (const auto& e : layers_.at(n->getLayer() - 1).outgoing_edges)
					if (e->containsTarget(n)) want_targets.insert(e.get());
			for (const auto& port : it->second.source_ports) {
				if (!sane(port.x)) fail("port without a place");
				have_sources.insert(port.edge);
			}
			for (const auto& port : it->second.target_ports) {
				if (!sane(port.x)) fail("port without a place");
				have_targets.insert(port.edge);
			}
			if (have_sources != want_sources || have_targets != want_targets) fail("ports that do not match the lines");
		}

		// ── The drawing rules, with these settings ───────────────────────────────
		auto xOf = [&](const Node* n) { return node_layout_.at(const_cast<Node*>(n)).x; };

		// Layers go down, each far enough below the one above for its tallest
		// box (assignYCoordinates: at least layer_gap between the boxes, more
		// with bars in between).
		for (const auto& [index, data] : layers_) {
			if (index == 0) continue;
			const double above = layer_layout_.at(index - 1);
			const double need = getLayerHeight(index - 1) / 2.0 + settings.layer_gap + getLayerHeight(index) / 2.0;
			if (above - layer_layout_.at(index) < need - EPS) fail("layer " + layerText(index) + " too close to the one above");
		}

		// Each row left to right in its order, neighbours at least their half
		// widths plus block_sep apart (assignXCoordinates; two dummies, which
		// port assignment may bring closer, keep MIN_VERTICAL_SEP).
		for (const auto& [index, data] : layers_) {
			for (size_t i = 1; i < data.nodes.size(); ++i) {
				const Node* a = data.nodes[i - 1].get();
				const Node* b = data.nodes[i].get();
				double need = (a->getWidth() + b->getWidth()) * 0.5;
				need = (a->isDummy() && b->isDummy()) ? std::max(need, MIN_VERTICAL_SEP) : need + settings.block_sep;
				if (xOf(b) - xOf(a) < need - EPS) fail("boxes of layer " + layerText(index) + " out of order or too close");
			}
		}

		// A real box's lines leave and arrive within its outline (port assignment
		// keeps them within its width); two on one side never at the same x.
		for (const auto& n : all_nodes_) {
			if (n->isDummy()) continue;
			const NodeLayout& layout = node_layout_.at(n.get());
			const double half = n->getWidth() / 2.0;
			for (const auto* ports : { &layout.source_ports, &layout.target_ports }) {
				std::vector<double> xs;
				for (const auto& port : *ports) {
					if (port.x < layout.x - half - EPS || port.x > layout.x + half + EPS) fail("port outside its box");
					xs.push_back(port.x);
				}
				std::sort(xs.begin(), xs.end());
				if (std::adjacent_find(xs.begin(), xs.end(), [&](double l, double r) { return r - l < EPS; }) != xs.end())
					fail("two ports at the same place");
			}
		}

		// The bars of each layer gap (assignYCoordinates): a line going straight
		// down has its bar at the bottom of the row above; any other bar lies
		// layer_gap or more from both rows, and two bars whose spans come within
		// MIN_VERTICAL_SEP of each other are horizontal_sep or more apart.
		for (const auto& [index, data] : layers_) {
			if (data.outgoing_edges.empty()) continue;
			const auto below = layers_.find(index + 1);
			if (below == layers_.end()) fail("lines below the last layer");
			struct Span { double xmin = std::numeric_limits<double>::max(), xmax = std::numeric_limits<double>::lowest(); };
			std::unordered_map<const Hyperedge*, Span> spans;
			for (const auto& e : data.outgoing_edges) spans[e.get()];
			auto widen = [&](const std::vector<Port>& ports) {
				for (const auto& port : ports) {
					const auto s = spans.find(port.edge);
					if (s == spans.end()) continue;
					s->second.xmin = std::min(s->second.xmin, port.x);
					s->second.xmax = std::max(s->second.xmax, port.x);
				}
			};
			for (const auto& n : data.nodes) widen(node_layout_.at(n.get()).source_ports);
			for (const auto& n : below->second.nodes) widen(node_layout_.at(n.get()).target_ports);

			const double row_above = layer_layout_.at(index) - getLayerHeight(index) / 2.0;
			const double row_below = layer_layout_.at(index + 1) + getLayerHeight(index + 1) / 2.0;
			struct Bar { Span span; double y; };
			std::vector<Bar> bars;
			for (const auto& e : data.outgoing_edges) {
				const Span& span = spans.at(e.get());
				const double y = edge_layout_.at(e.get());
				if (span.xmin == span.xmax) {
					if (std::abs(y - row_above) > EPS) fail("straight line with a bar");
					continue;
				}
				if (y > row_above - settings.layer_gap + EPS || y < row_below + settings.layer_gap - EPS)
					fail("bar too close to the boxes in layer gap " + layerText(index));
				bars.push_back({ span, y });
			}
			for (size_t a = 0; a < bars.size(); ++a)
				for (size_t b = a + 1; b < bars.size(); ++b) {
					const bool overlap = bars[a].span.xmin - MIN_VERTICAL_SEP <= bars[b].span.xmax &&
						bars[b].span.xmin <= bars[a].span.xmax + MIN_VERTICAL_SEP;
					if (overlap && std::abs(bars[a].y - bars[b].y) < settings.horizontal_sep - EPS)
						fail("bars on top of each other in layer gap " + layerText(index));
				}
		}
		}
		catch (const std::string& what) { return what; }
		return std::nullopt;
	}

	// ============================================================================
	// fromJSON — file-path overload (thin wrapper)
	// ============================================================================
	GraphicalHypergraph GraphicalHypergraph::fromJSON(const std::string& path) {
		std::ifstream file(path);
		if (!file.is_open())
			throw std::runtime_error("GraphicalHypergraph::fromJSON: cannot open file: " + path);

		json j;
		try {
			file >> j;
		}
		catch (const json::parse_error& e) {
			throw std::runtime_error(
				std::string("GraphicalHypergraph::fromJSON: JSON parse error: ") + e.what());
		}

		return fromJSON(j);
	}

} // namespace hypergraph_logic