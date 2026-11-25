#pragma once

#include "Node.h"

#include <memory>
#include <set>
#include <vector>

namespace hypergraph_logic {
	class Hyperedge;
	using HyperedgePtr = std::shared_ptr<Hyperedge>;
	using WeakHyperedgePtr = std::weak_ptr<Hyperedge>;

	// Forward declaration for friend access
	class Hypergraph;
	class GraphicalHypergraph;
	class JointGraphicalHypergraph;

	// ============================================================================
	// Hyperedge
	//
	// A directed hyperedge  e = (S, T)  in a hierarchical hypergraph.
	//
	// Sources (S) and targets (T) are disjoint sets of nodes.  After long-edge
	// splitting every hyperedge connects only nodes on adjacent layers — that
	// invariant is enforced by the hypergraph, not here.
	//
	// Two kinds of hyperedge exist:
	//   Original  (isSegment() == false) — supplied by the caller.
	//   Segment   (isSegment() == true)  — one link in the chain that replaced
	//             a long original hyperedge during splitting.  A segment carries
	//             a weak back-reference to the original hyperedge it belongs to
	//             so the full chain can be reconstructed.
	//
	// Ownership model:
	//   - The graph holds HyperedgePtr (shared_ptr) for every hyperedge.
	//   - sources_ and targets_ are weak_ptr: the graph owns the nodes, and a
	//     hyperedge must not extend a node's lifetime.
	//   - origin_ is weak_ptr: the graph owns both the original hyperedge and
	//     its segments, so a segment must not extend the origin's lifetime.
	// ============================================================================
	class Hyperedge : public std::enable_shared_from_this<Hyperedge> {
		friend class Hypergraph;  // Allow Hypergraph to set layer.
		friend class GraphicalHypergraph;  // Allow GraphicalHypergraph to set the layer.
		friend class JointGraphicalHypergraph;  // Moves whole diagrams between layers.
	public:

		// ── Hyperedge (original) ──────────────────────────────────────────────────────────────────────
		//
		// Constructs an original hyperedge supplied by the caller, with the given sets of source
		// and target nodes. The edge is marked as non-segment and its layer is initialised to -1
		// (unassigned); the Hypergraph sets the layer once the edge is registered.
		//
		explicit Hyperedge(const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets);

		// ── Hyperedge (segment) ───────────────────────────────────────────────────────────────────────
		//
		// Constructs a segment hyperedge created during long-edge splitting. The segment is marked
		// as a segment and stores a weak back-reference to its origin (the original hyperedge it
		// belongs to). Its layer is initialised to -1 and set by the Hypergraph upon registration.
		//
		explicit Hyperedge(const WeakHyperedgePtr& origin, const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets);

		// ── isSegment ─────────────────────────────────────────────────────────────────────────────────
		//
		// Returns true if this hyperedge is a segment created during long-edge splitting,
		// false if it is an original hyperedge supplied by the caller.
		//
		bool isSegment() const noexcept;

		// ── getOrigin ─────────────────────────────────────────────────────────────────────────────────
		//
		// Returns the weak pointer to the original hyperedge this segment belongs to.
		// If this hyperedge is not a segment, the returned weak_ptr is null (default-constructed).
		// Callers must lock the result before use, since the graph owns the origin's lifetime.
		//
		WeakHyperedgePtr getOrigin() const noexcept;

		// ── getLayer ──────────────────────────────────────────────────────────────────────────────────
		//
		// Returns the layer index this hyperedge originates from, i.e. the layer of its source nodes.
		// A value of -1 means the edge has not yet been assigned to any layer by the Hypergraph.
		// For segment edges this is the layer of that particular segment's sources, not of the
		// original edge's sources.
		//
		int getLayer() const noexcept;

		// ── isContinuous / setContinuous / allEndsUncertain ───────────────────────────────────────────
		//
		// The line style is kept entirely in the uncertain ends (see below): a property of the
		// original hyperedge only, which a segment reports from its origin.
		//
		// isContinuous: no end is uncertain, so the whole connection is drawn continuous.
		// allEndsUncertain: every end is uncertain, so it is drawn dashed from end to end.
		// Anything in between is drawn partly dashed. Note that !isContinuous() does NOT mean
		// "dashed as a whole": ask allEndsUncertain() for that.
		//
		// setContinuous decides for the whole connection: true clears every uncertain end,
		// false marks them all. It throws std::logic_error on a segment.
		//
		bool isContinuous() const noexcept;
		bool allEndsUncertain() const noexcept;
		void setContinuous(bool continuous);

		// ── Uncertain ends ────────────────────────────────────────────────────────────────────────────
		//
		// One end of the connection -- a source or a target node -- can be marked as uncertain:
		// the user is not sure that node belongs to the connection. The part of the drawing that
		// only exists to reach an uncertain end is drawn discontinuous (see
		// GraphicalHypergraph's Port::uncertain and the renderer).
		//
		// Like the line style, the marks belong to the original hyperedge: on a segment the
		// queries answer for its origin, and the setters throw std::logic_error. Setting a mark
		// on a node that is not a source (resp. target) throws std::invalid_argument. A node that
		// leaves the connection loses its mark; one replaced by another (fusion) hands it over.
		//
		bool isSourceUncertain(const Node* node) const noexcept;
		bool isTargetUncertain(const Node* node) const noexcept;
		void setSourceUncertain(const NodePtr& node, bool uncertain);
		void setTargetUncertain(const NodePtr& node, bool uncertain);
		bool hasUncertainEnds() const noexcept;

