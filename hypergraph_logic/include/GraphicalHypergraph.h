#pragma once

#include "Hypergraph.h"
#include "LayoutTypes.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <utility>
#include <unordered_set>
#include <string>

using json = nlohmann::json;

namespace port_assignment_internal { struct PortAssigner; };

namespace hypergraph_logic {

	// ── Port ──────────────────────────────────────────────────────────────────────
	//
	// A single connection point between a node and a hyperedge, carrying the
	// coordinates at which the vertical segment of the edge leaves or arrives
	// at the node.
	//
	// x is fixed by port assignment (stage 4), which only cares about the node's
	// width. y is fixed afterwards by assignYCoordinates (stage 5): the shape is
	// inscribed in its getWidth() x getHeight() box and y is where the vertical
	// line through x meets the shape's boundary — the bottom half for source
	// ports, the top half for target ports. For rectangles that is always the
	// box's bottom/top edge; for circles and rhombi it gets closer to the node's
	// centre the further x is from it. Dummy ports sit exactly on the layer's y.
	//
	// uncertain mirrors the connection's mark for this node (see
	// Hyperedge::isSourceUncertain / isTargetUncertain): the user is not sure this
	// node belongs to the connection, so the part of the line that only exists to
	// reach this port is drawn discontinuous. Always false on dummy nodes. It is
	// refreshed by refreshUncertainPorts(), which computeLayout() calls.
	//
	struct Port {
		Hyperedge* edge = nullptr;  // The hyperedge this port belongs to.
		double x = 0.0;             // Assigned x coordinate on the node's top/bottom edge.
		double y = 0.0;             // Assigned y coordinate on the node's boundary.
		bool uncertain = false;     // The connection is doubted at this node.
	};

	// ── NodeLayout ────────────────────────────────────────────────────────────────
	//
	// All layout data associated with a single node.
	struct NodeLayout {
		double x = 0.0;                 // Assigned x coordinate of the node centre by Brandes-Köpf.
		// The node this entry was laid out for. The map is keyed by raw pointer and entries of
		// deleted nodes are not erased, so a new node allocated at the same address would look
		// already laid out: an entry only counts while this is alive and is that very node.
		std::weak_ptr<Node> node;
		std::vector<Port> source_ports; // Ports for edges leaving this node (going downward).
		std::vector<Port> target_ports; // Ports for edges arriving at this node (from above).
	};

	// ============================================================================
	// GraphicalHypergraph
	//
	// Extends Hypergraph with all necessary functionality to support graphical
	// layout and rendering. This includes:
	// 1) Crossing minimization via Global Sifting.
	// 2) Node coordinate assignment via Brandes-Köpf algorithm.
	// 3) Removing horizontal overlapping of hyperedges in each layer with an MIP.
	// 4) Assigning ports to the hyperedges and removing vertical overlapping.
	// 5) Assigning y coordinate for the horizontal span of hyperedges.
	//
	// All the techniques used are based on the paper below:
	// Fridman, G., Vasiliev, Y., Puhkalo, V., & Ryzhov, V. (2021).
	// "A Mixed-Integer Program for Drawing Orthogonal Hyperedges
	// in a Hierarchical Hypergraph."
	// In: Mathematics 9, no. 16: 1903.
	// DOI: 10.3390/math9161903
	// ============================================================================
	class GraphicalHypergraph : public Hypergraph {
	public:
		explicit GraphicalHypergraph(const std::string& name);

		// ── Unique identity ───────────────────────────────────────────────────────
		//
		// Every GraphicalHypergraph receives a unique ID at construction time,
		// generated from a process-wide monotonically increasing counter. The ID
		// is preserved through clone() and toJSON()/fromJSON() so that the
		// JointGraphicalHypergraph can recognise a graph it has already
		// incorporated even after the graph has been serialized and reloaded.
		//
		const std::string& getId() const { return id_; }

		// ── Stage 1: crossing minimisation ────────────────────────────────────────
		//
		// Runs Global Sifting to reorder nodes within each layer so as to
		// minimise the total number of edge crossings.
		//
		//   sifting_rounds — maximum number of full passes over all nodes.
		//                    Terminates early when no improvement is found.
		//                    Default: 10 (empirical).
		//
		// Returns the total crossing count of the final ordering.
		//
		int minimizeCrossings() {
			return Hypergraph::minimizeCrossingsMIP();
		}

		// ── Stage 2: node x-coordinates ───────────────────────────────────────────
		//
		// Assigns an x-coordinate to every node using the Brandes-Köpf algorithm.
		//
		void assignXCoordinates();

