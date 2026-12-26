#pragma once
#include "GraphicalHypergraph.h"
#include "MIPCancellationToken.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include "Text.h"


using json = nlohmann::json;

namespace app_logic {
	using namespace hypergraph_logic;

	// ============================================================================
	// History entries
	//
	// Each step of the undo/redo history is one of two kinds:
	//
	//   - A snapshot: a full copy of the graph. Used by the operations that
	//     rebuild the structure (adding, removing or fusing boxes and connections,
	//     moving boxes, minimising crossings...), which are too intricate to
	//     invert by hand. The entry always holds "the other" state: on the undo
	//     stack, the graph before the operation; once undone, the graph after it.
	//
	//   - A LocalChange: a pair of small functions that undo and redo one cosmetic
	//     change (a name, a box's attributes, a connection's line style). No copy
	//     of the graph is made.
	//
	// Snapshots replace the graph's objects on undo/redo, so a LocalChange never
	// holds pointers: it finds its box (or connection) again by position (see
	// NodeLocator / EdgeLocator), which is the same in every copy of the same
	// state.
	//
	// before / after identify the editor's state on each side of the step (see
	// HypergraphEditorBase::isAtSavedState).
	// ============================================================================
	// ============================================================================
	// InitialLayout
	//
	// What an editor does with the layout of the graph it is given:
	//   Compute  lays the graph out (the graph was built in code, or changed
	//            since it was last laid out).
	//   Keep     uses the layout the graph already carries, e.g. one just read
	//            by fromJSON, which restores it in full. Laying it out again
	//            would only repeat the work -- and could re-order the bars
	//            differently from what was saved.
	// ============================================================================
	enum class InitialLayout { Compute, Keep };

	struct LocalChange {
		std::function<void(GraphicalHypergraph&)> undo;
		std::function<void(GraphicalHypergraph&)> redo;
	};

	template <typename Snapshot>
	struct HistoryEntry {
		std::variant<Snapshot, LocalChange> change;
		std::uint64_t before = 0;
		std::uint64_t after = 0;
	};

	// ============================================================================
	// HypergraphEditorBase<Derived>
	//
	// CRTP base class that implements all shared undo/redo machinery and the full
	// set of forwarding methods that are common to both HypergraphEditor and
	// JointHypergraphEditor.
	//
	// The undo and redo stacks live in the derived classes because the snapshot
	// type for JointGraphicalHypergraph is different from the one for
	// GraphicalHypergraph; the derived class provides:
	//   graph()                  the live graph
	//   takeSnapshot()           a full copy of it
	//   installSnapshot(s)       makes s the live graph
	//   past_, future_           std::deque<HistoryEntry<Snapshot>>
	//
	// Transactional snapshot model (structural operations):
	//   1. Clone the live graph via derived().takeSnapshot() into a local variable.
	//   2. Attempt the mutation (and computeLayout if needed) inside a try block.
	//   3. On SUCCESS  -> commitSnapshot(std::move(saved)).
	//      The snapshot lands on past_ and future_ is cleared only now.
	//   4. On FAILURE  -> the clone becomes the live graph again (rollback), so
	//      nothing the edit had already changed stays, and the exception goes
	//      on. Nothing reaches the history. (See transact and rollbackCount.)
	//
	// Local model (cosmetic operations): the change is applied, and on success
	// commitLocal() records how to undo and redo it. A change that would leave
	// everything as it was records nothing.
	//
	// Read-only queries and toJSON() never touch the history.
	// ============================================================================
	template <typename Derived>
	class HypergraphEditorBase {
	public:

		// This is the maximum number of steps that the undo and redo stacks can
		// hold. When the cap is exceeded, the oldest step is discarded. It is
		// unlikely that the user will want to undo more than 50 steps, and keeping
		// more snapshots in memory would be wasteful.
		static constexpr int MAX_HISTORY = 50;

		// ── Undo / Redo ───────────────────────────────────────────────────────────

		// ── canUndo ───────────────────────────────────────────────────────────────
		//
		// Returns true if there is at least one state in the undo stack.
		// The graphical engine can use this to enable or disable the undo
		// button in the UI.
		bool canUndo() const { return derived().canUndo(); }

		// ── canRedo ───────────────────────────────────────────────────────────────
		//
		// Returns true if there is at least one state in the redo stack.
		// The graphical engine can use this to enable or disable the redo
		// button in the UI.
		bool canRedo() const { return derived().canRedo(); }

		// ── undo ──────────────────────────────────────────────────────────────────
		//
		// Reverts the graph to the state before the last mutating operation.
		// The current state is pushed onto the redo stack so it can be recovered.
		// Throws std::logic_error if the undo stack is empty.
		void undo() {
			step(derived().past_, derived().future_, true);
		}

		// ── redo ──────────────────────────────────────────────────────────────────
		//
		// Re-applies the most recently undone mutating operation.
		// The current state is pushed onto the undo stack.
		// Throws std::logic_error if the redo stack is empty.
		void redo() {
			step(derived().future_, derived().past_, false);
		}

		// ── Saved state ───────────────────────────────────────────────────────────
		//
		// Every change gives the editor a new state id; undo and redo go back to
		// the id the graph had on that side of the step. markSaved() remembers the
		// current id, and isAtSavedState() tells whether the graph is back in
		// exactly that state (e.g. after undoing every change made since saving),
		// however many steps were done and undone in between.
		// A new editor starts at its saved state.
		bool isAtSavedState() const { return state_ == saved_state_; }
		void markSaved() { saved_state_ = state_; }

		// ── Read-only queries (no snapshot needed) ────────────────────────────────

