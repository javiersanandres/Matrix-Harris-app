#include "HypergraphEditor.h"

namespace app_logic {
	using namespace hypergraph_logic;

	HypergraphEditor::HypergraphEditor(GraphicalHypergraph&& graph, InitialLayout layout)
		: graph_(std::move(graph))
	{
		if (layout == InitialLayout::Compute) graph_.computeLayout();
	}

	// Each operation is one transaction (see HypergraphEditorBase::transact): if
	// it throws, the diagram is put back exactly as it was and nothing reaches
	// the history. The boxes and connections they are given are checked first
	// (requireBox, requireConnection).
	NodePtr HypergraphEditor::createNode(
		const NodeAttributes& attributes, int layer, int layer_position, const NodePtr& parent)
	{
		if (parent) requireBox(parent); // a box with no parent is created without one
		return transact([&] {
			std::set<int> mip_layers;
			NodePtr result = graph_.createNode(attributes, layer, layer_position, parent, &mip_layers);
			graph_.computeLayout(mip_layers, SolveBudget::quick());
			return result;
		});
	}

	NodePtr HypergraphEditor::createParent(
		const NodeAttributes& attributes, const NodePtr& child)
	{
		requireBox(child);
		return transact([&] {
			std::set<int> mip_layers;
			NodePtr result = graph_.createParent(attributes, child, &mip_layers);
			graph_.computeLayout(mip_layers, SolveBudget::quick());
			return result;
		});
	}

	NodePtr HypergraphEditor::createNodeInEdge(
		const NodeAttributes& attributes, const HyperedgePtr& edge)
	{
		const HyperedgePtr origin = requireConnection(edge);
		return transact([&] {
			NodePtr result;
			std::set<int> mip_layers;
			result = graph_.createNodeInEdge(attributes, origin, &mip_layers);
			graph_.computeLayout(mip_layers, SolveBudget::quick());
			return result;
		});
	}

	NodePtr HypergraphEditor::createNodeNextTo(
		const NodeAttributes& attributes, const NodePtr& node, bool left)
	{
		requireBox(node);
		return transact([&] {
			NodePtr result;
			result = graph_.createNodeNextTo(attributes, node, left);
			graph_.computeLayout({}, SolveBudget::quick());
			return result;
		});
	}

	NodePtr HypergraphEditor::createSource(
		const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge)
	{
		const HyperedgePtr origin = requireConnection(edge);
		return transact([&] {
			NodePtr result;
			std::set<int> mip_layers;
			result = graph_.createSource(attributes, layer_position, origin, &mip_layers);
			graph_.computeLayout(mip_layers, SolveBudget::quick());
			return result;
		});
	}

	NodePtr HypergraphEditor::createTarget(
		const NodeAttributes& attributes, int layer_position, const HyperedgePtr& edge)
	{
		const HyperedgePtr origin = requireConnection(edge);
		return transact([&] {
			NodePtr result;
			std::set<int> mip_layers;
			result = graph_.createTarget(attributes, layer_position, origin, &mip_layers);
			graph_.computeLayout(mip_layers, SolveBudget::quick());
			return result;
		});
	}

	std::vector<NodePtr> HypergraphEditor::paste(GraphicalHypergraph&& piece, double click_x, int top_layer) {
		return transact([&] { return graph_.paste(std::move(piece), click_x, top_layer); });
	}

} // namespace app_logic