		// ── computeLayout ─────────────────────────────────────────────────────────
		//
		// Run the complete layout pipeline, executing stages 2-5 in order.
		// After this call, all layout data is known and the hypergraph can
		// be represented graphically.
		//
		// The time its solvers may take is the budget given (see SolveBudget);
		// without one, SolveBudget::full(). Editors give SolveBudget::quick()
		// after ordinary edits.
		//
		void computeLayout(const std::set<int>& mip_layers, const SolveBudget& budget);
		void computeLayout(const std::set<int>& mip_layers);
		void computeLayout();

		// Called as each step of computeLayout starts (see LayoutStage), from
		// the thread running the layout; empty to stop. Copies of the graph do
		// not keep it.
		void setLayoutStageListener(std::function<void(LayoutStage)> listener) {
			stage_listener_.call = std::move(listener);
		}

		// ── Layout settings ───────────────────────────────────────────────────────
		//
		// The distances the drawing keeps (see LayoutSettings). setLayoutSettings
		// brings them inside their ranges and redraws the graph with them, keeping
		// the order of its boxes and bars; nothing happens if they do not change.
		// They are kept by clone(), copyOf() and duplicate(), but not saved by
		// toJSON(): they belong to the project, which hands them to its graphs.
		//
		// Their box sizes are shared by every box of the graph (Node::setBoxSizes):
		// the graph gives them to its boxes whenever it lays itself out, and to the
		// ones it takes from another graph (mergeFrom) or copies (clone).
		//
		const LayoutSettings& getLayoutSettings() const { return layout_settings_; }
		void setLayoutSettings(const LayoutSettings& settings);

		// ── Box defaults ──────────────────────────────────────────────────────────
		//
		// What this diagram gives its new boxes on top of its project's defaults
		// (see BoxDefaults). Unlike the layout settings they are the diagram's
		// own: kept by clone() and duplicate(), and saved by toJSON().
		//
		const BoxDefaults& getBoxDefaults() const { return box_defaults_; }
		void setBoxDefaults(const BoxDefaults& defaults) { box_defaults_ = defaults; }

		// ── refreshUncertainPorts ─────────────────────────────────────────────────
		//
		// Copies each connection's uncertain ends into Port::uncertain on the
		// real nodes' ports. Cheap and layout-neutral: marking an end does not move
		// anything, so callers that only change marks need this, not computeLayout.
		//
		void refreshUncertainPorts();

		// ── setHyperedgeOrder ─────────────────────────────────────────────────────
		//
		// Replaces the left-to-right order of the hyperedges leaving layer (the
		// order computeLayout's MIP chooses) with order, which must hold exactly
		// the same hyperedges; otherwise std::invalid_argument is thrown and
		// nothing changes. Only the stored order changes: call computeLayout({})
		// afterwards to redraw with it. Used to undo a change whose layout
		// reordered the bars, reproducing the previous drawing exactly.
		//
		void setHyperedgeOrder(int layer, const std::vector<HyperedgePtr>& order);

		// ── relocateNodeInLayer ───────────────────────────────────────────────────
		//
		// Allows the user to permute the nodes in a layer by providing a new
		// x coordinate for the node being moved. The coordinate is interpreted
		// only as an ordering signal — actual coordinates are reassigned by
		// computeLayout() which is called internally at the end.
		//
		// Equivalence chains (see Hypergraph::addEquivalence) stay together:
		//   - A member dropped within its chain's reorder span (chainReorderSpan:
		//     up to the nearest real box of no part of it, on either side) goes
		//     where its x puts it, as any node would: only members and dummies are
		//     there, so it may change places with other members and pass dummies,
		//     between them or around the chain. The chain takes the order the layer
		//     gives its members; certainty groups go with the boxes.
		//   - A member dropped past such a box takes its whole chain along, as it
		//     is, moved by as much as it was dragged: the chain has to pass the box.
		//   - Any other node dropped inside a chain goes to its nearer end.
		// Throws std::invalid_argument if the order of the layer does not change.
		//
		void relocateNodeInLayer(const NodePtr& node, double new_x_coordinate,
								std::set<int>* out_altered_layers = nullptr);

		// ── placeAtX ──────────────────────────────────────────────────────────────
		//
		// Right after relocateNodeToLayer: puts node (with its chain, as it is) where
		// x puts it in its new layer, as if moved straight down or up into it, x
		// being where the user dropped it in the layout as it was before the move
		// (which this does not recompute). The nodes the move made there (new
		// dummies) first take the places their guessed x gives them, and count at
		// that x (see placeByPosition). Dropped inside another chain, it goes to its
		// nearer end. If it has children and passed nodes with children too, the
		// layers below are sifted, its subgraph following it; out_altered_layers
		// collects the layers whose hyperedges may span differently.
		void placeAtX(const NodePtr& node, double x, std::set<int>* out_altered_layers = nullptr);