		const std::string& getName() const {
			return derived().graph().getName();
		}
		const std::string& getId() const {
			return derived().graph().getId();
		}
		int getLayerCount() const {
			return derived().graph().getLayerCount();
		}
		const std::map<int, LayerData>& getLayers() const {
			return derived().graph().getLayers();
		}
		const LayerData& getLayerData(int layer) const {
			return derived().graph().getLayerData(layer);
		}
		std::vector<NodePtr> getNodesAt(int layer) const {
			return derived().graph().getNodesAt(layer);
		}
		std::vector<NodePtr> getAllNodes() const {
			return derived().graph().getAllNodes();
		}
		std::vector<HyperedgePtr> getAllHyperedges() const {
			return derived().graph().getAllHyperedges();
		}
		double getX(const NodePtr& node) const {
			return derived().graph().getX(node);
		}

		// ── toJSON ────────────────────────────────────────────────────────────────
		//
		// Serializes the current graph state to a JSON file.
		// Read-only — does not snapshot, does not affect the undo/redo stacks.
		void toJSON(json& j) const {
			derived().graph().toJSON(j);
		}

		// ── getGraph ──────────────────────────────────────────────────────────────
		//
		// Returns a const reference to the current graph so that the graphical
		// engine can read all layout and topology data for rendering without being
		// able to mutate the graph directly. The reference is valid until the next
		// mutating call on this editor, so the graphical engine should call
		// getGraph() every time.
		const auto& getGraph() const {
			return derived().graph();
		}

		// ── Mutating API shared by both editors ───────────────────────────────────

		// ── setName ───────────────────────────────────────────────────────────────
		//
		// Renames the diagram. Local change: undone without copying the graph.
		void setName(const std::string& name) {
			const std::string old_name = derived().graph().getName();
			if (old_name == name) return;
			derived().graph().setName(name);
			commitLocal({
				[old_name](GraphicalHypergraph& g) { g.setName(old_name); },
				[name](GraphicalHypergraph& g) { g.setName(name); } });
		}

		// ── setNameOutsideHistory ─────────────────────────────────────────────────
		//
		// Renames the diagram without a step in its history: for a name the app
		// gave it and changes on its own (a default name put in another
		// language), which the user has nothing to undo about.
		void setNameOutsideHistory(const std::string& name) {
			derived().graph().setName(name);
		}

		// ── renameNode ────────────────────────────────────────────────────────────
		//
		// Renames the node. Local change: undone without copying the graph.
		void renameNode(const NodePtr& node, const std::string& new_name) {
			if (!node) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no puede ser nula.")));
			const std::string old_name = node->getName();
			if (old_name == new_name) return;
			const NodeLocator at = locate(derived().graph(), node);
			node->setName(new_name);
			commitLocal({
				[at, old_name](GraphicalHypergraph& g) { resolve(g, at)->setName(old_name); },
				[at, new_name](GraphicalHypergraph& g) { resolve(g, at)->setName(new_name); } });
		}

		// ── setNodeAttributes ─────────────────────────────────────────────────────
		//
		// Sets the node's attributes (name, shape, size, colours, font size and
		// fire state all at once). Local change: undone without copying the graph.
		//
		// A new shape or size changes the node's box, so the layout is
		// recomputed in that case, which may re-order the bars around the node's
		// layer. The entry remembers that re-ordering and both drawings, so undo
		// and redo bring back exactly the drawing there was, not just an
		// equivalent one: laying it out again could give another, since the
		// solvers stop on a time limit.
		void setNodeAttributes(const NodePtr& node, const NodeAttributes& attributes) {
			if (std::optional<LocalChange> change = applyNodeAttributes(node, attributes))
				commitLocal(std::move(*change));
		}

		// ── setNodeAttributesWithFontSizeForAll ───────────────────────────────────
		//
		// setNodeAttributes, and every other box of the diagram takes the same font
		// size, so all the labels can be adjusted at once. Font sizes do not change
		// the layout. One step of the history: undone without copying the graph.
		void setNodeAttributesWithFontSizeForAll(const NodePtr& node, const NodeAttributes& attributes) {
			if (!node) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no puede ser nula.")));
			auto& graph = derived().graph();

			// The other boxes whose font size changes, and the size each one had.
			std::vector<std::pair<NodeLocator, int>> resized;
			for (const auto& other : graph.getAllNodes()) {
				if (other == node || other->isDummy() || other->getFontSize() == attributes.font_size) continue;
				resized.push_back({ locate(graph, other), other->getFontSize() });
			}
			auto setFontSizes = [](GraphicalHypergraph& g, const std::vector<std::pair<NodeLocator, int>>& boxes,
				std::optional<int> size) {
				for (const auto& [at, old_size] : boxes) {
					const NodePtr box = resolve(g, at);
					NodeAttributes a = box->getAttributes();
					a.font_size = size.value_or(old_size);
					box->setAttributes(a);
				}
			};

			// The box itself first: if its new shape cannot be laid out, it throws
			// with the graph as it was, before any other box is touched.
			std::optional<LocalChange> own = applyNodeAttributes(node, attributes);
			if (!own && resized.empty()) return;
			const int size = attributes.font_size;
			setFontSizes(graph, resized, size);

			commitLocal({
				[own, resized, setFontSizes](GraphicalHypergraph& g) {
					setFontSizes(g, resized, std::nullopt);
					if (own) own->undo(g);
				},
				[own, resized, setFontSizes, size](GraphicalHypergraph& g) {
					if (own) own->redo(g);
					setFontSizes(g, resized, size);
				} });
		}

