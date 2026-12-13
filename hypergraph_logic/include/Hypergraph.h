#pragma once

#include "Node.h"
#include "Hyperedge.h"

#include <algorithm>
#include <climits>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hypergraph_logic {

	// ============================================================================
	// LayerData
	//
	// Data associated with a single layer in the hypergraph.
	// ============================================================================
	struct LayerData {
		std::vector<NodePtr> nodes;                  // Nodes in this layer (in order)
		std::vector<HyperedgePtr> outgoing_edges;    // Hyperedges from this layer to the next
	};

	// The range of layers an operation placed nodes at (new dummies, new nodes, relocated
	// nodes): crossing minimization after the operation only needs to cover [min, max], since
	// deeper rows at most lost nodes, which never adds crossings. See "Reporting convention".
	struct LayerSpan {
		int min = INT_MAX;
		int max = INT_MIN;
		void add(int layer) {
			if (layer < min) min = layer;
			if (layer > max) max = layer;
		}
		bool empty() const { return min > max; }
	};

	// ============================================================================
	// EquivalenceChain
	//
	// A set of real nodes the user marked as equivalent. They share a layer and sit next
	// to each other in it, in this order from left to right, with nothing in between but
	// dummy nodes. Each two neighbours are joined by a horizontal line.
	//
	// Every two members are equivalent, either for certain or hypothetically. Being certainly
	// equivalent is itself transitive, so the members fall into certainty groups: group gives
	// every member the number of its group, and two members are certainly equivalent exactly
	// when their numbers match. The line between two neighbours is continuous when they are,
	// dashed otherwise. The groups belong to the nodes, not to their places: reordering the
	// members may change which lines are dashed. The numbers only matter for being equal.
	// A chain always has at least two members.
	// ============================================================================
	struct EquivalenceChain {
		std::vector<NodePtr> members;
		std::unordered_map<const Node*, int> group;   // certainty group of every member
	};

	// ============================================================================
	// Hypergraph
	//
	// A directed layered hierarchical hypergraph  H = (V, E, λ).
	//
	// Layer assignment follows the depth rule:
	// layer(v) = max{ layer(p) : p is a parent of v } + 1.
	// There is no function λ explicitly stored, the fact that a node belongs
	// to a certain layer is encoded through a dictionary in this class.
	//
	// Ownership model:
	//	 - The graph owns all nodes and hyperedges. 
	// ============================================================================
	class Hypergraph {
	public:
		explicit Hypergraph(const std::string& name);

		const std::string& getName() const { return name_; }
		void setName(const std::string& name) { name_ = name; }

		// ====================================================================
		// Reporting convention used throughout this class
		// ====================================================================
		//
		// Many methods below accept one or both of:
		//
		//   LayerSpan* out_new_layers (default nullptr, protected/internal methods only):
		//     Caller starts from an empty span (or reuses a running one across several calls in
		//     the same operation). Every place that places a node via addNodeToLayer — whether a
		//     brand-new dummy or an existing node being relocated — widens it to include that
		//     layer, never shrinks it. Used internally to decide where a subsequent crossing-
		//     minimization pass should start (min) and where it can stop (max); never exposed on
		//     a public method. Numbers are the ones at insertion time: a later cleanUp() that
		//     drops an empty layer shifts the layers below it up by one.
		//
		//   std::set<int>* out_altered_layers (default nullptr, available on every public method
		//     and most protected ones):
		//     Caller passes a std::set<int>& (or nullptr). Every place that registers a hyperedge
		//     as newly present in a layer's outgoing_edges (whether brand new, or an existing edge
		//     settling into a layer it wasn't in before), or that changes an existing, surviving
		//     hyperedge's source or target set (gaining OR losing a member), inserts that layer
		//     number in — never clears, never removes. Plain removal of a whole hyperedge does not
		//     qualify on its own. This is the signal GraphicalHypergraph uses to know which layers'
		//     horizontal-ordering MIP needs recomputing after a structural change.
		//
		// ====================================================================
		// Node management
		// ====================================================================

		// ── getNodesAt ───────────────────────────────────────────────────────────────────────────────
		//
		// Returns the ordered list of nodes belonging to the given layer number.
		// If the layer does not exist, an empty vector is returned.
		//
		std::vector<NodePtr> getNodesAt(int layer) const;

		// ── getAllNodes ───────────────────────────────────────────────────────────────────────────────
		//
		// Returns all nodes currently owned by the graph, in insertion order.
		// This includes both real nodes and dummy nodes created during edge splitting.
		//
		std::vector<NodePtr> getAllNodes() const;

		// ============================================================================
		// Hyperedge management
		// ============================================================================

		// ── getAllHyperedges ──────────────────────────────────────────────────────────────────────────
		//
		// Returns every hyperedge owned by the graph: both original (non-segment)
		// edges and all segment edges that were created when splitting long edges.
		// The original edge always appears before its segments in the returned vector.
		//
		std::vector<HyperedgePtr> getAllHyperedges() const;

		// ====================================================================
		// Layer queries
		// ====================================================================

		// ── getLayerCount ────────────────────────────────────────────────────────────────────────────
		//
		// Returns the number of distinct layers currently present in the graph.
		// Empty layers (which are cleaned up automatically) are not counted.
		//
		int getLayerCount() const;

		// ── getLayers ────────────────────────────────────────────────────────────────────────────────
		//
		// Returns a const reference to the internal layer map, keyed by layer number.
		// Each entry holds the ordered list of nodes and outgoing hyperedges for that layer.
		// The map is ordered by layer number, so iteration proceeds from shallowest to deepest.
		//
		const std::map<int, LayerData>& getLayers() const;

		// ── getLayerData ─────────────────────────────────────────────────────────────────────────────
		//
		// Returns a const reference to the LayerData for a specific layer number.
		// If the requested layer does not exist, a reference to a static empty LayerData is returned.
		//
		const LayerData& getLayerData(int layer) const;

		// ====================================================================
		// Connection addition management
		// ====================================================================

		// ── createNode (with parent) ──────────────────────────────────────────────────────────────────
		//
		// Creates a new real node with the given attributes and inserts it into the graph at `layer`:
		//   - layer == -1: every existing layer number is incremented by 1 (as relocateNodeToLayer
		//     does) and the node is placed in the new layer 0. The former roots keep their place at
		//     layer 1 through a desired layer. Requires no parent.
		//   - layer is deeper than every existing layer: the node opens a new deepest layer
		//     (deepest + 1, so no gap is ever left, whatever value was passed). An empty graph gets
		//     layer 0.
		//   - layer is an existing layer: the node is inserted there.
		// Anything other than the depth-rule layer (0 without a parent, parent->layer + 1 with one) is
		// recorded as the node's desired layer. Throws std::logic_error if a parent is provided and
		// layer is not deeper than it, and std::invalid_argument if layer < -1.
		//
		// If a parent is provided, a hyperedge from parent to the new node is created automatically
		// (long, with dummy nodes, if layer is deeper than parent->layer + 1).
		// layer_position controls where within the target layer the node is inserted;
		// out-of-bounds values cause the node to be appended at the end of the layer.
		//
		// When layer_position is -1 (i.e. no specific position is requested), crossing
		// minimization is applied to find the least disruptive position for the new node
		// within its layer (globally from the parent's layer, 3 rounds, if the new hyperedge
		// is long), regardless of whether it has a parent or not.
		//
		NodePtr createNode(const NodeAttributes& attributes, int layer, int layer_position, const NodePtr& parent, std::set<int>* out_altered_layers = nullptr);

		// ── createParent  ────────────────────────────────────────────────────────────────────────
		//
		// Creates a new real node with the given attributes and inserts it as a parent of the specified
		// child node. If child is currently at layer 0 it must relocate (the new parent needs
		// layer 0 for itself); otherwise the new parent is placed directly one layer above the
		// child, carrying an explicit desired_layer override if that's deeper than its own natural
		// depth rule of 0 (i.e. whenever child->getLayer() > 1).
		//
		NodePtr createParent(const NodeAttributes& attributes, const NodePtr& child, std::set<int>* out_altered_layers = nullptr);

		// ── createNodeInEdge ────────────────────────────────────────────────────────────────────────
		//
		// Creates a new real node and inserts it as an intermediate node on an existing hyperedge.
		// The original edge is effectively split into two: one from the edge's sources to the new node,
		// and one from the new node to the edge's original targets, which are pushed one layer deeper.
		// This is the main mechanism for adding structure to an existing connection.
		//
		// After the structural changes are applied, a global sifting pass is run starting from the
		// shallowest layer affected by the insertion (i.e. the minimum layer among the sources + 1).
		// The number of sifting rounds is intentionally kept low (3) to minimise disruption to the
		// existing layout while still placing the new node and any new dummy nodes reasonably well.
		//
		NodePtr createNodeInEdge(const NodeAttributes& attributes, const HyperedgePtr& edge, std::set<int>* out_altered_layers = nullptr);

		// ── createNodeNextTo ─────────────────────────────────────────────────────────────────────────
		//
		// Creates a new, unconnected real node and inserts it into the same layer as node, immediately
		// to its left or right without creating any hyperedge.
		//
		NodePtr createNodeNextTo(const NodeAttributes& attributes, const NodePtr& node, bool left);

		// ── createSource ─────────────────────────────────────────────────────────────────────────────
		//
		// Creates a new real node and registers it as an additional source of an existing hyperedge.
		// The new node is placed at the deepest layer that still respects the depth rule for every
		// target of edge (one layer above the shallowest target), rather than always at layer 0.
		// Because every one of edge's existing targets already has at least one parent (edge itself
		// is guaranteed non-empty on both sides through the public API), this placement is always
		// >= 0 and never forces any target to relocate. Throws std::logic_error if edge has no
		// sources or no targets, which should be unreachable through the public API.
		//
		// Crossing minimization is applied after the structural changes:
		//   - If the edge was re-split, minimizeCrossingsForNodes is called for the new source and
		//     all new dummy nodes created by the split, over the range [0, deepest dummy layer].
		//   - If the edge remained short, minimizeCrossingsForNodes is called for the new source
		//     alone, restricted to layer 0.
		//
		NodePtr createSource(const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge, std::set<int>* out_altered_layers = nullptr);

		// ── createTarget ─────────────────────────────────────────────────────────────────────────────
		//
		// Creates a new real node and registers it as an additional target of an existing hyperedge.
		// The new node is placed at layer max(source layers) + 1, guaranteeing the layering invariant.
		// Parent-child relationships are wired from all existing sources to the new node.
		// If the edge was previously short and the new target placement makes it long, it is re-split.
		//
		// Crossing minimization is applied after the structural changes:
		//   - If the edge was re-split, minimizeCrossingsForNodes is called for the new target and
		//     all new dummy nodes created by the split, over the range
		//     [shallowest dummy layer, target layer].
		//   - If the edge remained short, minimizeCrossingsForNodes is called for the new target
		//     alone, restricted to its layer.
		//
		NodePtr createTarget(const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge, std::set<int>* out_altered_layers = nullptr);

		// ── addConnection ────────────────────────────────────────────────────────────────────────────
		//
		// Adds a new directed connection (hyperedge) from parent to child, enforcing several invariants:
		//   1. Self-loops are rejected.
		//   2. Redundant connections (where parent is already an ancestor of child) are rejected.
		//   3. Cycle-forming connections are detected and rejected via DFS before any permanent change.
		//   4. Any pre-existing connections that become transitively redundant due to the new edge are
		//      removed, preserving the Hasse-diagram property of the partial order.
		//
		// Depending on the relative layers of parent and child, three cases are handled:
		//   - parent_layer == child_layer - 1: the new edge is already short, inserted directly.
		//   - parent_layer < child_layer:      the child stays where it is, but the edge is long and
		//                                      must be split with dummy nodes through intermediate layers.
		//   - parent_layer >= child_layer:     the child must be pushed to parent_layer + 1, triggering
		//                                      relocateNodes for it and all its descendants.
		//
		// Crossing minimization strategy after the structural changes:
		//   - Short edge: no minimization needed, the new edge fits without creating new nodes.
		//   - Long edge, no transitive removals: minimizeCrossingsForNodes is called for the new dummy
		//     nodes only, over the intermediate layer range [parent_layer + 1, child_layer - 1].
		//   - Long edge, with transitive removals: global sifting (3 rounds) is run from the shallowest
		//     layer affected by any new dummy created during the transitive removal splits.
		//   - Relocation case: global sifting (10 rounds) is run from the shallowest layer among all
		//     of the child's parents, to account for the wider disruption caused by the propagation.
		//
		// Returns the newly created hyperedge (before any splitting).
		//
		HyperedgePtr addConnection(const NodePtr& parent, const NodePtr& child, std::set<int>* out_altered_layers = nullptr);

		// ── addSourceToEdge ───────────────────────────────────────────────────────────────────────────
		//
		// Adds an existing real node as an additional source to an existing hyperedge.
		// The function enforces that no self-connections are created (source == target) and that
		// no cycles would result from the change.
		//
		// A special grouping policy handles the case where the new source already has a connection
		// to some of the edge's targets through a different single-source hyperedge: in that case,
		// those targets are migrated into the current edge (the old edge is cleaned up). If the
		// pre-existing edge has multiple sources, the operation is rejected as ambiguous.
		//
		// After the source is added, targets may need to be relocated downward (since the new source
		// might be in a deeper layer than the existing ones), and the edge may need to be re-split.
		//
		// Crossing minimization strategy after the structural changes:
		//   - No relocation needed, edge stayed short: no minimization.
		//   - No relocation needed, edge is long, no transitive removals: minimizeCrossingsForNodes
		//     for the new dummy nodes over their layer range.
		//   - No relocation needed, edge is long, with transitive removals: the start_layer is updated
		//     to the shallowest layer affected, then global sifting (3 rounds) is run from start_layer.
		//   - Relocation needed: global sifting (10 rounds) from the shallowest source layer + 1,
		//     to account for the wider disruption caused by the propagation.
		//
		void addSourceToEdge(const HyperedgePtr& edge, const NodePtr& source, std::set<int>* out_altered_layers = nullptr);

		// ── addTargetToEdge ───────────────────────────────────────────────────────────────────────────
		//
		// Adds an existing real node as an additional target to an existing hyperedge.
		// Rejects self-connections and cycles, and checks for redundancy similarly to addSourceToEdge.
		//
		// After adding the target, if its current layer is shallower than max(source layers) + 1,
		// it must be relocated downward via relocateNodes; otherwise the edge is
		// re-evaluated for shortness and split if necessary.
		//
		// Crossing minimization strategy mirrors addSourceToEdge exactly:
		//   - No relocation needed, edge stayed short: no minimization.
		//   - No relocation needed, edge is long, no transitive removals: minimizeCrossingsForNodes
		//     for the new dummy nodes over their layer range.
		//   - No relocation needed, edge is long, with transitive removals: global sifting (3 rounds)
		//     from the shallowest layer affected by any split during transitive removal.
		//   - Relocation needed: global sifting (10 rounds) from the shallowest source layer + 1.
		//
		void addTargetToEdge(const HyperedgePtr& edge, const NodePtr& target, std::set<int>* out_altered_layers = nullptr);

		// ====================================================================
		// Removal management
		// ====================================================================

		// ── removeNode ───────────────────────────────────────────────────────────────────────────────
		//
		// Removes a node from the graph entirely, handling three structural cases:
		//   - Leaf node (no children): simply removed from all hyperedges where it appears as a target.
		//   - Root node (no parents): removed from all source positions; its former targets are
		//     relocated upward since they may no longer need to be as deep.
		//   - Internal node (has both parents and children): parents inherit the node's children by
		//     creating a new hyperedge from parents to children, so no structural information is lost.
		//     The new edge is split or relocated as needed.
		//
		// In all cases the node is erased from all_nodes_ and from its layer, and a cleanUp is
		// performed to remove any layers that become empty as a result.
		//
		// A node in an equivalence chain leaves it first (see leaveEquivalence): its equivalents
		// stay equivalent among themselves, and go back up if it was what held them down.
		//
		void removeNode(const NodePtr& node, std::set<int>* out_altered_layers = nullptr);

		// ── removeConnection ─────────────────────────────────────────────────────────────────────────
		//
		// Removes the directed connection between parent and child by finding the hyperedge
		// that contains parent as a source and child as a target, and extracting child from it.
		// If parent was the only source on that edge, the edge is deleted; otherwise, the remaining
		// sources are preserved in a new edge that is re-split or re-layered as needed.
		//
		// If the child relocates upward as a result (it no longer needs to be as deep), crossing
		// minimization is applied:
		//   - If the child has no children of its own: minimizeCrossingsForNodes for any new dummy
		//     nodes created by re-splitting the new edge after relocation.
		//   - If the child has children: global sifting (10 rounds) from the shallowest parent
		//     layer + 1, since the relocation propagates through the child's descendants.
		// If the child does not relocate and the new edge is long: minimizeCrossingsForNodes for
		// the new dummy nodes over their layer range.
		//
		void removeConnection(const NodePtr& parent, const NodePtr& child, std::set<int>* out_altered_layers = nullptr);

		// ── removeSourcesFromHyperedge ────────────────────────────────────────────────────────────────
		//
		// Removes a set of source nodes from an existing original (non-segment) hyperedge and
		// propagates the structural consequences through the segment decomposition of that edge.
		//
		// The propagation works top-down: a segment becomes "dead" when all of its sources have
		// been removed or are themselves dead dummy nodes. Dead segments and their dummy nodes are
		// collected and erased from LayerData and all_nodes_ in a single pass.
		//
		// If no sources remain at all, the entire edge (including all segments) is dissolved.
		// If the remaining sources all live in the layer immediately above the targets, the edge
		// is now short and the segments can be dissolved without dummy nodes.
		//
		// The relocation flag controls whether the targets of the edge are subsequently relocated
		// upward (some of them may now be deeper than necessary if their deepest parent was removed).
		// When relocation is true and at least one node actually moves, global sifting (10 rounds)
		// is run from the shallowest new parent layer + 1 among all relocated targets.
		//
		// clean_up controls whether the layers left empty are closed up at the end (cleanUp). A
		// caller that takes an edge apart to build others in its place (createNodeInEdge, a source
		// or target joining an edge, removing a box or a connection, trimming implied connections)
		// passes false and calls cleanUp itself once they are placed: they may cross those layers
		// again, and closing them in between would move every box below up for nothing, the
		// layer it was placed on (desired layer) with it.
		//
		void removeSourcesFromHyperedge(const HyperedgePtr& edge, const std::unordered_set<Node*>& sources_to_remove, bool relocation, std::set<int>* out_altered_layers = nullptr, bool clean_up = true);

		// ── removeTargetsFromHyperedge ────────────────────────────────────────────────────────────────
		//
		// Symmetric counterpart to removeSourcesFromHyperedge, but propagation goes bottom-up:
		// a segment becomes "dead" when all of its targets have been removed or are dead dummies.
		// Dead dummy sources that only existed to feed those targets are collected and erased.
		//
		// If no targets remain, the entire edge is dissolved. If the edge becomes short after the
		// removal, segments are dissolved and the edge is registered at the correct layer.
		//
		// The relocation flag controls whether the remaining targets are subsequently relocated upward,
		// since some of them may have fewer parents and could legally sit in a shallower layer.
		// When relocation is true and at least one node actually moves, global sifting (10 rounds)
		// is run from the shallowest new parent layer + 1 among all relocated targets.
		//
		// clean_up: as in removeSourcesFromHyperedge.
		//
		void removeTargetsFromHyperedge(const HyperedgePtr& original_edge, const std::unordered_set<Node*>& targets_to_remove, bool relocation, std::set<int>* out_altered_layers = nullptr, bool clean_up = true);

		// ============================================================================
		// Node fusion management
		// ============================================================================

		// ── fuseNodes ────────────────────────────────────────────────────────────────────────────────
		//
		// Merges node2 into node1, transferring all of node2's parent and child relationships to node1
		// and then deleting node2. The merged node takes the given attributes (name, shape, colours,
		// font and fire state) in full; passing just a name gives it default attributes.
		//
		// The fusion is first attempted tentatively: if unifying the neighbourhoods of the two nodes
		// would introduce a cycle, the operation is rolled back and an exception is thrown.
		//
		// After the structural merge, all hyperedges that referenced node2 (as source or target,
		// in originals or segments) are updated to reference node1 instead. If this produces
		// duplicate hyperedges (same source set and target set), the duplicates are dissolved.
		//
		// Next, node1 is relocated if its optimal layer changed as a result of inheriting
		// node2's parents; all its descendants are propagated accordingly.
		//
		// Finally, the Hasse-diagram invariant is restored: joining both neighbourhoods can make
		// existing connections implied by a longer path through the fused node, and every such
		// connection is removed (see removeConnectionsMadeRedundantThrough). Then every connection
		// the fused node ended up holding twice (through a hyperedge inherited from each node) is
		// kept in just one of them (see removeDuplicateConnections).
		//
		// Crossing minimization: if relocation occurred, global sifting (10 rounds) is run from the
		// shallowest affected layer; otherwise, if removing implied connections created new dummy
		// nodes, global sifting (3 rounds) is run from the shallowest of them; otherwise only the
		// fused node is re-placed within its layer.
		//
		// The fused node belongs to the equivalence chains of both nodes, which become one (see
		// fuseEquivalences); a fusion that would close a cycle through a chain is refused too.
		//
		void fuseNodes(const NodePtr& node1, const NodePtr& node2, const NodeAttributes& new_attributes, std::set<int>* out_altered_layers = nullptr);

		// ============================================================================
		// Node layer management
		// ============================================================================
		// 
		// ── relocateNodeToLayer ───────────────────────────────────────────────────────────────────────
		//
		// Lets the caller override the default depth rule for a single node, placing it at
		// `desired_layer` instead of the layer the rule would normally assign. This relaxes the
		// depth rule from an equality to the inequality
		//
		//     layer(v) >= max{ layer(p) : p is a parent of v } + 1        (1)
		//
		// (0 if v has no parents), i.e. the node may be pushed to any layer at or below (deeper than)
		// the one the rule would normally give it, but never above it.
		//
		// If desired_layer equals the depth-rule layer exactly, this is equivalent to clearing any
		// existing override. Otherwise the override is recorded (getDesiredLayer() == desired_layer) 
		// and will stick until a later structural change either makes the depth rule catch up with it,
		// or pushes the depth rule past it.
		//
		// Two special values of desired_layer request a brand-new shallowest or deepest layer rather
		// than a specific number:
		//   - desired_layer == -1: creates a new layer above everything else (every existing layer
		//     number is incremented by 1) and places node there. node must have no parents. Throws
		//     if node is currently the sole occupant of layer 0 (the move would be a meaningless
		//     no-op that only relabels the rest of the graph).
		//   - desired_layer > the current deepest layer: places node at exactly (deepest layer + 1),
		//     normalizing whatever literal value was passed to that number instead. node must have
		//     no children. Throws if node is currently the sole occupant of the deepest layer and has
		//     no parents (the move would strand that layer empty with nothing to backfill it).
		// Both special cases are gap-safe: any layer a node vacates that would otherwise be left
		// empty is closed up by the automatic compaction in cleanUp(), which every relocation path
		// ultimately funnels through.
		//
		// A node in an equivalence chain takes the whole chain along: the rule (1) then applies to
		// every member, the "no parents", "no children" and "sole occupant" conditions to the
		// chain as a whole, and the override is recorded on node alone (its equivalents' are
		// cleared).
		//
		void relocateNodeToLayer(const NodePtr& node, int desired_layer, std::set<int>* out_altered_layers = nullptr);

		// ============================================================================
		// Equivalence management
		// ============================================================================
		//
		// Equivalent nodes form a chain (see EquivalenceChain) that behaves, for the layering,
		// as a single node:
		//   - Its layer is the deepest of the layers its members would have on their own (the
		//     depth rule, or a valid desired layer): see resolveTargetLayer. Nothing about the
		//     equivalence is stored in the nodes, so splitting a chain lets every part go back
		//     to the layer its own members ask for.
		//   - No directed path may join two members, nor run from one chain to another and
		//     back: the graph with every chain contracted into one node stays acyclic. Every
		//     operation that adds connections (or fuses nodes) refuses to break this.
		//   - Relocating a member to another layer takes the whole chain along, and so does
		//     every relocation the depth rule makes.
		// A node has at most one equivalent on each side: only chain ends can be linked.

		// The chains, in no particular order.
		const std::vector<EquivalenceChain>& getEquivalences() const { return equivalences_; }

		// The chain node belongs to, or nullptr.
		const EquivalenceChain* getEquivalenceChain(const Node* node) const;

		// ── addEquivalence ───────────────────────────────────────────────────────────────────────
		//
		// Marks a and b as equivalent, joining their chains into one. The one further left (see
		// horizontalPosition; a on a tie) must have no equivalent to its right, and the other none
		// to its left. Throws std::invalid_argument for null, equal or dummy nodes, and
		// std::logic_error if they already are equivalent, a side is taken or a cycle would close.
		//
		// The chain that moves is the shallower one, which comes down to the other's layer
		// (pushing its descendants down as any relocation does); with both on the same layer, the
		// shorter one (the right one on a tie). It moves towards the other chain's end only as far
		// as the rule needs: past the real nodes between them, which keep their order and take
		// the place it left, but not past the dummies next to that end, which stay in the gap
		// (with only dummies between the chains, nothing moves sideways). A chain that came
		// down first takes the place its horizontalPosition gives it in the new layer, as if
		// moved straight down, and then follows the same rule. The layers above and
		// below are then sifted around it (its subgraph following it), with the merged chain's
		// layer left as placed.
		//
		// Both chains keep their certainty groups. A continuous line (continuous) makes a and b
		// certainly equivalent, which joins their two groups into one; a dashed one keeps every
		// member of one chain uncertain with every member of the other.
		//
		void addEquivalence(const NodePtr& a, const NodePtr& b, bool continuous = true, std::set<int>* out_altered_layers = nullptr);

		// ── removeEquivalence ────────────────────────────────────────────────────────────────────
		//
		// Removes the line between a and b, which must be neighbours in a chain, splitting it in
		// two (a part with a single node is no chain any more), each keeping its members'
		// certainty groups. Every part then takes the layer its own members ask for. Throws
		// std::logic_error if they are not neighbours.
		//
		void removeEquivalence(const NodePtr& a, const NodePtr& b, std::set<int>* out_altered_layers = nullptr);

		// ── isEquivalenceContinuous / setEquivalenceContinuous ───────────────────────────────────
		//
		// The style of the line between neighbours a and b (throw std::logic_error otherwise):
		// continuous when they are certainly equivalent (see EquivalenceChain).
		//
		// Making it continuous joins a's certainty group and b's into one, which may turn other
		// lines continuous too (with A and C certain, and B uncertain with both, in A B C, a
		// continuous B-C makes A-B continuous as well). Making it dashed splits their group at
		// the line: its members on a's side of it stay with a, those on b's side go with b.
		// Only this line changes then. Nothing happens if the line already has that style.
		//
		bool isEquivalenceContinuous(const NodePtr& a, const NodePtr& b) const;
		void setEquivalenceContinuous(const NodePtr& a, const NodePtr& b, bool continuous);

		// Whether a and b, members of the same chain (throw std::logic_error otherwise), are
		// certainly equivalent: in the same certainty group. A node is with itself.
		bool isEquivalenceCertain(const NodePtr& a, const NodePtr& b) const;

		// ── getCertaintyGroups / setCertaintyGroups ──────────────────────────────────────────────
		//
		// The certainty groups of member's chain as one number per member, left to right: the
		// first member's group is 0, and every group met for the first time takes the next one.
		// setCertaintyGroups puts groups back in that form (to undo a change of style, or read
		// them from a file); any numbers do, only which ones are equal matters. Both throw
		// std::logic_error if member is in no chain; set throws std::invalid_argument if there
		// is not one number per member.
		std::vector<int> getCertaintyGroups(const NodePtr& member) const;
		void setCertaintyGroups(const NodePtr& member, const std::vector<int>& groups);

		// ============================================================================
		// Operation feasibility queries
		// ============================================================================
		//
		// Each query answers, without modifying anything, whether the operation of the same name
		// would succeed on the graph as it is: it returns false exactly when that operation would
		// throw (self-connections, connections that already exist or are already implied, cycles).
		// The editor UI uses them to offer only the nodes an operation can actually take.
		// Null arguments, and segments where an original hyperedge is expected, give false.

		// addConnection(parent, child).
		bool canAddConnection(const NodePtr& parent, const NodePtr& child) const;

		// addSourceToEdge(edge, source).
		bool canAddSourceToEdge(const HyperedgePtr& edge, const NodePtr& source) const;

		// addTargetToEdge(edge, target).
		bool canAddTargetToEdge(const HyperedgePtr& edge, const NodePtr& target) const;

		// removeConnection(parent, child): parent must be a direct parent of child.
		bool canRemoveConnection(const NodePtr& parent, const NodePtr& child) const;

		// fuseNodes(node1, node2, ...): neither node may reach the other (fusing them would
		// otherwise close a cycle, a direct connection included), counting each chain as one
		// node unless both are in the same one.
		bool canFuseNodes(const NodePtr& node1, const NodePtr& node2) const;

		// addEquivalence(a, b).
		bool canAddEquivalence(const NodePtr& a, const NodePtr& b) const;

		// removeEquivalence(a, b), and the style of the line: a and b are neighbours in a chain.
		bool canRemoveEquivalence(const NodePtr& a, const NodePtr& b) const;

	protected:
		std::string name_;

		// Layer assignment: layer number -> LayerData (nodes + edges)
		std::map<int, LayerData> layers_;

		// All nodes owned by this graph
		std::vector<NodePtr> all_nodes_;

		struct HyperedgePtrHash {
			size_t operator()(const HyperedgePtr& e) const {
				return std::hash<Hyperedge*>()(e.get());
			}
		};

		// Orders nodes and hyperedges by creation (see Node::creationOrder), never by
		// address: for every ordered container keyed by them.
		struct ByCreation {
			bool operator()(const Node* a, const Node* b) const { return a->creationOrder() < b->creationOrder(); }
			bool operator()(const NodePtr& a, const NodePtr& b) const { return a->creationOrder() < b->creationOrder(); }
			bool operator()(const Hyperedge* a, const Hyperedge* b) const { return a->creationOrder() < b->creationOrder(); }
			bool operator()(const HyperedgePtr& a, const HyperedgePtr& b) const { return a->creationOrder() < b->creationOrder(); }
		};
		using HyperedgeMap = std::map<HyperedgePtr, std::vector<HyperedgePtr>, ByCreation>;

		// The elements of an unordered set of nodes or hyperedges, or the keys of an
		// unordered map keyed by them, in creation order: how such a container is walked
		// wherever the order of the walk can change the result. (Lookups need no order.)
		template <class Set>
		static std::vector<typename Set::value_type> inCreationOrder(const Set& set) {
			std::vector<typename Set::value_type> out(set.begin(), set.end());
			std::sort(out.begin(), out.end(), ByCreation{});
			return out;
		}
		template <class Map>
		static std::vector<typename Map::key_type> keysInCreationOrder(const Map& map) {
			std::vector<typename Map::key_type> out;
			out.reserve(map.size());
			for (const auto& entry : map) out.push_back(entry.first);
			std::sort(out.begin(), out.end(), ByCreation{});
			return out;
		}

		// All hyperedges owned by this graph, in creation order.
		// The key is the original (non-segment) hyperedge; the value is the list of segment
		// hyperedges created when the original edge spans more than one layer.
		// A short edge has an empty segment list.
		HyperedgeMap all_hyperedges_;

		// ── Creation order ────────────────────────────────────────────────────────
		//
		// Every node and hyperedge gets the next number when it is registered (stamp:
		// put in all_nodes_ or all_hyperedges_), before it goes into any container
		// ordered by it. Copies keep the numbers and the counter; a graph loaded from a
		// file numbers its objects in file order. Only the relative order matters, so
		// when the counter gets past kCompactCreationAt, stamp first renumbers the
		// registered objects 0, 1, 2... in the same order (compactCreationOrder): the
		// counter can never run out.
		std::uint64_t next_creation_ = 0;
		static constexpr std::uint64_t kCompactCreationAt = std::uint64_t{ 1 } << 62;
		void stamp(Node& node) {
			if (next_creation_ >= kCompactCreationAt) compactCreationOrder();
			node.creation_order_ = next_creation_++;
		}
		void stamp(Hyperedge& edge) {
			if (next_creation_ >= kCompactCreationAt) compactCreationOrder();
			edge.creation_order_ = next_creation_++;
		}
		void compactCreationOrder();
		// Renumbers every node and hyperedge of 'other' with this graph's counter, in
		// their own creation order, before they are taken into this graph (mergeFrom).
		void adoptCreationOrderOf(Hypergraph& other);

		// Every equivalence chain (see EquivalenceChain).
		std::vector<EquivalenceChain> equivalences_;

		// Off while an operation places a chain's members by hand (keepEquivalencesTogether
		// does nothing meanwhile).
		bool keep_equivalences_together_ = true;

		// Nodes inserted into a layer (addNodeToLayer: new nodes, new dummies, relocated
		// nodes) that no placement pass has covered yet. placeUnpositionedNodes only moves
		// these: any other node keeps its place in the order, even without a layout, so
		// that the order the sifter last left stays as it was. Kept with a weak pointer,
		// so an entry for a deleted node never applies to a new one at the same address.
		std::unordered_map<const Node*, std::weak_ptr<Node>> unplaced_;
		bool isUnplaced(const Node* node) const {
			auto it = unplaced_.find(node);
			return it != unplaced_.end() && it->second.lock().get() == node;
		}

		// ============================================================================
		// Equivalence helpers
		// ============================================================================

		// Index in equivalences_ of the chain node belongs to, or -1.
		int chainIndexOf(const Node* node) const;

		// node's chain members from left to right, or just node when it has no chain.
		std::vector<NodePtr> equivalentNodes(const NodePtr& node) const;

		// The same for several nodes: every member of their chains, each once.
		std::vector<NodePtr> withEquivalents(const std::vector<NodePtr>& nodes) const;

		// ── classReaches ─────────────────────────────────────────────────────────────────────────
		//
		// Whether a directed path leads from from's chain (or from itself) to to's, where a path
		// may go on from any member of a chain it enters: what would close a cycle if a
		// connection, equivalence or fusion joined the two ends. True if both are in the same
		// chain (or are the same node).
		//
		bool classReaches(const Node* from, const Node* to) const;

		// ── leaveEquivalence ─────────────────────────────────────────────────────────────────────
		//
		// Takes node out of its chain, closing the gap it leaves; the others keep their certainty
		// groups, which give the new line its style. A chain left with a single node is dropped. Returns
		// the other members (empty if node had no chain).
		//
		std::vector<NodePtr> leaveEquivalence(const NodePtr& node);

		// ── fuseEquivalences ─────────────────────────────────────────────────────────────────────
		//
		// Used by fuseNodes, before absorbed leaves the graph: the fused node (survivor) belongs to
		// both nodes' chains. Within a single chain, absorbed just leaves it (leaveEquivalence).
		// Otherwise the members of both chains form one, ordered by horizontalPosition (the fused
		// node at survivor's), and keep their certainty groups. The fused node is both nodes at
		// once, so it joins their two groups into one (in a single chain too).
		//
		void fuseEquivalences(const NodePtr& survivor, const NodePtr& absorbed);

		// ── horizontalPosition ───────────────────────────────────────────────────────────────────
		//
		// Where node stands horizontally, to compare nodes, even in different layers: which one
		// of two nodes is to the left of the other. The base class has nothing better than the
		// node's index in its layer; GraphicalHypergraph uses its x coordinate.
		//
		virtual double horizontalPosition(const NodePtr& node) const;

		// Whether node's horizontalPosition is one of its own: a GraphicalHypergraph's node
		// that has no layout yet (one just made, a new dummy) has none. Always true here.
		virtual bool hasHorizontalPosition(const NodePtr& /*node*/) const { return true; }

		// ── placeByPosition ──────────────────────────────────────────────────────────────────────
		//
		// Moves nodes, all in layer, together (in their order) to the place position gives them
		// there, as if moved straight into it: right after every other node of the layer standing
		// left of it (see horizontalPosition). Here, nodes with no position of their own do not
		// count; GraphicalHypergraph first places them where their guessed x puts them
		// (placeUnpositionedNodes), and then counts them at that x.
		//
		virtual void placeByPosition(int layer, const std::vector<NodePtr>& nodes, double position);

		// ── keepEquivalencesTogether ─────────────────────────────────────────────────────────────
		//
		// Restores, in every layer, the chains' rule: members next to each other in chain order,
		// with nothing in between but dummy nodes. A layer that already follows it is left exactly
		// as it is. Otherwise each chain is gathered as one unit at the middle of the positions its
		// members span, and every other real node there goes to the end nearer to it (the left one
		// on a tie), keeping its order with the rest; dummies within the span stay in the gap they
		// were in. Called after every operation that may have placed nodes freely: insertions at a
		// given position, relocations, and placing the nodes that had no position yet. The crossing
		// minimizations keep the rule themselves (see GlobalSifter).
		//
		void keepEquivalencesTogether();
		void keepEquivalencesTogether(int layer);

		// The chains the crossing minimizations keep together: all of them, but only those that
		// already are while an operation places a chain's members by hand.
		std::vector<EquivalenceChain> equivalencesToSift() const;

		// After a minimization that may reorder a chain's members: every chain's members in
		// their layer's order again (the certainty groups go with the nodes).
		void syncEquivalenceOrder();

		// ============================================================================
		// Node management
		// ============================================================================

		// ── addNodeToLayer ───────────────────────────────────────────────────────────────────────────
		//
		// Inserts a node into the specified layer at the given position, creating the layer entry
		// if it does not yet exist. If position is out of bounds, the node is appended at the end.
		// The node's internal layer field is updated to match. No-ops if the node is already present
		// in that layer.
		//
		void addNodeToLayer(int layer, int position, const NodePtr& node, LayerSpan* out_new_layers = nullptr);

		// ── removeNodeFromLayer (single) ──────────────────────────────────────────────────────────────
		//
		// Removes a single node from the LayerData of the given layer. Does not update any
		// parent/child relationships or hyperedge membership — it is a pure bookkeeping operation
		// intended to be called after the structural changes have already been applied.
		//
		void removeNodeFromLayer(int layer, const NodePtr& node);

		// ── removeNodeFromLayer (batch) ───────────────────────────────────────────────────────────────
		//
		// Batch variant of removeNodeFromLayer that removes all nodes in the given set from the
		// specified layer in a single pass. More efficient than calling the single-node overload
		// repeatedly when many nodes must be removed at once (e.g. dead dummies after edge dissolution).
		//
		void removeNodeFromLayer(int layer, const std::unordered_set<Node*>& nodes);

		// ============================================================================
		// Hyperedge management
		// ============================================================================

		// ── createHyperedge (no origin) ───────────────────────────────────────────────────────────────
		//
		// Creates a new original (non-segment) hyperedge with the given sources and targets,
		// registers it in all_hyperedges_ with an empty segment list, and adds it to the specified
		// layer's outgoing_edges (if layer >= 0).
		//
		// Parent/child relationships are wired between every (source, target) pair, but only for
		// real (non-dummy) nodes, since dummy nodes are internal routing artefacts that real nodes
		// should have no knowledge of.
		//
		HyperedgePtr createHyperedge(const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets, int layer, std::set<int>* out_altered_layers = nullptr);

		// ── createHyperedge (with origin) ────────────────────────────────────────────────────────────
		//
		// Creates a segment hyperedge that belongs to an existing original edge (its origin).
		// The new segment is appended to the origin's segment list in all_hyperedges_ and added
		// to the specified layer's outgoing_edges.
		//
		// Parent/child wiring follows more nuanced rules to keep real nodes unaware of the dummy
		// routing infrastructure:
		//   - dummy → dummy: both parent and child links are established.
		//   - dummy → real:  only the dummy's child link is set (the real node already knows its parents).
		//   - real  → dummy: only the dummy's parent link is set (the real node already knows its children).
		//   - real  → real:  no links are added here; they were already established on the original edge.
		//
		HyperedgePtr createHyperedge(const WeakHyperedgePtr& origin, const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets, int layer, std::set<int>* out_altered_layers = nullptr);

		// ── addHyperedgeToLayer ───────────────────────────────────────────────────────────────────────
		//
		// Registers an existing hyperedge in the outgoing_edges list of the specified layer,
		// creating the layer entry if necessary. Updates the edge's internal layer field.
		// No-ops if the edge is already registered in that layer.
		//
		void addHyperedgeToLayer(int layer, const HyperedgePtr& edge, std::set<int>* out_altered_layers = nullptr);

		// ── removeHyperedgeFromLayer (single) ────────────────────────────────────────────────────────
		//
		// Removes a single hyperedge from the outgoing_edges list of the specified layer and
		// resets the edge's internal layer field to -1. Pure bookkeeping: structural changes
		// must be handled separately by the caller.
		//
		void removeHyperedgeFromLayer(int layer, const HyperedgePtr& edge);

		// ── removeHyperedgeFromLayer (batch) ─────────────────────────────────────────────────────────
		//
		// Batch variant that removes all hyperedges in the given set from the specified layer in
		// a single pass. All removed edges have their internal layer field reset to -1.
		// More efficient than repeated single-edge removal when cleaning up after edge dissolution.
		//
		void removeHyperedgeFromLayer(int layer, const std::unordered_set<Hyperedge*>& edges);

		// ── edgeIsShort ───────────────────────────────────────────────────────────────────────────────
		//
		// Checks whether a hyperedge is "short", meaning every (source, target) pair spans
		// exactly one layer (i.e. target_layer == source_layer + 1 for all pairs).
		//
		// Returns the source layer k if the edge is short, or -1 if the edge is long, empty, or null.
		// This is the key predicate used throughout the graph to decide whether an edge needs to
		// be split into segments with dummy nodes or can be stored directly.
		//
		int edgeIsShort(const HyperedgePtr& edge);

		// ── settleEdgePlacement ───────────────────────────────────────────────────────────────────────
		//
		// Places a freshly created (unsegmented, unlayered) hyperedge into the layer structure: if the
		// edge is short, it is registered directly at its source layer via addHyperedgeToLayer; otherwise
		// it is decomposed into segments via splitLongEdge.
		//
		// This is the "decide short vs. long and act accordingly" step that recurs at every call site
		// that creates or settles a hyperedge with no prior segment/layer state to clean up first.
		// Compare with resettleEdge, below, which additionally handles an edge that may already be
		// registered in a layer and/or already have segments from a previous split.
		//
		// Returns the value of edgeIsShort(edge): the source layer k >= 0 if the edge is short, or -1 if
		// it needed to be split.
		//
		int settleEdgePlacement(const HyperedgePtr& edge, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── collectSegmentDummies ─────────────────────────────────────────────────────────────────────
		//
		// Scans every segment of an already-split edge and appends each dummy source node found to
		// out_nodes, widening min_layer/max_layer to cover the layer range spanned by those sources.
		// Does not modify the edge itself; assumes splitLongEdge has already been called. min_layer/
		// max_layer are only ever widened, never narrowed, so callers should pre-populate them with
		// whatever bounds are relevant on top of which the split's dummies should be considered.
		//
		// include_real_sources controls whether the very first segment's real (non-dummy) sources also
		// count towards the bounds. Because splitLongEdge's first segment is the only one with no carry
		// dummy among its sources (see splitLongEdge), the two modes can differ by exactly one layer at
		// the shallow end: with include_real_sources = true (the default), min_layer can reach down to
		// the edge's original source layer; with false, it only reaches the layer of the first dummy,
		// one layer deeper. Pass false to reproduce a call site that historically only considered dummy
		// nodes when computing its sifting range.
		//
		void collectSegmentDummies(const HyperedgePtr& edge, std::vector<Node*>& out_nodes, int& min_layer, int& max_layer, bool include_real_sources = true);

		// ── settleEdgePlacementAndCollectDummies ─────────────────────────────────────────────────────
		//
		// Combines settleEdgePlacement with collectSegmentDummies: places the edge, and if it had to be
		// split, collects the newly created dummy nodes into seed_nodes and widens min_layer/max_layer
		// accordingly. If the edge is short, seed_nodes/min_layer/max_layer are left exactly as the
		// caller passed them in, so callers should pre-populate them with whatever nodes/bounds are
		// relevant to the short case before calling this (this is what almost every call site that
		// creates or rebuilds a hyperedge needs immediately afterwards, to know what to hand to
		// minimizeCrossingsForNodes).
		//
		// include_real_sources is forwarded to collectSegmentDummies; see its comment above.
		//
		// Returns the same value as settleEdgePlacement.
		//
		int settleEdgePlacementAndCollectDummies(const HyperedgePtr& edge, std::vector<Node*>& seed_nodes, int& min_layer, int& max_layer, bool include_real_sources = true, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);


		// ── settleAndMinimizeIfSplit ──────────────────────────────────────────────────────────────────
		//
		// Convenience wrapper for the common case of settling a freshly created edge that has no
		// existing node to seed the minimization with: if the edge had to be split, its new dummy nodes
		// are placed via minimizeCrossingsForNodes; if it turned out short, nothing further is done,
		// since a short edge introduces no new dummy nodes to place.
		//
		void settleAndMinimizeIfSplit(const HyperedgePtr& edge, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── minimizeIfSplit ───────────────────────────────────────────────────────────────────────────
		//
		// The second half of settleAndMinimizeIfSplit, for an edge settled earlier: if it is split,
		// its dummy nodes are placed via minimizeCrossingsForNodes, over the layers they span (and
		// its real sources' too, with include_real_sources). For the edits that settle every edge
		// first and close up the layers left empty (cleanUp) before sifting anything.
		//
		void minimizeIfSplit(const HyperedgePtr& edge, bool include_real_sources = true);

		// ── collapseToShortLayer ──────────────────────────────────────────────────────────────────────
		//
		// Used when an existing (possibly already-split) edge has just become short again after losing
		// some of its sources or targets: dissolves any existing segments and registers the edge at
		// layer k directly.
		//
		void collapseToShortLayer(const HyperedgePtr& edge, int k, std::set<int>* out_altered_layers = nullptr);

		// ── resettleEdge ──────────────────────────────────────────────────────────────────────────────
		//
		// Re-evaluates the placement of an edge that may already be registered in a layer and/or already
		// have segments (used after node relocation, where an edge's shortness may have changed as a
		// side effect). If the edge is now short, any existing segments are dissolved and the edge is
		// moved to the correct layer (a no-op if it is already there); if it is long, it is (re-)split
		// via splitLongEdge, which itself dissolves any stale segments before rebuilding them.
		//
		void resettleEdge(const HyperedgePtr& edge, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── relocateAndMinimize ───────────────────────────────────────────────────────────────────────
		//
		// Relocates `nodes` (see relocateNodes: each to the layer its depth rule, or its desired layer,
		// now asks for, with everything hanging from it) and, if anything moved, runs global sifting
		// over exactly the layers where something was placed: the relocated nodes, every descendant
		// that moved and every dummy node the re-split edges brought. Layers that only lost nodes
		// cannot gain crossings, so they are left alone. Returns whether anything moved.
		//
		// `touched` may come with layers the caller has already changed (e.g. edges re-split while
		// removing implied connections), to be sifted in the same pass.
		//
		// The span is safe to use after the relocation's cleanUp(): a layer can only be dropped once
		// a node has left it for a shallower one, which is itself in the span, so touched.min never
		// goes stale; touched.max can end up one layer too deep, which only widens the pass (and
		// minimizeCrossings clamps it to the last layer).
		//
		bool relocateAndMinimize(const std::vector<NodePtr>& nodes, std::set<int>* out_altered_layers,
			int sifting_rounds = 10, LayerSpan touched = {});

		// ============================================================================
		// Helper methods for connection management
		// ============================================================================

		// ── resyncSegmentEndpoints ────────────────────────────────────────────────────────────────────
		//
		// Used by splitLongEdge to update a reused segment's source/target set in place, rather than
		// destroying and recreating it, when the segment's endpoints have changed between the
		// previous split and this one. Computes which sources/targets were added, removed, or kept,
		// breaks/establishes parent-child links accordingly, and applies the change to the segment.
		// No-ops entirely if nothing actually changed.
		//
		// Reports segment->getLayer() into out_altered_layers whenever the segment survives with a
		// different source or target set than before (gaining or losing a member both qualify).
		//
		void resyncSegmentEndpoints(const HyperedgePtr& segment, const std::vector<NodePtr>& new_sources, const std::vector<NodePtr>& new_targets, std::set<int>* out_altered_layers = nullptr);

		// ── splitLongEdge ────────────────────────────────────────────────────────────────────────────
		//
		// Decomposes a long hyperedge into a chain of short segment edges, inserting dummy nodes
		// in every intermediate layer so that the layering invariant is satisfied.
		//
		// The algorithm groups sources and targets by layer, then iterates layer-by-layer from the
		// shallowest source to the deepest target. For each step L → L+1, a segment edge is created
		// whose sources are the real sources at layer L (if any) plus a carry dummy produced by the
		// previous segment, and whose targets are the real targets at layer L+1 (if any) plus a new
		// carry dummy that will feed the next segment. This carry dummy threads the signal through
		// layers that have neither real sources nor real targets.
		//
		// If the edge was already split (segments exist), segments and dummies at layers still
		// covered by the new split are reused in place via resyncSegmentEndpoints rather than
		// destroyed and recreated; anything left over from the old split that isn't reused is torn
		// down.
		//
		void splitLongEdge(const HyperedgePtr& long_edge, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── dissolveSegments ─────────────────────────────────────────────────────────────────────────
		//
		// Removes all segment edges and their associated dummy nodes for the given set of original
		// edges. The original edges themselves are left intact; only the segment decomposition is
		// torn down so that the edges can be treated as un-split (i.e. their segment list becomes
		// empty again).
		//
		// All dummy sources and targets belonging to any of the segments are collected, removed from
		// their layers, and erased from all_nodes_ in a single batch for efficiency.
		//
		void dissolveSegments(const std::unordered_set<Hyperedge*>& long_edges);

		// ── removeTransitiveConnections ───────────────────────────────────────────────────────────────
		//
		// Given a set of parents and a set of children that are about to be linked by a new edge,
		// finds and removes all pre-existing hyperedge connections that the new edge makes redundant
		// by transitivity.
		//
		// Specifically, for every existing edge whose sources are ancestors of (or equal to) the
		// new parents AND whose targets are descendants of (or equal to) the new children, the
		// overlapping (source, target) combinations are redundant. The ancestor sources are removed
		// from those edges; if the remaining targets of those sources are still needed, a new trimmed
		// edge is created to preserve that non-redundant information. If that trimmed edge is long,
		// it is split, creating new dummy nodes in intermediate layers.
		//
		// This enforces the Hasse-diagram invariant: no connection exists if it can be inferred by
		// following other connections transitively.
		//
		// edge_to_skip, if provided, is excluded from the scan entirely. This is needed when a caller
		// has just created a replacement edge that exactly represents the connection currently being
		// added (parents -> children): without exclusion, that replacement would be found by this
		// function as a trivial self-match (its sources are among parents, its target is among
		// children) and be destroyed with nothing put in its place, silently discarding the very
		// connection the caller just built.
		//
		void removeTransitiveConnections(const std::vector<NodePtr>& parents, const std::vector<NodePtr>& children, const HyperedgePtr& edge_to_skip = nullptr, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── ConnectionBlock ───────────────────────────────────────────────────────────────────────────
		//
		// Every connection (source, target) with source in *sources and target in *targets.
		// Non-owning: the sets must outlive the call that receives the block.
		//
		struct ConnectionBlock {
			const std::unordered_set<Node*>* sources;
			const std::unordered_set<Node*>* targets;
		};

		// ── removeConnectionPairs ─────────────────────────────────────────────────────────────────────
		//
		// Removes every connection that falls in any of the given blocks from every original hyperedge
		// except edge_to_skip, in a single scan over the hyperedges, while keeping every other
		// connection those hyperedges encoded. Within one hyperedge, each source loses the union of its
		// matching targets over all blocks; sources that lose the same targets are handled together
		// through removePairsFromEdge. Blocks may overlap freely (on the same hyperedge, or even on the
		// same source): since each source's union is removed at once, a trimmed edge never carries a
		// connection from any block, which is why trimmed edges need no re-scan.
		// The blocks are taken as given: callers compute them before the call, on the graph as it is.
		// Returns true if any hyperedge was changed.
		//
		// This is the per-edge work behind removeTransitiveConnections and
		// removeConnectionsMadeRedundantThrough.
		//
		bool removeConnectionPairs(const std::vector<ConnectionBlock>& blocks, const HyperedgePtr& edge_to_skip = nullptr, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── removePairsFromEdge ───────────────────────────────────────────────────────────────────────
		//
		// Removes the connections sources x targets (sources among edge's sources, targets among its
		// targets) from a single original hyperedge, keeping everything else it encoded: the sources
		// are removed from edge (dissolving it if none are left) and, if they still reach other
		// targets of edge, a new edge sources -> (those targets) is created and settled.
		// Like removeSourcesFromHyperedge, it also drops the real nodes' parent/child links for the
		// removed connections. Returns the new edge, if one was created.
		//
		HyperedgePtr removePairsFromEdge(const HyperedgePtr& edge, const std::unordered_set<Node*>& sources, const std::unordered_set<Node*>& targets, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── removeDuplicateConnections ────────────────────────────────────────────────────────────────
		//
		// Used by fuseNodes. Every connection must belong to exactly one hyperedge, but after a fusion
		// node can reach (or be reached from) the same neighbour through a hyperedge inherited from each
		// of the fused nodes. For every two hyperedges sharing connections with node on the same side,
		// one of them gives up the shared connections (see removePairsFromEdge), chosen by, in order:
		//   1. the one that would disappear entirely (it is contained in the other);
		//   2. the one that can drop them without creating a new hyperedge;
		//   3. the one with fewer connections, so the larger grouping stays intact;
		//   4. one listed in yielding_edges (the absorbed node's), so the survivor's structure prevails.
		// Must only be called while the layering is consistent. Returns true if anything changed.
		//
		bool removeDuplicateConnections(const NodePtr& node,
			const std::unordered_set<HyperedgePtr, HyperedgePtrHash>& yielding_edges,
			LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── removeConnectionsMadeRedundantThrough ─────────────────────────────────────────────────────
		//
		// Used by fuseNodes once node has absorbed another node's parents and children. Any new path in
		// the graph goes through node, so a connection u -> v is now redundant exactly when there is a
		// longer path u ~> node ~> v. That happens in three cases, all removed here:
		//   1. u is a strict ancestor and v a strict descendant of node (implied via node).
		//   2. v == node and u is a strict ancestor of one of node's parents.
		//   3. u == node and v is a strict descendant of one of node's children.
		// Must only be called while the layering is consistent.
		//
		bool removeConnectionsMadeRedundantThrough(const NodePtr& node, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── resolveOwnRedundantTargets ────────────────────────────────────────────────────────────────
		//
		// Used exclusively by addTargetToEdge, right before its sources are extended to also reach
		// `target`: strips any of edge's pre-existing targets that become transitively redundant once
		// edge's sources can reach them via `target` (and anything target already reaches). If this
		// drains every target from edge, edge is dissolved by the strip itself, and a fresh replacement
		// {edge's sources} -> {target} is built and settled in its place.
		//
		// Returns the replacement edge if edge was dissolved and replaced this way — in that case the
		// caller must not use edge any further, must not call edge->addTarget(target) itself (the
		// replacement already carries that connection), and must pass the returned edge as edge_to_skip
		// to any subsequent removeTransitiveConnections call, or that call will find and destroy it as
		// a trivial self-match. Returns nullptr if edge survived (possibly with some targets removed),
		// in which case the caller's normal edge->addTarget(target) is still required.
		//
		HyperedgePtr resolveOwnRedundantTargets(const HyperedgePtr& edge, const NodePtr& target, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── resolveTargetLayer ───────────────────────────────────────────────────────────────────────
		//
		// Computes the layer a node should currently occupy, following the depth rule or desired_layer
		// field of the node. The computation is performed in the following manner:
		//
		//   - If node has no override (getDesiredLayer() == -1), returns the depth-rule layer.
		//   - If the override is still strictly deeper than the depth-rule layer, it is honoured
		//     as-is and returned unchanged.
		//   - If the override is no longer doing anything (it now equals the depth-rule layer) or is
		//     no longer valid (it is now shallower than the depth-rule layer), the override is cleared
		//     and the plain depth-rule layer is returned instead.
		//
		// A node in an equivalence chain shares its layer with the whole chain: the depth-rule
		// layer is then the deepest among the members' own, and the override the deepest among
		// theirs that is still deeper than that. Every other member's override is cleared, so an
		// active override always equals the layer its node sits at.
		//
		int resolveTargetLayer(const NodePtr& node);

		// Records a box's desired layer (see relocateNodeToLayer) without moving it: for
		// subclasses, which Node does not let set it directly. relocateNodes then moves it.
		static void setDesiredLayerOf(Node& node, int desired_layer) noexcept { node.setDesiredLayer(desired_layer); }

		// ── relocateNodes ────────────────────────────────────────────────────────────────────────────
		//
		// `nodes` are boxes whose parents or desired layer the caller may just have changed. Each
		// box belongs at the layer resolveTargetLayer computes for it (the depth rule, or a valid
		// desired_layer override); if none of `nodes` is off that layer, nothing happens and it
		// returns false. Otherwise, in two phases:
		//
		//   Phase 1 – Layers: `nodes` and everything hanging from them, each chain of equivalent
		//     boxes as one unit (its members share a layer), are settled in topological order:
		//     a unit only after every unit it hangs from, so its layer is computed from where its
		//     parents finally are. A unit is looked at if it is one of `nodes` or a unit it hangs
		//     from moved, and moves at most once, all its members together.
		//
		//   Phase 2 – Lines: every original edge that starts or ends at a box that moved, or at
		//     one of `nodes`, is placed again or re-split (resettleEdge); then the chains are
		//     gathered and cleanUp closes the layers left empty.
		//
		// Returns true if at least one box changed layer. Callers use this return value to skip
		// redundant edge-splitting when the targets of a newly created edge have already been
		// placed by the relocation.
		//
		bool relocateNodes(const std::vector<NodePtr>& nodes, LayerSpan* out_new_layers = nullptr, std::set<int>* out_altered_layers = nullptr);

		// ── choosePositionForRelocatedNode ───────────────────────────────────────────────────────────
		//
		// Hook for subclasses that track a horizontal coordinate per node (namely
		// GraphicalHypergraph) to control where a relocated node lands within its new layer's node
		// list, instead of always being appended at the end. Called once per node, right before it
		// is (re-)inserted into its new layer.
		//
		virtual int choosePositionForRelocatedNode(int /*new_layer*/, const NodePtr& /*node*/) const {
			return -1;
		}

		// ── placeUnpositionedNodes ───────────────────────────────────────────────────────────────────
		//
		// Hook run right before every crossing minimization over [first_layer, last_layer]. Nodes
		// that were appended to a layer without any real position (new dummies, new parents...)
		// sit at its end only by accident; since the sifter keeps the current orders as its
		// starting point, subclasses that know where nodes were drawn (GraphicalHypergraph) move
		// those nodes (the ones in unplaced_) to a sensible spot first. Every other node keeps
		// its relative order.
		//
		virtual void placeUnpositionedNodes(int /*first_layer*/, int /*last_layer*/) {}

		// ── renumberLayersFrom ────────────────────────────────────────────────────────────
		//
		// Shifts every layer numbered from_layer or deeper up by exactly 1 (old_layer -> old_layer + 1),
		// leaving from_layer itself empty and every layer below it untouched. This is a pure
		// renumbering: it moves LayerData entries to their new keys and keeps every node's and
		// hyperedge's own layer_ field in sync, but does not create, destroy, or reconnect anything.
		//
		void renumberLayersFrom(int from_layer);

		// ── compactLayerNumbers ─────────────────────────────────────────────────────────
		//
		// Re-ranks every existing layer key to be dense and 0-based: the shallowest layer present
		// becomes 0, the next-shallowest becomes 1, and so on, with no gaps in between; regardless
		// of what the original numbers were or where any gaps sat.
		//
		// Called automatically at the end of cleanUp(), since that's the only place a layer entry is
		// ever erased. No-op (does not even walk layers_ a second time) if the numbering is already
		// dense from 0.
		//
		void compactLayerNumbers();

		// ── cleanUp ──────────────────────────────────────────────────────────────────────────────────
		//
		// Scans the layer map and erases any entries whose node list and outgoing edge list are both
		// empty. Called after structural modifications to prevent the layer map from accumulating
		// stale entries for layers that no longer contain any content.
		//
		// Layer numbers taken before it are renumbered with the layers: `span` (to the layers it
		// still covers; empty if none is left) and `altered` (an erased layer is dropped from it).
		//
		void cleanUp(LayerSpan* span = nullptr, std::set<int>* altered = nullptr);

		// ── parentIsInAncestors ───────────────────────────────────────────────────────────────────────
		//
		// Returns true if the given parent node can be reached by traversing upward (towards shallower
		// layers) from any of the given children nodes. Uses a pruned DFS that skips branches that are
		// provably shallower than the parent's layer, avoiding a full ancestor traversal.
		//
		// Used to detect redundant connections before they are added (if the parent is already an
		// ancestor, the connection adds no new structural information).
		//
		bool parentIsInAncestors(const std::vector<NodePtr>& children, const NodePtr& parent) const;

		// ── childIsInDescendants ──────────────────────────────────────────────────────────────────────
		//
		// Symmetric counterpart to parentIsInAncestors. Returns true if the given child node can be
		// reached by traversing downward (towards deeper layers) from any of the given parent nodes.
		// Branches deeper than the child's layer are pruned for efficiency.
		//
		bool childIsInDescendants(const std::vector<NodePtr>& parents, const NodePtr& child) const;

		// ── getAllAncestors ───────────────────────────────────────────────────────────────────────────
		//
		// Returns the set of all strict ancestors of the given nodes (i.e. every node reachable by
		// following parent links upward, excluding the input nodes themselves). Uses a recursive DFS
		// with a visited set to avoid revisiting nodes in graphs with shared ancestry.
		//
		std::unordered_set<Node*> getAllAncestors(const std::vector<NodePtr>& nodes);

		// ── getAllDescendants ─────────────────────────────────────────────────────────────────────────
		//
		// Returns the set of all strict descendants of the given nodes (i.e. every node reachable by
		// following child links downward, excluding the input nodes themselves). Uses a recursive DFS
		// with a visited set to avoid revisiting nodes in graphs with shared descendants.
		//
		std::unordered_set<Node*> getAllDescendants(const std::vector<NodePtr>& nodes);

		// ── checkCycles ───────────────────────────────────────────────────────────────────────────────
		//
		// Checks whether the subgraph reachable from the given node (following child links) contains
		// any directed cycle. Uses the standard DFS back-edge detection algorithm: a node is on the
		// current DFS path (tracked in a hash set for O(1) lookup); if a child is already on the path,
		// a cycle exists.
		//
		// Each equivalence chain counts as a single node: its children are those of all of its
		// members, and a member with a child in its own chain is a cycle.
		//
		// Called before permanently committing any structural change that adds new parent/child links,
		// so that the graph can be rolled back if a cycle would be introduced.
		//
		bool checkCycles(const NodePtr& node);

		// ====================================================================
		// Crossing minimization management
		// ====================================================================

		// ── minimizeCrossings ────────────────────────────────────────────────────────────────────────
		//
		// Runs the global sifting algorithm over all layers from start_layer to end_layer (the
		// deepest layer when end_layer is -1), writing the optimised node order back to
		// LayerData::nodes. The layers right above and below the range are only read: their
		// order, including every dummy chain reaching into them, stays as it is.
		//
		// This is the heavy-weight crossing minimization path. It is called after operations that
		// cause widespread structural disruption — such as node relocation with propagation — where
		// many layers are affected simultaneously and a focused per-node pass would be insufficient.
		// The number of sifting rounds is tuned per call site: higher values (e.g. 10) are used when
		// the disruption is large; lower values (e.g. 3) are used when fewer nodes are affected and
		// preserving the existing layout matters more than reaching a global optimum.
		//
		// Every layer starts from its current order, so the user's mental map is kept and
		// sifting only has to fix what is actually wrong. When the user has just moved nodes
		// sideways in their layer (moved, at start_layer - 1: a node, or a whole equivalence
		// chain), their descendants are first re-placed in each layer of the range so that they
		// follow them, and every other node keeps its relative order (see
		// GlobalSifter::buildBlockOrder).
		//
		// affected: the nodes the operation changed (the moved ones count too). Only their
		// crossingGroup is sifted, and every other node stays exactly where it was; with none,
		// the whole graph is. Among orders with the same crossings, sifting keeps the one
		// closest to where it started (see GlobalSifter::siftingStep).
		//
		// Returns the crossing count after sifting (of the group sifted, when there is one).
		//
		int minimizeCrossings(int sifting_rounds, int start_layer, int end_layer = -1,
			const std::vector<Node*>& affected = {}, const std::vector<Node*>& moved = {});

		// ── crossingGroup ───────────────────────────────────────────────────────────────────────────
		//
		// What crossing minimization works on after an operation that changed the given nodes:
		// their connected components, plus, for as long as there is one, any other component
		// that, in the layers of [first_layer, last_layer], is mixed with the group in some
		// layer, or to its left in one layer and to its right in another. A component that
		// stays on one side of the group all the way down never crosses it, so it is left
		// untouched; any other could, so it is sifted together with the group.
		// Seeds that are not in the graph are ignored; with no seeds, the group is empty.
		std::unordered_set<Node*> crossingGroup(const std::vector<Node*>& seeds,
			int first_layer, int last_layer) const;

		// ── minimizeCrossingsMIP ────────────────────────────────────────────────
		//
		// Always runs the existing heuristic pipeline first as a safety net and
		// then spends up to kMIPTimeBudgetSeconds attempting the exact solve.
		// The exact result is only kept if it is at least as good;
		// otherwise the heuristic ordering already written into the layers
		// stands untouched. Returns the resulting (possibly still heuristic)
		// crossing count, the dummies crossing an equivalence's line included.
		// Both keep every equivalence together, but may reorder its members; the
		// stored chains follow the layers afterwards (syncEquivalenceOrder).
		int minimizeCrossingsMIP();

		// ── minimizeCrossingsForNodes ─────────────────────────────────────────────────────────────────
		//
		// Runs a targeted crossing minimization pass that only moves the blocks associated with the
		// given nodes (plus any hub whose every neighbour is also movable), leaving all other nodes
		// in place. This preserves the existing layout as much as possible — the mental map — while
		// still finding the best positions for the newly introduced nodes.
		//
		// This is the light-weight crossing minimization path. It is called when a small number of
		// new nodes are introduced (a new real node, or the dummy nodes from a single edge split)
		// and the rest of the graph should be disturbed as little as possible.
		//
		// The sifting is performed over [start_layer, end_layer], and only among the nodes'
		// crossingGroup: the given nodes never jump into another part of the drawing, and every
		// node outside it stays exactly where it was. The result is written back to
		// LayerData::nodes. Returns the crossing count of that group after the pass.
		//
		int minimizeCrossingsForNodes(const std::vector<Node*>& nodes, int start_layer, int end_layer);

		// ── sanitizeType2Conflicts ───────────────────────────────────────────────────
		//
		// Brandes-Köpf takes an order with no Type 2 conflict: no two inner segments
		// (dummy -> dummy, one to one: the pieces of one long connection) cross. The
		// crossing minimizations keep that, but this is the safety net for any path that
		// does not: if some gap has two inner segments crossing, the layers from the
		// first such gap to the last, widened to whole dummy chains, are sifted again
		// with every node in them (the sifter writes them in the order of its blocks, a
		// whole chain being one block, so no two chains cross there). Should any conflict
		// be left, every layer is sifted. Returns how many pairs of inner segments
		// crossed before (0: nothing was touched).
		//
		int sanitizeType2Conflicts();

	private:
		// ── relabelLayerContents ─────────────────────────────────────────────────────────
		//
		// Shared plumbing for renumberLayersFrom and compactLayerNumbers: retargets every node's
		// (and, if active, its desired_layer_ override's) and every outgoing edge's stored layer
		// number from whatever it currently is to new_layer. Does not touch layers_ itself, callers
		// are responsible for moving the LayerData to its new key.
		//
		void relabelLayerContents(const LayerData& data, int new_layer);
	};
} // namespace hypergraph_logic