		// ── chainReorderSpan ──────────────────────────────────────────────────────
		//
		// Where a member of a chain can be dropped to change its place in the chain
		// (see relocateNodeInLayer): the open interval of x between the nearest real
		// boxes of no part of the chain on its left and on its right (infinite where
		// there is none). Dummies do not bound it: a chain may hold them. nullopt
		// for a node of no chain, or before any layout.
		std::optional<std::pair<double, double>> chainReorderSpan(const Node* member) const;

		// ── relocateNodeToLayer ───────────────────────────────────────────────────
		//
		// Allows the user to move current node to the layer which span corresponds 
		// to new_y_coordinate. The span of a layer is calculated as follows:
		//	[ ( h(next(layer)) + h(layer) ) / 2, ( h(prev(layer)) + h(layer) ) / 2 ]
		// If there were no deepest layers the lower bound will be computed as:
		//				h(layer) - (H(layer) + layer_gap) / 2
		// If there were no shallowest layers the upper bound will be computed as:
		//				h(layer) + (H(layer) + layer_gap) / 2
		// where H(layer) is the height of the layer's tallest node. A coordinate
		// above every span (past h(shallowest) + (H(shallowest) + layer_gap) / 2)
		// requests a new shallowest layer, and one below every span (past
		// h(deepest) - (H(deepest) + layer_gap) / 2) a new deepest one: the same
		// half gap on both sides.
		// The layer is chosen by layerForY.
		//
		void relocateNodeToLayer(const NodePtr& node, double new_y_coordinate, 
									std::set<int>* out_altered_layers = nullptr);

		// ── layerForY ─────────────────────────────────────────────────────────────
		//
		// Returns the layer whose span (see relocateNodeToLayer) contains y: -1 when
		// y asks for a new shallowest layer, deepest + 1 when it asks for a new
		// deepest one, and 0 when no layout has been computed yet (empty graph).
		// The result is exactly what relocateNodeToLayer and createNode expect.
		//
		int layerForY(double y) const;

		// ── getX ──────────────────────────────────────────────────────────────────
		//
		// Returns the assigned x coordinate of the given node's centre.
		//
		double getX(const NodePtr& node) const;

		// ── Layout data accessors (read-only, for the graphical engine) ───────────

		// ── getNodeLayout ─────────────────────────────────────────────────────────
		//
		// Returns the full node layout map so that the graphical engine can read
		// each node's x coordinate and port assignments for rendering.
		// The map keys are raw Node pointers owned by this graph. The reference
		// is valid until the next call to computeLayout() or any mutating operation.
		//
		const std::unordered_map<Node*, NodeLayout>& getNodeLayout() const {
			return node_layout_;
		}

		// ── getEdgeLayout ─────────────────────────────────────────────────────────
		//
		// Returns the edge layout map so that the graphical engine can read the
		// y coordinate of each original hyperedge's horizontal bar.
		//
		const std::unordered_map<Hyperedge*, double>& getEdgeLayout() const {
			return edge_layout_;
		}

		// ── getLayerLayout ────────────────────────────────────────────────────────
		//
		// Returns the layer layout map so that the graphical engine can read the
		// y coordinate of each layer's node row.
		//
		const std::unordered_map<int, double>& getLayerLayout() const {
			return layer_layout_;
		}

		// ── saveLayout / restoreLayout ────────────────────────────────────────────
		//
		// A copy of the drawing (every box's x and ports, every bar's height and
		// every layer's y) that does not point at the graph's objects: boxes and
		// connections are named by their place in getAllNodes() and
		// getAllHyperedges(), so it also fits a copy of the graph (clone()).
		//
		// restoreLayout puts the drawing back exactly, without running any solver
		// (whose time limits could give a different one), and returns true. If
		// the graph no longer has the same boxes and connections, on the same
		// layers and joined the same way, it changes nothing and returns false.
		struct SavedLayout {
			struct SavedPort { int edge = -1; double x = 0.0, y = 0.0; bool uncertain = false; };
			struct SavedNode { int node = -1; double x = 0.0; std::vector<SavedPort> source_ports, target_ports; };
			std::vector<int> shape; // the boxes' layers and the connections' ends, to recognise the graph
			std::vector<SavedNode> nodes;
			std::vector<std::pair<int, double>> edges;  // (connection, bar height)
			std::vector<std::pair<int, double>> layers; // (layer, y)
		};
		SavedLayout saveLayout() const;
		bool restoreLayout(const SavedLayout& saved);

		// ── Persistence ───────────────────────────────────────────────────────────

		// ── toJSON ────────────────────────────────────────────────────────────────
		//
		// Serializes the complete state of the graph into a nlohmann::json object.
		// Use this overload to embed the graph directly into a larger JSON document
		// (e.g. a Project save file) without touching the filesystem.
		//
		void toJSON(nlohmann::json& j) const;

		// Convenience overload: serializes to a JSON file at the given path.
		// Throws std::runtime_error if the file cannot be opened for writing.
		void toJSON(const std::string& path) const;