		// ── setBoxDefaults ────────────────────────────────────────────────────────
		//
		// Gives the diagram these defaults for its new boxes (see
		// GraphicalHypergraph::getBoxDefaults). A step of its own in the history,
		// or, with join_last_step, part of the step just committed (the box edit
		// they come with), so that one undo takes both back. Nothing happens if
		// they do not change.
		void setBoxDefaults(const BoxDefaults& defaults, bool join_last_step = false) {
			auto& graph = derived().graph();
			const BoxDefaults old_defaults = graph.getBoxDefaults();
			if (old_defaults == defaults) return;
			graph.setBoxDefaults(defaults);
			auto& past = derived().past_;
			if (join_last_step && !past.empty()) {
				// A snapshot already holds the graph from before them, and swaps the
				// live one (with them) in on undo: nothing more to do. A local change
				// learns to set them back too.
				if (auto* local = std::get_if<LocalChange>(&past.back().change)) {
					LocalChange step = *local;
					*local = LocalChange{
						[step, old_defaults](GraphicalHypergraph& g) { step.undo(g); g.setBoxDefaults(old_defaults); },
						[step, defaults](GraphicalHypergraph& g) { step.redo(g); g.setBoxDefaults(defaults); } };
				}
				notifyMutated();
				return;
			}
			commitLocal({
				[old_defaults](GraphicalHypergraph& g) { g.setBoxDefaults(old_defaults); },
				[defaults](GraphicalHypergraph& g) { g.setBoxDefaults(defaults); } });
		}

		// Changes with every step done, undone or redone (see isAtSavedState):
		// comparing it before and after an operation tells whether it was recorded.
		std::uint64_t stateId() const { return state_; }

	private:
		// Applies the attributes to the node and returns how to undo and redo it,
		// or nothing if they were already the node's (see setNodeAttributes).
		std::optional<LocalChange> applyNodeAttributes(const NodePtr& node, const NodeAttributes& attributes) {
			if (!node) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no puede ser nula.")));
			auto& graph = derived().graph();
			const NodeAttributes old_attributes = node->getAttributes();
			if (old_attributes == attributes) return std::nullopt;
			const NodeLocator at = locate(graph, node);

			if (node->getShape() == attributes.shape && node->getWidth() == node->widthWith(attributes)
				&& node->getHeight() == attributes.boxHeight(node->getBoxSizes())) {
				node->setAttributes(attributes);
				return LocalChange{
					[at, old_attributes](GraphicalHypergraph& g) { resolve(g, at)->setAttributes(old_attributes); },
					[at, attributes](GraphicalHypergraph& g) { resolve(g, at)->setAttributes(attributes); } };
			}

			const int layer = node->getLayer();
			std::set<int> mip_layers{ layer };
			if (layer > 0) mip_layers.insert(layer - 1);
			std::map<int, std::vector<HyperedgePtr>> old_orders;
			for (int l : mip_layers) old_orders[l] = graph.getLayerData(l).outgoing_edges;
			const auto layout_before = std::make_shared<const GraphicalHypergraph::SavedLayout>(graph.saveLayout());

			node->setAttributes(attributes);
			try {
				graph.computeLayout(mip_layers, SolveBudget::quick());
			}
			catch (...) {
				// Leave the graph as it was: the old attributes, bars and drawing.
				node->setAttributes(old_attributes);
				for (const auto& [l, order] : old_orders) graph.setHyperedgeOrder(l, order);
				if (!graph.restoreLayout(*layout_before)) graph.computeLayout({}, SolveBudget::quick());
				throw;
			}
			const auto layout_after = std::make_shared<const GraphicalHypergraph::SavedLayout>(graph.saveLayout());

			// moved_from[l][i]: where the bar now at position i of layer l was before.
			std::map<int, std::vector<int>> moved_from;
			for (const auto& [l, old_order] : old_orders) {
				auto& indices = moved_from[l];
				for (const auto& e : graph.getLayerData(l).outgoing_edges)
					indices.push_back(static_cast<int>(
						std::find(old_order.begin(), old_order.end(), e) - old_order.begin()));
			}

			return LocalChange{
				[at, old_attributes, moved_from, layout_before](GraphicalHypergraph& g) {
					resolve(g, at)->setAttributes(old_attributes);
					for (const auto& [l, from] : moved_from) {
						const auto& now = g.getLayerData(l).outgoing_edges;
						std::vector<HyperedgePtr> before(now.size());
						for (size_t i = 0; i < now.size(); ++i) before.at(from.at(i)) = now[i];
						g.setHyperedgeOrder(l, before);
					}
					if (!g.restoreLayout(*layout_before)) g.computeLayout({}, SolveBudget::quick());
				},
				[at, attributes, moved_from, layout_after](GraphicalHypergraph& g) {
					resolve(g, at)->setAttributes(attributes);
					for (const auto& [l, from] : moved_from) {
						const auto& now = g.getLayerData(l).outgoing_edges;
						std::vector<HyperedgePtr> after;
						for (int i : from) after.push_back(now.at(i));
						g.setHyperedgeOrder(l, after);
					}
					if (!g.restoreLayout(*layout_after)) g.computeLayout({}, SolveBudget::quick());
				} };
		}

	public:
		// ── setHyperedgeContinuous ────────────────────────────────────────────────
		//
		// Draws the whole connection with a continuous (true) or discontinuous
		// (false) line, overriding any uncertain ends. Purely cosmetic, so the
		// layout is untouched. Local change: undone without copying the graph.
		// edge must be an original hyperedge (a segment throws).
		void setHyperedgeContinuous(const HyperedgePtr& edge, bool continuous) {
			if (!edge) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La conexión no puede ser nula.")));
			if (edge->isSegment()) throw std::logic_error(hypergraph_logic::text(LogicText::tr("Solo se puede cambiar la línea de la conexión completa.")));
			if (continuous ? edge->isContinuous() : edge->allEndsUncertain()) return;

			const EdgeLocator at = locate(derived().graph(), edge);
			const LineStyle before = lineStyleOf(derived().graph(), *edge);
			edge->setContinuous(continuous);
			derived().graph().refreshUncertainPorts();
			commitLocal(lineStyleChange(at, before, lineStyleOf(derived().graph(), *edge)));
		}

