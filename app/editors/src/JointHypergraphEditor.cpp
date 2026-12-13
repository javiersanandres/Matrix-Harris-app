#include "JointHypergraphEditor.h"

namespace app_logic {
	using namespace hypergraph_logic;

	// Each operation is one transaction (see HypergraphEditorBase::transact): if
	// it throws, the joint is put back exactly as it was.
	JointHypergraphEditor::JointHypergraphEditor(
		std::unique_ptr<JointGraphicalHypergraph> joint, InitialLayout layout)
		: joint_(std::move(joint))
	{
		if (!joint_)
			throw std::invalid_argument(
				"JointHypergraphEditor: supplied joint pointer is null.");
		if (layout == InitialLayout::Compute) joint_->computeLayout();
	}

	void JointHypergraphEditor::addHypergraph(GraphicalHypergraph& g, bool left) {
		// addHypergraph lays the joint out itself.
		transact([&] { joint_->addHypergraph(g, left); });
	}

	void JointHypergraphEditor::addHypergraph(GraphicalHypergraph& g, double click_x) {
		transact([&] { joint_->addHypergraph(g, click_x); }); // lays the joint out itself
	}

	void JointHypergraphEditor::removeHypergraph(const std::string& id) {
		transact([&] { joint_->removeHypergraph(id); });
	}

	void JointHypergraphEditor::moveHypergraph(const std::string& id, double click_x) {
		transact([&] { joint_->moveHypergraph(id, click_x); });
	}

	void JointHypergraphEditor::moveHypergraphToLayer(const std::string& id, int top_layer) {
		transact([&] { joint_->moveHypergraphToLayer(id, top_layer); });
	}

	void JointHypergraphEditor::moveHypergraph(const std::string& id, double click_x, int top_layer) {
		transact([&] { joint_->moveHypergraph(id, click_x, top_layer); });
	}

} // namespace app_logic