		// ── fromJSON ──────────────────────────────────────────────────────────────
		//
		// Static factory that reconstructs a GraphicalHypergraph from a
		// nlohmann::json object previously produced by toJSON(json&). Use this
		// overload to deserialize a graph that is embedded in a larger document.
		// The unique ID stored in the object is restored exactly.
		//
		// A file is something anyone can write, and the layout code trusts the
		// graph it is given (layer numbers index vectors, lines must go down).
		// So the graph read is checked in full before it is returned (see
		// checkWellFormed): one that is not well formed throws
		// std::runtime_error, as a damaged file, instead of reaching the layout.
		//
		// The graph takes the given layout settings (those of the project it
		// opens in). Its saved layout is kept only if it can be drawn as it is
		// with them (see layoutProblem); otherwise it has none, and whoever
		// opens it lays it out.
		//
		static GraphicalHypergraph fromJSON(const nlohmann::json& j, const LayoutSettings& settings = {});

		// Convenience overload: deserializes from a JSON file at the given path.
		// Throws std::runtime_error if the file cannot be opened or the JSON is
		// malformed.
		static GraphicalHypergraph fromJSON(const std::string& path);

		// ============================================================================
		// Blocks
		//
		// A block is a connected component: a maximal set of boxes linked by
		// connections or equivalences (dummies included). Its span is [min(x - width/2),
		// max(x + width/2)] over its boxes, and the occupied regions are the union
		// of all spans, merged into disjoint closed intervals. Both are computed
		// from the current structure and layout on every call (linear in the size
		// of the graph), so they always match whatever operation ran last.
		//
		// A block has no connection to anything outside it, so it can be removed,
		// or moved as a whole, sideways and up or down:
		//
		//   - click_x: placement among the other blocks' regions. An x inside a
		//     region goes right before that region if it is in its left half,
		//     right after it otherwise (the exact middle goes after); any other x
		//     is used as it is (placementPoint). In every layer the block's boxes
		//     are inserted, as one run, between the boxes centred left of that
		//     point and the rest.
		//   - top_layer: the layer its shallowest box ends up in, keeping the
		//     block's own shape. A negative value opens new layers above
		//     everything (like relocateNodeToLayer(node, -1)); a value past the
		//     deepest layer puts the block right below everything. Layers left
		//     empty are closed up, so the block ends up level with the content
		//     that was at top_layer.
		//
		// Only the vertical move takes top_layer; only the horizontal one, click_x
		// (the block then keeps its current horizontal place, re-evaluated with
		// the same rule in its new layers); the three-argument form does both.
		// Afterwards the graph is laid out again (no crossing minimization nor
		// bar-ordering MIP: a block's own crossings do not change), and every
		// box's layer override is refreshed so the moved boxes keep their new
		// layers under later operations. Removing closes up the layers left
		// empty and lays the graph out again too.
		//
		// A box that is not in the graph throws std::invalid_argument, and so
		// does a vertical-only move that would leave the block where it is.
		// ============================================================================

		struct Block {
			std::vector<Node*> nodes;  // dummies included
			double left = 0.0;         // span (from the current layout)
			double right = 0.0;
		};

		std::vector<Block> getBlocks() const;
		std::vector<std::pair<double, double>> getOccupiedRegions() const;

		// The regions of every block but those of group (what a group being moved
		// is placed among), and where placement puts a group dropped at click_x
		// given such regions. For previews of a move.
		std::vector<std::pair<double, double>> getOccupiedRegionsExcluding(const std::unordered_set<Node*>& group) const;
		static double placementPoint(const std::vector<std::pair<double, double>>& regions, double click_x);

		// Boxes (dummies included) of the block that contains box.
		std::unordered_set<Node*> getComponentNodes(const Node* box) const { return componentNodesOf(box); }

		void moveComponent(const Node* box, double click_x);
		void moveComponentToLayer(const Node* box, int top_layer);
		void moveComponent(const Node* box, double click_x, int top_layer);
		void removeComponent(const Node* box);

		// ── Copying and pasting a closed group of boxes ───────────────────────────
		//
		// copyOf: a new graph (with an ID of its own) holding only the given
		// boxes, which must be a closed group (whole blocks: getComponentNodes,
		// a joint's getHypergraphNodes, or every box), with their connections,
		// line styles, uncertain marks and layout. The layers left empty above
		// them are closed up, so the copy starts at layer 0. A group linked to a
		// box outside it throws std::invalid_argument, and an empty one gives an
		// empty graph.
		//
		// duplicate: an exact copy of the whole graph with an ID of its own, so
		// a joint does not take it for the original.
		//
		// paste: moves the boxes of piece (typically a copyOf, possibly read
		// back with fromJSON) into this graph as one more block, placed like a
		// moved block (see "Blocks"): its shallowest box in top_layer, at
		// click_x among the other blocks. piece shares its boxes with this
		// graph afterwards and must not be used again. Returns the pasted real
		// boxes.
		GraphicalHypergraph copyOf(const std::unordered_set<Node*>& group) const;
		GraphicalHypergraph duplicate() const;
		std::vector<NodePtr> paste(GraphicalHypergraph&& piece, double click_x, int top_layer);