		// ── isConnectionEndUncertain ──────────────────────────────────────────────
		//
		// Whether the connection is doubted at node. (Dashed as a whole is every
		// end doubted, so there is nothing else to look at.)
		static bool isConnectionEndUncertain(const HyperedgePtr& edge, const NodePtr& node) {
			if (!edge || !node) return false;
			return edge->containsSource(node) ? edge->isSourceUncertain(node.get())
			                                  : edge->isTargetUncertain(node.get());
		}

		// ── setConnectionEndUncertain ─────────────────────────────────────────────
		//
		// Marks (or unmarks) the connection as uncertain at node, one of its sources
		// or targets. A connection drawn discontinuous as a whole counts as doubted
		// at every end, so unmarking one end of it keeps the others marked; and
		// marking every end is stored as "discontinuous as a whole". Undoable.
		void setConnectionEndUncertain(const HyperedgePtr& edge, const NodePtr& node, bool uncertain) {
			if (!edge || !node) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La conexión y la caja no pueden ser nulas.")));
			if (edge->isSegment()) throw std::logic_error(hypergraph_logic::text(LogicText::tr("Solo se puede marcar como dudosa la conexión completa.")));
			const bool as_source = edge->containsSource(node);
			if (!as_source && !edge->containsTarget(node))
				throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no forma parte de esta conexión.")));
			if (isConnectionEndUncertain(edge, node) == uncertain) return;

			auto& graph = derived().graph();
			const EdgeLocator at = locate(graph, edge);
			const LineStyle before = lineStyleOf(graph, *edge);
			if (as_source) edge->setSourceUncertain(node, uncertain);
			else           edge->setTargetUncertain(node, uncertain);

			graph.refreshUncertainPorts();
			commitLocal(lineStyleChange(at, before, lineStyleOf(graph, *edge)));
		}