		// ── setUncertainEnds ──────────────────────────────────────────────────────────────────────────
		//
		// Replaces the marks with exactly these ends, as they were recorded -- without the rule
		// in setSourceUncertain/setTargetUncertain that doubting the only end on a side doubts
		// the whole connection. For restoring a state (copies, files, undo/redo), not for user
		// edits. Throws like the setters above (segment, or a node not on that side), leaving
		// the marks unchanged.
		//
		void setUncertainEnds(const std::vector<NodePtr>& sources, const std::vector<NodePtr>& targets);

		// ====================================================================
		// Adjacency
		// ====================================================================

		// ── getSources ────────────────────────────────────────────────────────────────────────────────
		//
		// Returns the list of source nodes of this hyperedge, resolving and skipping any expired
		// weak pointers. The order reflects the insertion order of addSource calls.
		//
		std::vector<NodePtr> getSources() const;

		// ── getTargets ────────────────────────────────────────────────────────────────────────────────
		//
		// Returns the list of target nodes of this hyperedge, resolving and skipping any expired
		// weak pointers. The order reflects the insertion order of addTarget calls.
		//
		std::vector<NodePtr> getTargets() const;

		// ── containsSource ────────────────────────────────────────────────────────────────────────────
		//
		// Returns true if the given node appears in the source list of this hyperedge.
		// Null input always returns false. Expired weak pointers in the internal list are
		// skipped silently during the scan.
		//
		bool containsSource(const NodePtr& node) const;

		// ── containsTarget ────────────────────────────────────────────────────────────────────────────
		//
		// Returns true if the given node appears in the target list of this hyperedge.
		// Null input always returns false. Expired weak pointers in the internal list are
		// skipped silently during the scan.
		//
		bool containsTarget(const NodePtr& node) const;

		// ====================================================================
		// Mutation
		// ====================================================================

		// ── addSource ─────────────────────────────────────────────────────────────────────────────────
		//
		// Appends the given node to the source list of this hyperedge, stored as a weak pointer.
		// No-ops if the node is null or is already present in the source list.
		// Does not establish any parent/child links on the nodes — the Hypergraph handles that.
		//
		void addSource(const NodePtr& node);

		// ── addTarget ─────────────────────────────────────────────────────────────────────────────────
		//
		// Appends the given node to the target list of this hyperedge, stored as a weak pointer.
		// No-ops if the node is null or is already present in the target list.
		// Does not establish any parent/child links on the nodes — the Hypergraph handles that.
		//
		void addTarget(const NodePtr& node);

		// ── removeSource ──────────────────────────────────────────────────────────────────────────────
		//
		// Removes the given node from the source list of this hyperedge. Also prunes any expired
		// weak pointers encountered during the scan as a side effect.
		// Returns true if the node was found and removed, false otherwise.
		// Does not update any parent/child links on the nodes — the Hypergraph handles that.
		//
		bool removeSource(const NodePtr& node);

		// ── removeTarget ──────────────────────────────────────────────────────────────────────────────
		//
		// Removes the given node from the target list of this hyperedge. Also prunes any expired
		// weak pointers encountered during the scan as a side effect.
		// Returns true if the node was found and removed, false otherwise.
		// Does not update any parent/child links on the nodes — the Hypergraph handles that.
		//
		bool removeTarget(const NodePtr& node);

		// ── replaceSource (single) ────────────────────────────────────────────────────────────────────
		//
		// Convenience overload that replaces oldNode with a single newNode in the source list.
		// Delegates to the vector overload.
		//
		void replaceSource(const NodePtr& oldNode, const NodePtr& newNode);

		// ── replaceSource (multi) ─────────────────────────────────────────────────────────────────────
		//
		// Replaces oldNode with one or more new source nodes in the source list, inserted at the
		// position previously occupied by oldNode. New nodes already present in the source list are
		// skipped to prevent duplicates. If none of the new nodes can be inserted (all duplicates),
		// oldNode is re-inserted to avoid leaving the source list shorter than intended.
		// Does not update any parent/child links — the Hypergraph handles that separately.
		//
		void replaceSource(const NodePtr& oldNode, const std::vector<NodePtr>& newNodes);

		// ── replaceTarget (single) ────────────────────────────────────────────────────────────────────
		//
		// Convenience overload that replaces oldNode with a single newNode in the target list.
		// Delegates to the vector overload.
		//
		void replaceTarget(const NodePtr& oldNode, const NodePtr& newNode);

		// ── replaceTarget (multi) ─────────────────────────────────────────────────────────────────────
		//
		// Replaces oldNode with one or more new target nodes in the target list, inserted at the
		// position previously occupied by oldNode. New nodes already present in the target list are
		// skipped to prevent duplicates. If none of the new nodes can be inserted (all duplicates),
		// oldNode is re-inserted to avoid leaving the target list shorter than intended.
		// Does not update any parent/child links — the Hypergraph handles that separately.
		//
		void replaceTarget(const NodePtr& oldNode, const std::vector<NodePtr>& newNodes);

		// Where this hyperedge stands in its graph's creation order (see
		// Node::creationOrder: nodes and hyperedges share one counter).
		std::uint64_t creationOrder() const noexcept { return creation_order_; }

	private:
		std::uint64_t creation_order_ = 0; // set by the graph that owns the hyperedge
		bool is_segment_;
		WeakHyperedgePtr origin_;
		int layer_;  // Layer this hyperedge originates from (set by Hypergraph)
		std::set<const Node*> uncertain_sources_;  // Uncertain ends (originals only)
		std::set<const Node*> uncertain_targets_;

		// The original hyperedge whose style and marks this one follows (itself, or a
		// segment's origin); nullptr if the origin is gone.
		const Hyperedge* styleOwner() const noexcept;
		std::vector<WeakNodePtr> sources_;
		std::vector<WeakNodePtr> targets_;

		/// Set the layer this hyperedge originates from (called by Hypergraph only)
		void setLayer(int layer) noexcept;
	};

}