		// ── clone ─────────────────────────────────────────────────────────────────
		//
		// Produces a fully independent deep copy of this graph, including all
		// layout data. The clone receives the same unique ID as the original so
		// that the JointGraphicalHypergraph can still recognise it.
		//
		GraphicalHypergraph clone() const;

	protected:
		// ── Unique ID ─────────────────────────────────────────────────────────────
		//
		// Assigned once at construction from a process-wide counter.
		// Preserved verbatim by clone() and fromJSON().
		//
		std::string id_;

		std::unordered_map<Node*, NodeLayout>  node_layout_;
		std::unordered_map<Hyperedge*, double> edge_layout_;
		std::unordered_map<int, double>        layer_layout_;

		LayoutSettings layout_settings_;
		// The solvers' time budget of the layout being computed (computeLayout).
		SolveBudget solve_budget_ = SolveBudget::full();

		// See setLayoutStageListener. Not copied: it belongs to whoever set it
		// on this very graph (an editor's history copies are not shown).
		struct StageListener {
			std::function<void(LayoutStage)> call;
			StageListener() = default;
			StageListener(const StageListener&) {}
			StageListener& operator=(const StageListener&) { return *this; }
		};
		StageListener stage_listener_;
		void reportStage(LayoutStage stage) const {
			if (stage_listener_.call) stage_listener_.call(stage);
		}
		BoxDefaults box_defaults_; // see getBoxDefaults
		std::shared_ptr<const BoxSizes> box_sizes_ = std::make_shared<const BoxSizes>(); // layout_settings_.box_sizes

		// Gives every box the graph's box sizes (see setLayoutSettings).
		void shareBoxSizes();

		// Gives every box the width its lines need: MIN_EVEN_PORT_SPACING * (k + 1)
		// for the k lines of its fuller side. It depends only on the lines, so a
		// file needs not say it.
		void widenBoxesForTheirLines();

		// ── mergeFrom ─────────────────────────────────────────────────────────────
		//
		// Merges the contents of another GraphicalHypergraph (passed by rvalue so
		// its internal containers can be moved rather than copied) into this graph.
		//
		// Layer merging follows the side-by-side rule:
		//   left = true  — incoming nodes and outgoing edges are prepended.
		//   left = false — incoming nodes and outgoing edges are appended.
		//
		void mergeFrom(GraphicalHypergraph&& other, bool left);

		// Same, but the incoming nodes of each layer are inserted as one block at
		// position insert_at(layer) of that layer (clamped to its size; a layer
		// this graph does not have yet is created). The incoming hyperedges are
		// appended to each layer's outgoing edges.
		void mergeFrom(GraphicalHypergraph&& other, const std::function<size_t(int layer)>& insert_at);

		// ── Stage 3: horizontal order of hyperedge bars ───────────────────────────
		//
		// Finds the vertical ordering of the given layer's hyperedge horizontal
		// bars that minimises the number of crossings: a heuristic, then the MIP
		// warm-started with it wherever the heuristic cannot prove its order
		// optimal (see horizontalOrder.cpp), within the layout's
		// hyperedge_order_seconds (one second of MIP at most).
		//
		void orderHyperedges(int layer);

		// The same for several layers at once: the MIP's blocks in one model
		// per layer or a single model for all of them, whichever
		// horizontalOrderScope() says (see HorizontalOrderBackendTestHook.h).
		// This is what computeLayout calls.
		void orderHyperedges(const std::set<int>& layers);

		// ── Stage 3.5: settle dummy chains before any port jog/conflict logic ─────
		//
		// Finds every maximal run of chain-linked dummy nodes (length 1 counts
		// a lone "isolated" dummy is handled by exactly the same machinery) and
		// moves each one, as a single rigid unit, to a settled x.
		void placeDummyChains(std::vector<port_assignment_internal::PortAssigner*>& assigners, std::vector<double>& min_spacing);

		// ── Stage 4: port assignment ───────────────────────────────────────────────
		//
		// Builds and spaces ports for every layer pair and resolves
		// vertical-segment overlaps.
		//
		void assignPorts();