		// ── addConnection ─────────────────────────────────────────────────────────
		//
		// Clones the graph, attempts addConnection + computeLayout(), and commits
		// the snapshot only if both succeed.
		HyperedgePtr addConnection(const NodePtr& parent, const NodePtr& child) {
			requireBox(parent);
			requireBox(child);
			return transact([&] {
				std::set<int> mip_layers;
				HyperedgePtr result = derived().graph().addConnection(parent, child, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
				return result;
			});
		}

		// ── addSourceToEdge ───────────────────────────────────────────────────────
		//
		// Clones the graph, attempts addSourceToEdge (resolving segments to their
		// origin) + computeLayout(), and commits the snapshot only if both succeed.
		void addSourceToEdge(const HyperedgePtr& edge, const NodePtr& source) {
			const HyperedgePtr origin = requireConnection(edge);
			requireBox(source);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().addSourceToEdge(origin, source, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── addTargetToEdge ───────────────────────────────────────────────────────
		//
		// Clones the graph, attempts addTargetToEdge (resolving segments to their
		// origin) + computeLayout(), and commits the snapshot only if both succeed.
		void addTargetToEdge(const HyperedgePtr& edge, const NodePtr& target) {
			const HyperedgePtr origin = requireConnection(edge);
			requireBox(target);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().addTargetToEdge(origin, target, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── removeNode ────────────────────────────────────────────────────────────
		//
		// Clones the graph, attempts removeNode + computeLayout(), and commits the
		// snapshot only if both succeed.
		void removeNode(const NodePtr& node) {
			requireBox(node);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().removeNode(node, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── removeConnection ──────────────────────────────────────────────────────
		//
		// Clones the graph, attempts removeConnection + computeLayout(), and commits
		// the snapshot only if both succeed.
		void removeConnection(const NodePtr& parent, const NodePtr& child) {
			requireBox(parent);
			requireBox(child);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().removeConnection(parent, child, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── removeSourceFromHyperedge ────────────────────────────────────────────
		//
		// Clones the graph, attempts removeSourceFromHyperedge (resolving segments)
		// + computeLayout(), and commits the snapshot only if both succeed.
		void removeSourceFromHyperedge(const HyperedgePtr& edge, const NodePtr& source) {
			const HyperedgePtr origin = requireConnection(edge);
			requireBox(source);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().removeSourcesFromHyperedge(origin, { source.get() }, true, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── removeTargetFromHyperedge ────────────────────────────────────────────
		//
		// Clones the graph, attempts removeTargetFromHyperedge (resolving segments)
		// + computeLayout(), and commits the snapshot only if both succeed.
		void removeTargetFromHyperedge(const HyperedgePtr& edge, const NodePtr& target) {
			const HyperedgePtr origin = requireConnection(edge);
			requireBox(target);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().removeTargetsFromHyperedge(origin, { target.get() }, true, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── removeHyperedge ───────────────────────────────────────────────────────
		//
		// Clones the graph, collects all targets of the origin edge, removes them
		// all (destroying the entire hyperedge) + computeLayout(), and commits the
		// snapshot only if both succeed.
		void removeHyperedge(const HyperedgePtr& edge) {
			const HyperedgePtr origin = requireConnection(edge);
			transact([&] {
				std::unordered_set<Node*> targets_set;
				for (const auto& t : origin->getTargets())
					targets_set.insert(t.get());
				std::set<int> mip_layers;
				derived().graph().removeTargetsFromHyperedge(origin, targets_set, true, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── fuseNodes ─────────────────────────────────────────────────────────────
		//
		// Clones the graph, attempts fuseNodes + computeLayout(), and commits the
		// snapshot only if both succeed. The fused node takes new_attributes in full.
		void fuseNodes(const NodePtr& node1, const NodePtr& node2,
			const NodeAttributes& new_attributes)
		{
			requireBox(node1);
			requireBox(node2);
			if (node1 == node2)
				throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("Una caja no se puede fusionar consigo misma.")));
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().fuseNodes(node1, node2, new_attributes, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		// ── Equivalences ──────────────────────────────────────────────────────────
		//
		// addEquivalence / removeEquivalence: clone the graph, attempt the change
		// + computeLayout(), and commit the snapshot only if both succeed (see
		// Hypergraph's "Equivalence management").
		//
		// setEquivalenceContinuous: the style of the line between neighbours a
		// and b. Purely cosmetic, so the layout is untouched; but it may restyle
		// other lines of the chain too (it changes the chain's certainty groups),
		// so the whole chain's groups are recorded. Local change: undone without
		// copying the graph. Nothing is recorded if the line already has that style.
		void addEquivalence(const NodePtr& a, const NodePtr& b, bool continuous = true) {
			requireBox(a);
			requireBox(b);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().addEquivalence(a, b, continuous, &mip_layers);
				// Merging two nodes can reshape many layers: the full budget.
				derived().graph().computeLayout(mip_layers, SolveBudget::full());
			});
		}

		void removeEquivalence(const NodePtr& a, const NodePtr& b) {
			requireBox(a);
			requireBox(b);
			transact([&] {
				std::set<int> mip_layers;
				derived().graph().removeEquivalence(a, b, &mip_layers);
				derived().graph().computeLayout(mip_layers, SolveBudget::quick());
			});
		}

		void setEquivalenceContinuous(const NodePtr& a, const NodePtr& b, bool continuous) {
			requireBox(a);
			requireBox(b);
			auto& graph = derived().graph();
			if (graph.isEquivalenceContinuous(a, b) == continuous) return; // throws if not neighbours
			const NodeLocator at = locate(graph, a);
			const std::vector<int> before = graph.getCertaintyGroups(a);
			graph.setEquivalenceContinuous(a, b, continuous);
			const std::vector<int> after = graph.getCertaintyGroups(a);
			commitLocal({
				[at, before](GraphicalHypergraph& g) { g.setCertaintyGroups(resolve(g, at), before); },
				[at, after](GraphicalHypergraph& g) { g.setCertaintyGroups(resolve(g, at), after); } });
		}

		// ── Blocks: moving and removing one ───────────────────────────────────────
		//
		// The block (connected component) that contains box, moved sideways to
		// click_x, up or down to top_layer, or both, or removed with all its boxes
		// and connections (see GraphicalHypergraph's "Blocks"; they lay the graph
		// out themselves). Undoable.
		void moveComponent(const NodePtr& box, double click_x) {
			requireBox(box);
			transact([&] { derived().graph().moveComponent(box.get(), click_x); });
		}

		void moveComponentToLayer(const NodePtr& box, int top_layer) {
			requireBox(box);
			transact([&] { derived().graph().moveComponentToLayer(box.get(), top_layer); });
		}

		void moveComponent(const NodePtr& box, double click_x, int top_layer) {
			requireBox(box);
			transact([&] { derived().graph().moveComponent(box.get(), click_x, top_layer); });
		}

		void removeComponent(const NodePtr& box) {
			requireBox(box);
			transact([&] { derived().graph().removeComponent(box.get()); });
		}

		// ── minimizeCrossings ("Minimize (fast)") ───────────────────────────────────────
		//
		// Clones the graph, runs GraphicalHypergraph::minimizeCrossings + computeLayout(), 
		// and commits the snapshot only if both succeed. Although minimizeCrossings does
		// not change the topology it does change the visible ordering of nodes, which
		// the user may want to undo. minimmizeCrossings call will last 5 seconds at most.
		// on_stage, if given, hears each step of the layout as it starts (from the
		// thread running this; see GraphicalHypergraph::setLayoutStageListener).
		int minimizeCrossings(const std::function<void(LayoutStage)>& on_stage = {}) {
			return transact([&] {
				int crossings = derived().graph().minimizeCrossings();
				computeLayoutReporting(on_stage);
				return crossings;
			});
		}

		// ── minimizeCrossingsInterruptible ("Minimize (slow)") ───────────────────
		//
		// Same as minimizeCrossings function above, except the exact solve runs 
		// with NO time limit, stoppable instead via `token`.
		//
		// IMPORTANT (threading): this method itself still blocks synchronously
		// until the exact solve stops, one way or another -- it does not spawn a
		// thread. The caller MUST invoke this from a worker thread, not the UI
		// thread, or the UI will be unable to process the Pause click (or
		// anything else) while this runs. Do not call this again, on any editor,
		// before a previously-armed call has actually started and returned.
		int minimizeCrossingsInterruptible(MIPCancellationToken& token,
			const std::function<void(LayoutStage)>& on_stage = {}) {
			return transact([&] {
				beginInterruptibleMIP(token);
				int crossings = derived().graph().minimizeCrossings();
				computeLayoutReporting(on_stage);
				return crossings;
			});
		}

		// computeLayout(), telling on_stage (if any) each step as it starts.
		void computeLayoutReporting(const std::function<void(LayoutStage)>& on_stage) {
			auto& graph = derived().graph();
			struct Unlisten {
				decltype(graph) g; // a reference: graph is auto&
				~Unlisten() { g.setLayoutStageListener({}); }
			} unlisten{ graph };
			graph.setLayoutStageListener(on_stage);
			graph.computeLayout();
		}

		// Runs edit (a call to one of this editor's operations), telling on_stage
		// (if any) each step of the layouts it runs as it starts, from the thread
		// running this. For the progress dialog of the edits with the full solve
		// budget (relocateNode, addEquivalence, moveComponent, ...).
		void reportingLayoutStages(const std::function<void(LayoutStage)>& on_stage,
			const std::function<void()>& edit) {
			auto& graph = derived().graph();
			struct Unlisten {
				decltype(graph) g; // a reference: graph is auto&
				~Unlisten() { g.setLayoutStageListener({}); }
			} unlisten{ graph };
			graph.setLayoutStageListener(on_stage);
			edit();
		}

		// ── relocateNode ───────────────────────────────────────────────────────────────
		//
		// Clones the graph, attempts to relocate both vertically and horizontally at the
		// same time, and commits the snapshot only on success. In another layer, the box
		// goes where new_x_coordinate (the drop, in the layout as it was) puts it there,
		// the dummies the move makes counting at their guessed x (see placeAtX); in its
		// own layer, relocateNodeInLayer decides. Moving a box reshapes the drawing, so
		// it keeps the full solve budget (SolveBudget::full()); other edits get quick().
		//
		// Which of the two it is, is decided before anything changes (the layer
		// the drop falls in, see layerForY): a move to another layer that fails
		// half way must not go on as a move within the layer.
		void relocateNode(const NodePtr& node, double new_x_coordinate, double new_y_coordinate) {
			requireBox(node);
			transact([&] {
				auto& graph = derived().graph();
				std::set<int> mip_layers;
				if (graph.layerForY(new_y_coordinate) == node->getLayer()) {
					graph.relocateNodeInLayer(node, new_x_coordinate, &mip_layers);
				}
				else {
					graph.relocateNodeToLayer(node, new_y_coordinate, &mip_layers);
					graph.placeAtX(node, new_x_coordinate, &mip_layers);
				}
				graph.computeLayout(mip_layers);
			});
		}

		// -─ onMutated callback ───────────────────────────────────────────────────────
		//
		// Callback function for when the graph changes: after every committed
		// change, undo and redo. The graphical engine uses it to refresh whether the
		// project has unsaved changes (see isAtSavedState).
		void setOnMutated(std::function<void()> callback) {
			on_mutated_ = std::move(callback);
		}

		void notifyMutated() {
			if (on_mutated_) on_mutated_();
		}

		// ── Conformer ─────────────────────────────────────────────────────────────
		//
		// What the graph must keep matching that lives outside it: the project's
		// settings (see Project::setSettings). It runs on the
		// live graph after every committed change, undo and redo -- an undone step
		// brings back a copy of the graph from before the settings last changed --
		// and whenever conform() is called. What it changes is not a step of the
		// history: it never touches the stacks.
		void setConformer(std::function<void(GraphicalHypergraph&)> conformer) {
			conformer_ = std::move(conformer);
		}

		void conform() {
			if (conformer_) conformer_(derived().graph());
		}

		// ── applyEverywhere ───────────────────────────────────────────────────────
		//
		// Applies change to the live graph and to every copy of it the history
		// keeps, so a change made outside the history (see Project::setSettings)
		// also holds in whatever undo and redo bring back. Steps recorded as local
		// changes replay only what they changed, so they need nothing.
		void applyEverywhere(const std::function<void(GraphicalHypergraph&)>& change) {
			change(derived().graph());
			auto inHistory = [&](auto& stack) {
				for (auto& entry : stack)
					if (auto* snapshot = std::get_if<0>(&entry.change)) change(graphOf(*snapshot));
			};
			inHistory(derived().past_);
			inHistory(derived().future_);
		}

		// ── rollbackCount ─────────────────────────────────────────────────────────
		//
		// How many edits have failed and been rolled back (see transact). A
		// rollback puts a copy of the graph in place of the live one, so whatever
		// still points into the graph (the scene's items, a pending interaction)
		// must be rebuilt when this changes. Until the next step is done, undone
		// or redone, the editor keeps the failed graph's objects alive, so a view
		// still drawing them (e.g. while an edit runs on another thread) reads
		// valid memory.
		std::uint64_t rollbackCount() const { return rollbacks_; }

	protected:
		// ── transact ──────────────────────────────────────────────────────────────
		//
		// Runs edit (a structural change of the live graph, with its layout) as
		// one step of the history. On success the graph from before it is
		// committed as the step's snapshot. If edit throws, the live graph goes
		// back to exactly how it was before (that same snapshot) and the
		// exception goes on: a failed edit never leaves a half-changed diagram.
		template <typename Edit>
		auto transact(Edit&& edit) -> std::invoke_result_t<Edit&> {
			using Result = std::invoke_result_t<Edit&>;
			auto saved = derived().takeSnapshot();
			if constexpr (std::is_void_v<Result>) {
				try { edit(); }
				catch (...) { rollBackIfChanged(std::move(saved)); throw; }
				commitSnapshot(std::move(saved));
			}
			else {
				Result result{};
				try { result = edit(); }
				catch (...) { rollBackIfChanged(std::move(saved)); throw; }
				commitSnapshot(std::move(saved));
				return result;
			}
		}

		// ── requireBox / requireConnection ────────────────────────────────────────
		//
		// The arguments of an edit, checked before it starts: a box must be a
		// real box (not a dummy) of this diagram, and a connection one of its
		// own. A null, foreign or stale pointer (from a copy the history has
		// since replaced) is refused with std::invalid_argument instead of being
		// linked into the graph. requireConnection returns the original
		// connection, which is what the edits act on (a segment stands for it).
		void requireBox(const NodePtr& node) const {
			if (!node) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no puede ser nula.")));
			const auto& layers = derived().graph().getLayers();
			const auto layer = layers.find(node->getLayer());
			const bool here = layer != layers.end()
				&& std::find(layer->second.nodes.begin(), layer->second.nodes.end(), node) != layer->second.nodes.end();
			if (!here || node->isDummy())
				throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no forma parte de este esquema.")));
		}

		HyperedgePtr requireConnection(const HyperedgePtr& edge) const {
			if (!edge) throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La conexión no puede ser nula.")));
			const HyperedgePtr origin = edge->isSegment() ? edge->getOrigin().lock() : edge;
			const auto all = derived().graph().getAllHyperedges();
			if (!origin || std::find(all.begin(), all.end(), edge) == all.end()
				|| (origin != edge && std::find(all.begin(), all.end(), origin) == all.end()))
				throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La conexión no forma parte de este esquema.")));
			return origin;
		}

		// ── commitSnapshot ────────────────────────────────────────────────────────
		//
		// Records a structural change: snapshot is the graph as it was before it.
		// Only called after the change has fully succeeded — never on failure.
		template <typename Snapshot>
		void commitSnapshot(Snapshot&& snapshot) {
			using Entry = typename std::decay_t<decltype(derived().past_)>::value_type;
			push(Entry{ std::forward<Snapshot>(snapshot) });
		}

		// ── commitLocal ───────────────────────────────────────────────────────────
		//
		// Records a local change that has already been applied to the live graph.
		void commitLocal(LocalChange change) {
			using Entry = typename std::decay_t<decltype(derived().past_)>::value_type;
			push(Entry{ std::move(change) });
		}

	private:
		// ── Locators ──────────────────────────────────────────────────────────────
		//
		// How a LocalChange finds its box or connection again in whichever copy of
		// the graph is live when it is undone or redone. A box is found by its
		// layer and position in it; a connection, as the original hyperedge with
		// exactly those sources and targets.
		struct NodeLocator {
			int layer = 0;
			int index = 0;
		};

		struct EdgeLocator {
			std::vector<NodeLocator> sources;
			std::vector<NodeLocator> targets;
		};

		static NodeLocator locate(const GraphicalHypergraph& g, const NodePtr& node) {
			const auto& nodes = g.getLayerData(node->getLayer()).nodes;
			const auto it = std::find(nodes.begin(), nodes.end(), node);
			if (it == nodes.end())
				throw std::invalid_argument(hypergraph_logic::text(LogicText::tr("La caja no forma parte de este esquema.")));
			return { node->getLayer(), static_cast<int>(it - nodes.begin()) };
		}

		static NodePtr resolve(const GraphicalHypergraph& g, const NodeLocator& at) {
			const auto& nodes = g.getLayerData(at.layer).nodes;
			if (at.index < 0 || at.index >= static_cast<int>(nodes.size()))
				throw std::logic_error(hypergraph_logic::text(LogicText::tr("El historial de cambios no coincide con el esquema.")));
			return nodes[at.index];
		}

		static EdgeLocator locate(const GraphicalHypergraph& g, const HyperedgePtr& edge) {
			EdgeLocator at;
			for (const auto& s : edge->getSources()) at.sources.push_back(locate(g, s));
			for (const auto& t : edge->getTargets()) at.targets.push_back(locate(g, t));
			return at;
		}

		static HyperedgePtr resolve(const GraphicalHypergraph& g, const EdgeLocator& at) {
			std::vector<NodePtr> sources, targets;
			for (const auto& s : at.sources) sources.push_back(resolve(g, s));
			for (const auto& t : at.targets) targets.push_back(resolve(g, t));
			for (const auto& e : g.getAllHyperedges()) {
				if (e->isSegment()) continue;
				if (e->getSources().size() != sources.size() || e->getTargets().size() != targets.size()) continue;
				bool same = true;
				for (const auto& s : sources) same = same && e->containsSource(s);
				for (const auto& t : targets) same = same && e->containsTarget(t);
				if (same) return e;
			}
			throw std::logic_error(hypergraph_logic::text(LogicText::tr("El historial de cambios no coincide con el esquema.")));
		}

		// ── Line style of a connection ────────────────────────────────────────────
		//
		// Everything setHyperedgeContinuous and setConnectionEndUncertain can
		// change: the whole-line style and the doubted ends.
		struct LineStyle {
			std::vector<NodeLocator> uncertain_sources;
			std::vector<NodeLocator> uncertain_targets;
		};

		static LineStyle lineStyleOf(const GraphicalHypergraph& g, const Hyperedge& edge) {
			LineStyle style;
			for (const auto& s : edge.getSources())
				if (edge.isSourceUncertain(s.get())) style.uncertain_sources.push_back(locate(g, s));
			for (const auto& t : edge.getTargets())
				if (edge.isTargetUncertain(t.get())) style.uncertain_targets.push_back(locate(g, t));
			return style;
		}

		static void applyLineStyle(GraphicalHypergraph& g, const EdgeLocator& at, const LineStyle& style) {
			const HyperedgePtr edge = resolve(g, at);
			// Exactly the recorded marks: marking them one by one could let the
			// "only end on a side" rule add more than there were.
			std::vector<NodePtr> sources, targets;
			for (const auto& s : style.uncertain_sources) sources.push_back(resolve(g, s));
			for (const auto& t : style.uncertain_targets) targets.push_back(resolve(g, t));
			edge->setUncertainEnds(sources, targets);
			g.refreshUncertainPorts();
		}

		static LocalChange lineStyleChange(const EdgeLocator& at, const LineStyle& before, const LineStyle& after) {
			return {
				[at, before](GraphicalHypergraph& g) { applyLineStyle(g, at, before); },
				[at, after](GraphicalHypergraph& g) { applyLineStyle(g, at, after); } };
		}

		// ── History bookkeeping ───────────────────────────────────────────────────

		// Puts saved (the graph from before a failed edit) back as the live graph,
		// unless the edit failed before changing anything (most refusals are
		// checks made first): then the live graph stays, and with it every
		// pointer into it the caller holds. The failed graph is kept until the
		// next step (see rollbackCount). The state id does not change: the graph
		// is the one it was.
		template <typename Snapshot>
		void rollBackIfChanged(Snapshot&& saved) {
			if (sameGraphs(derived().graph(), liveOf(saved))) return;
			derived().rollBackTo(std::forward<Snapshot>(saved));
			++rollbacks_;
		}

		// Whether a and b hold the same diagram: the same text (boxes,
		// connections, layers, equivalences and layout; see toJSON) and the same
		// parent and child links, which the text leaves out. Anything that cannot
		// even be written counts as changed.
		template <typename Graph>
		static bool sameGraphs(const Graph& a, const Graph& b) {
			try {
				json ja, jb;
				a.toJSON(ja);
				b.toJSON(jb);
				if (ja != jb) return false;
				return links(a) == links(b);
			}
			catch (...) {
				return false;
			}
		}

		// Every box's parents and children (each sorted: a copy may list them in
		// another order), as positions in getAllNodes(); -1 is a box outside it.
		static std::vector<std::pair<std::vector<int>, std::vector<int>>> links(const GraphicalHypergraph& g) {
			const auto nodes = g.getAllNodes();
			std::unordered_map<const Node*, int> index;
			for (size_t i = 0; i < nodes.size(); ++i) index[nodes[i].get()] = static_cast<int>(i);
			auto positions = [&](const std::vector<NodePtr>& others) {
				std::vector<int> result;
				for (const auto& o : others) {
					const auto it = index.find(o.get());
					result.push_back(it == index.end() ? -1 : it->second);
				}
				std::sort(result.begin(), result.end());
				return result;
			};
			std::vector<std::pair<std::vector<int>, std::vector<int>>> result;
			for (const auto& n : nodes) result.push_back({ positions(n->getParents()), positions(n->getChildren()) });
			return result;
		}

		// The graph a snapshot holds, with its own type (the joint's toJSON
		// writes more than a plain graph's).
		static const GraphicalHypergraph& liveOf(const GraphicalHypergraph& snapshot) { return snapshot; }
		template <typename Graph>
		static const Graph& liveOf(const std::unique_ptr<Graph>& snapshot) { return *snapshot; }

		// Gives the editor a new state and puts entry on top of the undo stack.
		template <typename Entry>
		void push(Entry&& entry) {
			derived().rolled_back_.clear();
			entry.before = state_;
			state_ = ++last_state_;
			entry.after = state_;
			auto& past = derived().past_;
			past.push_back(std::move(entry));
			if (static_cast<int>(past.size()) > MAX_HISTORY)
				past.pop_front();
			derived().future_.clear();
			conform();
			notifyMutated();
		}

		// Undoes (or redoes) the step on top of from and moves it onto to. A
		// snapshot entry swaps places with the live graph, so it then holds the
		// state that redo (or undo) will bring back. If undoing a local change
		// fails, the step stays where it was.
		template <typename Stack>
		void step(Stack& from, Stack& to, bool undoing) {
			if (from.empty())
				throw std::logic_error(undoing ? hypergraph_logic::text(LogicText::tr("No hay nada que deshacer.")) : hypergraph_logic::text(LogicText::tr("No hay nada que rehacer.")));
			derived().rolled_back_.clear();
			auto& entry = from.back();
			if (auto* local = std::get_if<LocalChange>(&entry.change)) {
				GraphicalHypergraph& g = derived().graph();
				if (undoing) local->undo(g);
				else         local->redo(g);
			}
			else {
				auto& snapshot = std::get<0>(entry.change);
				auto current = derived().takeSnapshot();
				derived().installSnapshot(std::move(snapshot));
				snapshot = std::move(current);
			}
			state_ = undoing ? entry.before : entry.after;
			to.push_back(std::move(entry));
			from.pop_back();
			if (static_cast<int>(to.size()) > MAX_HISTORY)
				to.pop_front();
			conform();
			notifyMutated();
		}
		// The graph a history snapshot holds (the joint keeps its copies by pointer).
		static GraphicalHypergraph& graphOf(GraphicalHypergraph& graph) { return graph; }
		template <typename Graph>
		static GraphicalHypergraph& graphOf(std::unique_ptr<Graph>& graph) { return *graph; }

		// Safely downcast to the derived class. This is a common CRTP pattern that
		// allows the base class to call methods implemented in the derived class
		// without virtual dispatch.
		Derived& derived() { return static_cast<Derived&>(*this); }

		// Const overload — used by read-only methods (getId, getLayerCount, etc.).
		const Derived& derived() const { return static_cast<const Derived&>(*this); }

		// The callback function for notifying the project of unsaved mutations.
		std::function<void()> on_mutated_;
		std::function<void(GraphicalHypergraph&)> conformer_; // see setConformer

		// State ids (see isAtSavedState). 0 is the state the editor starts in.
		std::uint64_t state_ = 0;
		std::uint64_t saved_state_ = 0;
		std::uint64_t last_state_ = 0;
		std::uint64_t rollbacks_ = 0; // see rollbackCount
	};

} // namespace app_logic