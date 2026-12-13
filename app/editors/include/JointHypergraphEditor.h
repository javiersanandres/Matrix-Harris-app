#pragma once
#include "HypergraphEditorBase.h"
#include "JointGraphicalHypergraph.h"

#include <memory>

namespace app_logic {
	using namespace hypergraph_logic;

	// ============================================================================
	// JointHypergraphEditor
	//
	// Editor for the per-project JointGraphicalHypergraph singleton. Inherits all
	// shared undo/redo machinery and forwarding methods from
	// HypergraphEditorBase<JointHypergraphEditor> and adds addHypergraph(), which
	// is specific to the joint graph.
	//
	// The node-creation API (createNode, createSource, createTarget) is
	// intentionally absent — it is disabled at the JointGraphicalHypergraph level
	// and there is no reason to expose it here at all.
	// ============================================================================
	class JointHypergraphEditor
		: public HypergraphEditorBase<JointHypergraphEditor> {
	public:

		// ── Construction ──────────────────────────────────────────────────────────

		// ── JointHypergraphEditor ─────────────────────────────────────────────────
		//
		// Takes ownership of the supplied joint graph and lays it out unless told
		// to keep the layout it carries (see InitialLayout). The undo and redo
		// stacks start empty.
		explicit JointHypergraphEditor(
			std::unique_ptr<JointGraphicalHypergraph> joint,
			InitialLayout layout = InitialLayout::Compute);

		// ── Joint-specific API ────────────────────────────────────────────────────

		// ── addHypergraph ─────────────────────────────────────────────────────────
		//
		// Clones the joint graph, attempts addHypergraph on the live joint, and
		// commits the snapshot to past_ only if the operation succeeds.
		void addHypergraph(GraphicalHypergraph& g, bool left);

		// Same, placed where the user clicked (see
		// JointGraphicalHypergraph::addHypergraph).
		void addHypergraph(GraphicalHypergraph& g, double click_x);

		// ── removeHypergraph / moveHypergraph ─────────────────────────────────────
		//
		// Take a diagram that is not mixed with others out of the joint, or move
		// it as a whole to where the user clicked. Undoable; the joint's
		// getGraph().isSeparable(id) says whether they are possible.
		void removeHypergraph(const std::string& id);

		// ── renameIncorporated ────────────────────────────────────────────────────
		//
		// The joint's name for a diagram follows the diagram's (see
		// JointGraphicalHypergraph::renameIncorporated). Not recorded in the
		// history: undoing a joint operation must not bring back an old name.
		void renameIncorporated(const std::string& id, const std::string& name) {
			joint_->renameIncorporated(id, name);
		}
		void moveHypergraph(const std::string& id, double click_x);

		// ── Moving up/down ────────────────────────────────────────────────────────
		//
		// See JointGraphicalHypergraph's "Moving diagrams". Undoable. Blocks are
		// moved and removed through HypergraphEditorBase.
		void moveHypergraphToLayer(const std::string& id, int top_layer);
		void moveHypergraph(const std::string& id, double click_x, int top_layer);

		// ── canUndo / canRedo predicates ──────────────────────────────────────────
		bool canUndo() const { return !past_.empty(); }
		bool canRedo() const { return !future_.empty(); }

	private:
		friend class HypergraphEditorBase<JointHypergraphEditor>;

		// ── graph() — required by HypergraphEditorBase ────────────────────────────
		JointGraphicalHypergraph& graph() { return *joint_; }
		const JointGraphicalHypergraph& graph() const { return *joint_; }

		// ── takeSnapshot() — required by HypergraphEditorBase ─────────────────────
		//
		// Clones the live joint graph via cloneJoint() and returns the clone as a
		// unique_ptr. Called at the start of every structural mutation before it
		// is attempted. The returned clone is only committed to past_ if the
		// mutation succeeds.
		std::unique_ptr<JointGraphicalHypergraph> takeSnapshot() {
			return joint_->cloneJoint();
		}

		// ── installSnapshot() — required by HypergraphEditorBase ──────────────────
		//
		// Makes snapshot the live joint graph (undo/redo of a structural change).
		void installSnapshot(std::unique_ptr<JointGraphicalHypergraph>&& snapshot) {
			joint_ = std::move(snapshot);
		}

		// ── rollBackTo() — required by HypergraphEditorBase ───────────────────────
		//
		// Makes snapshot the live joint graph after a failed edit, keeping the
		// failed one alive in rolled_back_ until the next step (see
		// HypergraphEditorBase::rollbackCount).
		void rollBackTo(std::unique_ptr<JointGraphicalHypergraph>&& snapshot) {
			rolled_back_.push_back(std::move(joint_));
			joint_ = std::move(snapshot);
		}

		using Snapshot = std::unique_ptr<JointGraphicalHypergraph>;

		std::unique_ptr<JointGraphicalHypergraph> joint_;
		std::vector<std::unique_ptr<JointGraphicalHypergraph>> rolled_back_; // see rollBackTo
		std::deque<HistoryEntry<Snapshot>> past_;
		std::deque<HistoryEntry<Snapshot>> future_;
	};

} // namespace app_logic