		// ── Stage 4.5: recentre node boxes under their own ports ──────────────────
		//
		// After buildPorts()/solveVerticalOverlaps() have fixed every port's final
		// x-coordinate, a node's box may no longer look centred under its own
		// ports (jog-reduction and conflict-solving both nudge individual ports
		// independently of the node they sit on). This pass leaves ports exactly
		// where they are and instead moves the node's box so that its left/right
		// margin to its own leftmost/rightmost port is equal.
		//
		// A box its neighbour blocks then pushes that neighbour aside, box and
		// ports together, along with every node joined to it through aligned
		// ports (a block, across layers) and whatever those run into in turn.
		// No two ports of a layer gap swap sides or come closer than they are
		// (or than 2*MIN_VERTICAL_SEP), so crossings and alignments are kept.
		void recentreNodesUnderPorts();

		// ── Stage 4.55: put single-link chains back on one vertical line ─────────
		//
		// A real node with a single source port hanging a chain of nodes linked one
		// to one down to a leaf (or, mirrored, a real node with a single target port
		// under such a chain coming from a root) is moved, with the whole chain, to
		// one x: the middle of the anchor's other ports or, failing that, its own x.
		// Nothing moves if neither keeps every box and line separation and every
		// crossing as they are.
		void straightenSingleLinkChains();

		// ── Stage 4.6: place terminal boxes on their hyperedge ───────────────────
		//
		// A terminal box has a single port in all (a root with one line down, a
		// leaf with one line up); only those move, box and port together. Per
		// hyperedge, with the ends already lined up across set aside: as many
		// ends left above as below pair in order, and a terminal end moves under
		// (over) its partner (the leaf first when both are terminal); otherwise
		// the side with fewer ends stands centred on the other's (n - k even:
		// under its k middle ends; odd: at its k middle midpoints). Within the
		// room its neighbours leave, clear of the lines its own would run into
		// (2*MIN_VERTICAL_SEP) and of any other port across (MIN_VERTICAL_SEP).
		// An unreachable slot falls back to the reachable end across closest to
		// it; with none, the box stays. See portAssignment/postprocessing.cpp.
		void centerSingleHyperedgeTerminalNodes(std::vector<port_assignment_internal::PortAssigner*>& assigners);

		// ── Stage 4.65: keep fans mirror images ──────────────────────────────────
		//
		// A fan is a box side whose ports each lead, through a one-to-one
		// hyperedge, to a different node below (or above) it, with the box
		// standing within their span (see findFan in portAssignment/postprocessing.cpp). Its
		// lines i and k-1-i must be aligned together or not at all. Where an
		// earlier step aligned only one of them (a dummy chain or a lone root
		// or leaf lined up under its port), the other partner is moved under
		// its port too or, failing that, the aligned one is moved to the
		// mirror image of the other's position. Only a straight dummy chain
		// or a box with that single port moves, and only where it passes no
		// port and keeps every separation, so no crossing changes.
		//
		// Then every fan box with no aligned port is moved (with its ports)
		// towards the middle of its partners, so its jogs become mirror
		// images, as far as its neighbours and the nearby lines allow; a box
		// that cannot move stays as it was.
		void restoreFanSymmetry();

		// ── Stage 4.6b: keep every box's ports apart ──────────────────────────────
		//
		// The steps above move single ports, and in a crowded gap can bring two of
		// one box side together, or to the same x. Any side with two ports closer
		// than MIN_PORT_SPACING is spread out here to that spacing, each port
		// moving as little as possible (those lined up with their line's other end
		// least of all) and off the other lines' vertical segments. Every box has the width for it (widenBoxesForTheirLines).
		void keepPortsApart();

		// ── Stage 4.7: refine the greedy drawing with an integer model ────────────
		//
		// Last step of assignPorts. bk_x holds every node's x as Brandes-Köpf left
		// it, before any port step moved it. The model (portAssignmentMIP.cpp,
		// see PortAssignmentMIP.h) moves ports, boxes and rigid dummy chains to
		// remove jogs and overlaps, keeping ports even and boxes centred, close
		// to Brandes-Köpf; its drawing is kept only when it scores better than the
		// greedy one.
		void refinePortsWithMIP(const std::unordered_map<Node*, double>& bk_x);

		// ── Stage 5: edge y-coordinates ───────────────────────────────────────────
		//
		// Assigns a y coordinate to the horizontal span of each hyperedge, a
		// y coordinate to each layer, and a y coordinate to every port.
		//
		// Every node's centre lies on its layer's y. layer_gap is measured from
		// the layer's tallest node, i.e. from layer_y -/+ getLayerHeight(layer) / 2.
		//
		void assignYCoordinates();

		// ── Stage 5.1: port y-coordinates ─────────────────────────────────────────
		//
		// Given layer_layout_ and every port's x, sets each port's y to the point
		// where the vertical line through it meets its node's boundary (see Port).
		// Called at the end of assignYCoordinates, and by fromJSON, since port y
		// is fully determined by the rest of the layout and is not persisted.
		//
		void assignPortYCoordinates();

		// ── getLayerHeight ────────────────────────────────────────────────────────
		//
		// Height of the tallest node in the given layer (dummies count as 0), or
		// 0 if the layer does not exist.
		//
		double getLayerHeight(int layer) const;

		// ── choosePositionForRelocatedNode (override) ─────────────────────────────
		//
		// Overrides Hypergraph's default (always append) hook. A relocation is purely a vertical
		// translation — the node's x coordinate from its previous layout is otherwise about to
		// become meaningless once it lands in a completely different layer — so we treat that old
		// x as a hint of where it belongs horizontally among its new layer's siblings and place it
		// there instead of always at the end.
		//
		// Looks up the node's x in node_layout_ as it stood *before* this relocation (i.e. from the
		// last completed computeLayout() call). If the node has no valid x (it has never been through
		// computeLayout), its x is guessed from its neighbours (guessX); with nothing to go on either,
		// falls back to -1 (append), matching the base class.
		//
		// Position is chosen as the index of the first node already in new_layer whose recorded x is
		// strictly greater than this node's x — i.e. nodes are kept in ascending-x order, and among
		// nodes that end up with equal x, the relocated node is placed after all of them, preserving
		// their relative order and making the tie-break deterministic (insertion order) rather than
		// arbitrary.
		//
		int choosePositionForRelocatedNode(int new_layer, const NodePtr& node) const override;

		// ── horizontalPosition (override) ─────────────────────────────────────────
		//
		// The node's x from the last layout; the base class's index in its layer
		// if it has none.
		//
		double horizontalPosition(const NodePtr& node) const override;
		bool hasHorizontalPosition(const NodePtr& node) const override { return validLayout(node.get()) != nullptr; }
		void placeByPosition(int layer, const std::vector<NodePtr>& nodes, double position) override;

		// ── relocateChainInLayer ──────────────────────────────────────────────────
		//
		// relocateNodeInLayer for a node of chain (see there). Returns whether
		// crossing minimization is needed below: some boxes with children
		// changed their order.
		//
		bool relocateChainInLayer(const EquivalenceChain& chain, const NodePtr& node, double new_x);

		// ── placeUnpositionedNodes (override) ─────────────────────────────────────
		//
		// Goes through [first_layer, last_layer] top-down. Only a node just inserted into
		// its layer (unplaced_) with no valid layout (see validLayout) is moved; every
		// other node keeps its relative order, laid out or not, so that no segment the
		// edit did not touch is made to cross another one (a Type 2 conflict, which
		// Brandes-Köpf cannot take). A node that is moved:
		//   1. If an x can be guessed for it (guessX), it is inserted before the first
		//      node of the layer whose x (laid out or guessed) is greater.
		//   2. Otherwise, it goes under its leftmost parent: before the first node whose
		//      leftmost parent is further right. A root with no guess stays right after
		//      its left-hand neighbour.
		// Guesses made on a layer feed the ones below, so a chain of new dummies is
		// laid along one straight line. A real node placed inside an equivalence chain
		// goes to its nearer end (keepEquivalencesTogether).
		//
		void placeUnpositionedNodes(int first_layer, int last_layer) override;

		// ── validLayout ───────────────────────────────────────────────────────────
		//
		// The node's layout entry, or nullptr when it has none or the entry belongs
		// to a deleted node that happened to live at the same address.
		//
		const NodeLayout* validLayout(const Node* node) const;

		// ── guessX ────────────────────────────────────────────────────────────────
		//
		// An x for a node with no valid layout, from neighbours whose x is known
		// (laid out, or already in `guessed`):
		//   - A dummy: walk up through single-parent dummies with no known x until
		//     some parents have one, and likewise down through single-child dummies;
		//     interpolate linearly between both ends by layer (just one end if only
		//     one is found), i.e. where the straight line would go.
		//   - Any other node: the average x of its parents and children.
		// nullopt when no neighbour gives anything.
		//
		std::optional<double> guessX(const Node* node, const std::unordered_map<const Node*, double>& guessed) const;

		// ── Blocks: helpers (see "Blocks") ────────────────────────────────────────

		// Blocks of the current graph, ignoring some boxes. Without through_equivalences,
		// only connections join boxes: equivalent boxes may end up in different blocks.
		std::vector<Block> blocksExcluding(const std::unordered_set<Node*>& excluded,
			bool through_equivalences = true) const;
		static std::vector<std::pair<double, double>> mergeSpans(std::vector<std::pair<double, double>> spans);

		// Boxes of the block that contains box (throws if it is not in the graph).
		std::unordered_set<Node*> componentNodesOf(const Node* box) const;

		// Moves a closed group of boxes (no connection to any box outside it): its
		// shallowest box to top_layer, placed at click_x among the rest. A missing
		// click_x keeps the group's current horizontal place; a missing top_layer,
		// its layers.
		void moveGroup(const std::unordered_set<Node*>& group,
			std::optional<double> click_x, std::optional<int> top_layer);

		// Takes a group of boxes out of the graph, with every hyperedge touching
		// it, then closes up empty layers and lays the graph out again. The group
		// is closed but for equivalences: the boxes left in a chain it shared stay
		// equivalent among themselves, and go back up if the group held them down.
		void removeGroup(const std::unordered_set<Node*>& doomed);

		// Called by removeGroup right before the boxes go (they are still alive
		// and in the graph), for subclasses that keep data about boxes.
		virtual void beforeRemovingBoxes(const std::unordered_set<Node*>& /*doomed*/) {}

		// Sets every real box's layer override from the depth rule: its own
		// layer when it sits deeper than the rule would put it, -1 otherwise.
		void refreshLayerOverrides();

		// Makes sure every box has coordinates (needed to place by x).
		void ensureLayout();

	protected:
		// ── layoutProblem ─────────────────────────────────────────────────────────
		//
		// What keeps the layout from being drawn as it is, with this graph's
		// settings (nothing if it can be):
		//   - a y for every layer and registered line, an x for every box and
		//     port, all finite and within 1e9 of the origin; each box's ports
		//     exactly the lines it starts and ends;
		//   - layers going down, each at least half the tallest boxes of both
		//     plus layer_gap below the one above;
		//   - each row's boxes left to right in its order, neighbours at least
		//     their half widths plus block_sep apart (two dummies:
		//     MIN_VERTICAL_SEP);
		//   - a real box's ports within its width, MIN_PORT_SPACING or more from
		//     each other on a side; where there is room (see below), a tenth or
		//     more of their even spacing, w / (k + 1), too, and from the corners;
		//   - a dummy's ports in their row's order, block_sep or more from the box
		//     beside it and MIN_VERTICAL_SEP or more from the next dummy's;
		//   - two lines' vertical runs that cross the same heights of a layer gap,
		//     one from a box above and one to a box below, a quarter of
		//     MIN_VERTICAL_SEP (or of the ports' even spacing, if less) or more
		//     apart, where there is room at both boxes;
		//   - a straight line's bar at the bottom of the row above; any other
		//     bar layer_gap or more from both rows, and horizontal_sep or more
		//     from a bar whose span comes within MIN_VERTICAL_SEP of its own.
		// There is room at a box's side if its ports and those across the layer
		// gap within its width, MIN_VERTICAL_SEP each, take less than half of it.
		// A crowded drawing breaks both spaces and is still the app's.
		//
		// These are what assignXCoordinates, assignPorts and assignYCoordinates
		// guarantee (the distances between ports, with room to spare: a drawing
		// refused here would change every time its file is opened). fromJSON works
		// the heights out itself, and drops a layout that breaks any rule (the
		// graph is laid out again by whoever opens it). Protected for the tests.
		std::optional<std::string> layoutProblem() const;

	private:
		// ── checkWellFormed ───────────────────────────────────────────────────────
		//
		// Throws std::runtime_error, naming the first problem found, unless the
		// graph is one the editing and layout code can work on:
		//   - layers numbered 0, 1, 2, ... without gaps, none empty, every box in
		//     exactly one of them and its layer field saying which;
		//   - every connection with sources and targets, none repeated, real
		//     boxes only, going down (each source above each target);
		//     Going strictly down, they cannot form a cycle. No two boxes are
		//     connected twice, in one line or in two;
		//   - every segment one layer long, of an original connection of the
		//     graph, with only its origin's real boxes as real ends; each short
		//     connection registered in its layer, and each long one split as
		//     splitLongEdge does: one segment in every layer gap it crosses, with
		//     all its boxes of those two layers, and one dummy in every layer
		//     between; every dummy on a single connection;
		//   - equivalence chains of two or more real boxes of one layer, each in
		//     one chain, side by side (only dummies between them);
		//   - desired layers between -1 and the box's layer, font sizes 1..400.
		// Run by fromJSON, before anything uses what was read.
		void checkWellFormed() const;

		// ── removeImpliedConnections ──────────────────────────────────────────────
		//
		// Removes every connection that a longer path implies (a -> c with
		// a -> b -> c), so that the connections are those of a partial order's
		// diagram, and drops the layout if there was any. Returns whether there
		// was. The editing code never leaves one, but versions 1.0.0 and 1.0.1
		// could: refusing their files would lose the diagram for a connection
		// that says nothing new. Only for a graph checkWellFormed accepted.
		bool removeImpliedConnections();


		// ── ID generation ─────────────────────────────────────────────────────────
		//
		// Returns the next available ID string from a process-wide atomic counter.
		// Called exactly once per GraphicalHypergraph construction; clone() and
		// fromJSON() restore the existing ID directly without calling this.
		//
		static std::string generateId();
	};

} // namespace hypergraph_logic