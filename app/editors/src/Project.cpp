#include "Project.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <algorithm>
#include <climits>
#include <cstdint>
#include <random>
#include <optional>
#include <sstream>
#include <utility>
#include <unordered_set>
#include "Text.h"

using json = nlohmann::json;

namespace app_logic {

	using namespace hypergraph_logic;

	namespace {
		// A path for a message, in UTF-8 whatever characters it has
		// (path::string() converts to the ANSI code page, and throws on a name
		// it cannot hold, such as one in Greek on a Spanish Windows).
		std::string pathText(const std::filesystem::path& path) {
			const std::u8string text = path.u8string();
			return std::string(text.begin(), text.end());
		}

		// A file's content in one number (64-bit FNV-1a), to tell later whether
		// it is still the same. Line endings do not count: a program that keeps
		// folders in step may change them, and nothing in the project does.
		std::uint64_t contentMark(const std::string& text) {
			std::uint64_t mark = 14695981039346656037ull;
			for (const char c : text) {
				if (c == '\r') continue;
				mark = (mark ^ static_cast<unsigned char>(c)) * 1099511628211ull;
			}
			return mark;
		}

		// The content of a file, or nothing if it cannot be read.
		std::optional<std::string> contentOf(const std::filesystem::path& path) {
			std::ifstream in(path, std::ios::in | std::ios::binary);
			if (!in.is_open()) return std::nullopt;
			std::ostringstream text;
			text << in.rdbuf();
			if (in.bad()) return std::nullopt;
			return std::move(text).str();
		}

		// The project file at path, parsed. Throws std::runtime_error, with a
		// message for the user, if it cannot be read or is not JSON. `mark`, if
		// given, gets the contentMark of what was read.
		json readProjectFile(const std::filesystem::path& path, std::uint64_t* mark = nullptr) {
			std::optional<std::string> content = contentOf(path);
			if (!content)
				throw std::runtime_error(hypergraph_logic::text(LogicText::tr("No se puede abrir el archivo: %1"), pathText(path)));
			if (mark) *mark = contentMark(*content);
			std::istringstream in(*std::move(content));
			json j;
			try { in >> j; }
			catch (const json::parse_error& e) {
				throw std::runtime_error(hypergraph_logic::text(LogicText::tr("El archivo del proyecto está dañado: %1"), e.what()));
			}
			return j;
		}

		// The index of the diagram the file says was active, if it is a whole number
		// int can hold (get<int> of any other number is undefined). Throws, as a
		// damaged file, if it is not a number at all.
		std::optional<int> activeIndexOf(const json& j) {
			const json& v = j.at("active_index");
			if (!v.is_number())
				throw std::runtime_error(hypergraph_logic::text(LogicText::tr("El archivo del proyecto está dañado: %1"), "active_index"));
			if (!v.is_number_integer()) return std::nullopt;
			if (v.is_number_unsigned()) {
				const auto u = v.get<std::uint64_t>();
				return u <= static_cast<std::uint64_t>(INT_MAX) ? std::optional<int>(static_cast<int>(u)) : std::nullopt;
			}
			const auto s = v.get<std::int64_t>();
			return (s >= INT_MIN && s <= INT_MAX) ? std::optional<int>(static_cast<int>(s)) : std::nullopt;
		}

		// Each diagram needs an id of its own: the joint knows its diagrams by it.
		// Ids used to come from a counter that started again every session, so a
		// file can hold two diagrams with the same id (and a file copied by hand
		// too). The first keeps it, with its place in the joint; any other gets a
		// new one, as a copy of a diagram does.
		void giveOwnId(std::unordered_set<std::string>& ids, hypergraph_logic::GraphicalHypergraph& g) {
			if (!ids.insert(g.getId()).second) {
				g = g.duplicate();
				ids.insert(g.getId());
			}
		}
	}

	// ============================================================================
	// Construction
	// ============================================================================

	Project::Project(const std::string& name, const ProjectSettings& settings)
		: name_(name)
		, active_index_(0)
		, unsaved_changes_(false)
		, settings_(std::make_shared<ProjectSettings>(settings.clamped()))
	{
		// Create the joint editor first (it owns the singleton).
		joint_editor_ = std::make_unique<JointHypergraphEditor>(
			JointGraphicalHypergraph::create(name + "_joint"));
		follow(*joint_editor_);

		// Create one initial empty diagram.
		addDiagram();

		// A brand-new project with one empty diagram is clean, with nothing to undo.
		forgetHistory();
	}

	// ============================================================================
	// Diagram management
	// ============================================================================

	int Project::addDiagram() {
		std::string diagram_name(hypergraph_logic::text(LogicText::tr("Esquema nuevo")));
		// unique_ptr: push_back never invalidates existing pointed-to objects,
		// only the pointers stored inside the vector itself — which we never
		// hold across a push_back.
		editors_.push_back(
			std::make_unique<HypergraphEditor>(GraphicalHypergraph(diagram_name)));
		follow(*editors_.back());
		active_index_ = static_cast<int>(editors_.size()) - 1;
		ProjectStep step{ ProjectStep::Kind::AddDiagram, LogicText::tr("añadir «%1»") };
		step.index = active_index_;
		record(std::move(step));
		return active_index_;
	}

	int Project::duplicateDiagram(int index) {
		if (index < 0 || index >= static_cast<int>(editors_.size()))
			throw std::out_of_range("Project::duplicateDiagram: index out of bounds.");

		const std::string& original = editors_[index]->getName();
		auto taken = [this](const std::string& name) {
			return std::any_of(editors_.begin(), editors_.end(),
				[&](const auto& e) { return e->getName() == name; });
		};
		std::string name = hypergraph_logic::text(LogicText::tr("%1 (copia)"), original);
		for (int n = 2; taken(name); ++n) name = hypergraph_logic::text(LogicText::tr("%1 (copia %2)"), original, n);

		GraphicalHypergraph copy = editors_[index]->getGraph().duplicate();
		copy.setName(name);
		editors_.push_back(std::make_unique<HypergraphEditor>(std::move(copy), InitialLayout::Keep));
		follow(*editors_.back());
		active_index_ = static_cast<int>(editors_.size()) - 1;
		ProjectStep step{ ProjectStep::Kind::AddDiagram, LogicText::tr("duplicar «%1»") };
		step.index = active_index_;
		record(std::move(step));
		return active_index_;
	}

	void Project::removeDiagram(int index) {
		if (index < 0 || index >= static_cast<int>(editors_.size()))
			throw std::out_of_range("Project::removeDiagram: index out of bounds.");

		ProjectStep step{ ProjectStep::Kind::RemoveDiagram, LogicText::tr("eliminar «%1»") };
		step.index = index;
		step.held = takeEditor(index);
		record(std::move(step));
	}

	// ============================================================================
	// Project history
	// ============================================================================

	void Project::insertEditor(int index, std::unique_ptr<HypergraphEditor> editor) {
		editors_.insert(editors_.begin() + index, std::move(editor));
		follow(*editors_[index]); // the settings may have changed while it was out
		active_index_ = index;
	}

	std::unique_ptr<HypergraphEditor> Project::takeEditor(int index) {
		std::unique_ptr<HypergraphEditor> editor = std::move(editors_[index]);
		editors_.erase(editors_.begin() + index);

		// Adjust active index.
		if (editors_.empty()) {
			active_index_ = -1;  // only the joint remains
		}
		else if (active_index_ >= static_cast<int>(editors_.size())) {
			active_index_ = static_cast<int>(editors_.size()) - 1;
		}
		else if (active_index_ > index) {
			--active_index_;
		}
		return editor;
	}

	void Project::record(ProjectStep step) {
		step.id = next_step_++;
		future_.clear();
		past_.push_back(std::move(step));
		if (static_cast<int>(past_.size()) > HypergraphEditor::MAX_HISTORY) {
			floor_step_ = past_.front().id;
			past_.pop_front();
		}
	}

	void Project::forgetHistory() {
		past_.clear();
		future_.clear();
		floor_step_ = 0;
		saved_step_ = 0;
		unsaved_changes_ = false;
	}

	void Project::undoProjectChange() {
		if (past_.empty()) return;
		ProjectStep step = std::move(past_.back());
		past_.pop_back();
		undo(step);
		future_.push_back(std::move(step));
	}

	void Project::redoProjectChange() {
		if (future_.empty()) return;
		ProjectStep step = std::move(future_.back());
		future_.pop_back();
		redo(step);
		past_.push_back(std::move(step));
	}

	void Project::undo(ProjectStep& step) {
		switch (step.kind) {
		case ProjectStep::Kind::AddDiagram:
			step.held = takeEditor(step.index);
			if (!editors_.empty()) active_index_ = std::min(step.index, static_cast<int>(editors_.size()) - 1);
			break;
		case ProjectStep::Kind::RemoveDiagram:
			insertEditor(step.index, std::move(step.held));
			break;
		case ProjectStep::Kind::Settings: {
			const BoxSizes old_sizes = step.before.layout.box_sizes;
			const BoxSizes new_sizes = step.after.layout.box_sizes;
			if (step.existing == ExistingBoxes::KeepTheirSize && old_sizes != new_sizes) {
				// The sizes (and a Hogar's ashes) the change gave as their own to the
				// boxes using an old default go: with that default back, they follow it again.
				auto follow_again = [old_sizes, new_sizes](GraphicalHypergraph& g) {
					for (const auto& node : g.getAllNodes()) {
						if (node->isDummy()) continue;
						NodeAttributes a = node->getAttributes();
						const double old_w = NodeAttributes::defaultWidth(a.shape, &old_sizes);
						const double old_h = NodeAttributes::defaultHeight(a.shape, &old_sizes);
						const double old_ashes = NodeAttributes::defaultAshes(a.shape, &old_sizes);
						if (a.width && *a.width == old_w && old_w != NodeAttributes::defaultWidth(a.shape, &new_sizes))
							a.width.reset();
						if (a.height && *a.height == old_h && old_h != NodeAttributes::defaultHeight(a.shape, &new_sizes))
							a.height.reset();
						if (a.hasAshes() && a.ashes && *a.ashes == old_ashes
							&& old_ashes != NodeAttributes::defaultAshes(a.shape, &new_sizes))
							a.ashes.reset();
						if (a != node->getAttributes()) node->setAttributes(a);
					}
				};
				for (const auto& editor : editors_) editor->applyEverywhere(follow_again);
				joint_editor_->applyEverywhere(follow_again);
			}
			applySettings(step.before, ExistingBoxes::TakeNewSize);
			break;
		}
		}
	}

	void Project::redo(ProjectStep& step) {
		switch (step.kind) {
		case ProjectStep::Kind::AddDiagram:
			insertEditor(step.index, std::move(step.held));
			break;
		case ProjectStep::Kind::RemoveDiagram:
			step.held = takeEditor(step.index);
			break;
		case ProjectStep::Kind::Settings:
			applySettings(step.after, step.existing);
			break;
		}
	}

	std::string Project::label(const ProjectStep& step, bool undone) const {
		if (step.kind == ProjectStep::Kind::Settings) return hypergraph_logic::text(LogicText::tr("cambiar los ajustes del proyecto"));
		// The diagram as it is called now: in the project, or held by the step.
		const bool in_project = (step.kind == ProjectStep::Kind::AddDiagram) != undone;
		const HypergraphEditor* editor = in_project ? editors_[step.index].get() : step.held.get();
		return hypergraph_logic::text(step.verb.c_str(),
			hypergraph_logic::shownName(editor ? editor->getName() : std::string()));
	}

	std::string Project::projectUndoLabel() const {
		return past_.empty() ? std::string() : label(past_.back(), false);
	}

	std::string Project::projectRedoLabel() const {
		return future_.empty() ? std::string() : label(future_.back(), true);
	}

	void Project::syncJointNames() {
		for (const auto& editor : editors_)
			joint_editor_->renameIncorporated(editor->getId(), editor->getName());
	}

	int Project::getDiagramCount() const {
		return static_cast<int>(editors_.size());
	}

	const std::string& Project::getDiagramName(int index) const {
		if (index < 0 || index >= static_cast<int>(editors_.size()))
			throw std::out_of_range("Project::getDiagramName: index out of bounds.");
		return editors_[index]->getName();
	}

	// ============================================================================
	// Active diagram management
	// ============================================================================

	void Project::setActive(int index) {
		if (index != -1 &&
			(index < 0 || index >= static_cast<int>(editors_.size())))
			throw std::out_of_range("Project::setActive: index out of bounds.");
		active_index_ = index;
	}

	int Project::getActiveIndex() const {
		return active_index_;
	}

	bool Project::isJointActive() const {
		return active_index_ == -1;
	}

	// ============================================================================
	// Editor access
	// ============================================================================

	HypergraphEditor& Project::getActiveEditor() {
		if (active_index_ == -1)
			throw std::logic_error(
				"Project::getActiveEditor: joint is active, call getJointEditor().");
		return *editors_[active_index_];
	}

	const HypergraphEditor& Project::getActiveEditor() const {
		if (active_index_ == -1)
			throw std::logic_error(
				"Project::getActiveEditor: joint is active, call getJointEditor().");
		return *editors_[active_index_];
	}

	HypergraphEditor& Project::getEditor(int index) {
		if (index < 0 || index >= static_cast<int>(editors_.size()))
			throw std::out_of_range("Project::getEditor: index out of bounds.");
		return *editors_[index];
	}

	const HypergraphEditor& Project::getEditor(int index) const {
		if (index < 0 || index >= static_cast<int>(editors_.size()))
			throw std::out_of_range("Project::getEditor: index out of bounds.");
		return *editors_[index];
	}

	JointHypergraphEditor& Project::getJointEditor() {
		return *joint_editor_;
	}

	const JointHypergraphEditor& Project::getJointEditor() const {
		return *joint_editor_;
	}

	// ============================================================================
	// Project metadata
	// ============================================================================

	const std::string& Project::getName() const {
		return name_;
	}

	void Project::setName(const std::string& name) {
		name_ = name;
	}

	const std::filesystem::path& Project::getFilePath() const {
		return file_path_;
	}

	void Project::detachFromFile() {
		file_path_.clear();
		file_mark_.reset();
	}

	bool Project::fileChangedElsewhere() const {
		if (file_path_.empty() || !file_mark_) return false;
		const std::optional<std::string> content = contentOf(file_path_);
		return content && contentMark(*content) != *file_mark_;
	}

	bool Project::hasUnsavedChanges() const {
		if (unsaved_changes_ || currentStep() != saved_step_) return true;
		for (const auto& editor : editors_)
			if (!editor->isAtSavedState()) return true;
		return !joint_editor_->isAtSavedState();
	}

	void Project::addRecentColour(const Color& colour) {
		if (!recent_colours_.empty() && recent_colours_.front() == colour) return;

		recent_colours_.erase(
			std::remove(recent_colours_.begin(), recent_colours_.end(), colour),
			recent_colours_.end());
		recent_colours_.insert(recent_colours_.begin(), colour);
		if (static_cast<int>(recent_colours_.size()) > MAX_RECENT_COLOURS)
			recent_colours_.resize(MAX_RECENT_COLOURS);
	}

	// ============================================================================
	// Settings
	// ============================================================================

	void Project::setSettings(const ProjectSettings& settings, ExistingBoxes existing) {
		const ProjectSettings clamped = settings.clamped();
		if (clamped == *settings_) return;
		ProjectStep step{ ProjectStep::Kind::Settings };
		step.before = *settings_;
		step.after = clamped;
		step.existing = existing;
		applySettings(clamped, existing);
		record(std::move(step));
	}

	void Project::applySettings(const ProjectSettings& clamped, ExistingBoxes existing) {
		const BoxSizes before = settings_->layout.box_sizes;
		const BoxSizes after = clamped.layout.box_sizes;
		if (existing == ExistingBoxes::KeepTheirSize && before != after) {
			// The boxes using a default that changes keep its old value, as their own:
			// sizes, and the ashes of the boxes that are a Hogar.
			auto keep = [before, after](GraphicalHypergraph& g) {
				for (const auto& node : g.getAllNodes()) {
					if (node->isDummy()) continue;
					NodeAttributes a = node->getAttributes();
					const double old_w = NodeAttributes::defaultWidth(a.shape, &before);
					const double old_h = NodeAttributes::defaultHeight(a.shape, &before);
					const double old_ashes = NodeAttributes::defaultAshes(a.shape, &before);
					if (!a.width && old_w != NodeAttributes::defaultWidth(a.shape, &after))   a.width = old_w;
					if (!a.height && old_h != NodeAttributes::defaultHeight(a.shape, &after)) a.height = old_h;
					if (a.hasAshes() && !a.ashes && old_ashes != NodeAttributes::defaultAshes(a.shape, &after))
						a.ashes = old_ashes;
					if (a != node->getAttributes()) node->setAttributes(a);
				}
			};
			for (const auto& editor : editors_) editor->applyEverywhere(keep);
			joint_editor_->applyEverywhere(keep);
		}

		*settings_ = clamped;
		conformAll();
	}

	bool Project::usesDefaultSizesChangedBy(const BoxSizes& sizes) const {
		const BoxSizes& now = settings_->layout.box_sizes;
		auto uses = [&](const GraphicalHypergraph& g) {
			for (const auto& node : g.getAllNodes()) {
				if (node->isDummy()) continue;
				const NodeAttributes& a = node->getAttributes();
				if (!a.width && NodeAttributes::defaultWidth(a.shape, &now) != NodeAttributes::defaultWidth(a.shape, &sizes))
					return true;
				if (!a.height && NodeAttributes::defaultHeight(a.shape, &now) != NodeAttributes::defaultHeight(a.shape, &sizes))
					return true;
				if (a.hasAshes() && !a.ashes
					&& NodeAttributes::defaultAshes(a.shape, &now) != NodeAttributes::defaultAshes(a.shape, &sizes))
					return true;
			}
			return false;
		};
		for (const auto& editor : editors_)
			if (uses(editor->getGraph())) return true;
		return uses(joint_editor_->getGraph());
	}

	void Project::setDefaultColour(const Color& colour) {
		ProjectSettings s = *settings_;
		s.colour = colour;
		setSettings(s);
	}

	void Project::setDefaultFontColour(const Color& colour) {
		ProjectSettings s = *settings_;
		s.font_colour = colour;
		setSettings(s);
	}

	void Project::setDefaultFontSize(int size) {
		ProjectSettings s = *settings_;
		s.font_size = size;
		setSettings(s);
	}

	NodeAttributes Project::newNodeAttributes(const std::string& name) const {
		NodeAttributes a(name);
		a.colour = settings_->colour;
		a.font_colour = settings_->font_colour;
		a.font_size = settings_->font_size;
		a.shape = settings_->shape;
		return a;
	}

	void Project::conform(GraphicalHypergraph& graph, const ProjectSettings& settings) {
		// Redraws only if they differ (and keeps the order of boxes and bars).
		graph.setLayoutSettings(settings.layout);
	}

	template <typename Editor>
	void Project::follow(Editor& editor) {
		editor.setConformer([settings = settings_](GraphicalHypergraph& g) { conform(g, *settings); });
		editor.conform();
	}

	void Project::conformAll() {
		for (const auto& editor : editors_) editor->conform();
		joint_editor_->conform();
	}

	// ============================================================================
	// save
	// ============================================================================

	void Project::save(const std::filesystem::path& path) {
		json j;
		j["name"] = name_;
		j["active_index"] = active_index_;

		// Serialize each diagram directly into the project JSON — no temp files.
		json diagrams = json::array();
		for (const auto& editor : editors_) {
			json dj;
			editor->toJSON(dj);
			diagrams.push_back(std::move(dj));
		}
		j["diagrams"] = std::move(diagrams);

		// Serialize the joint directly, including its incorporated_ids_.
		json jj;
		joint_editor_->toJSON(jj);
		j["joint"] = std::move(jj);

		json colours = json::array();
		for (const auto& c : recent_colours_)
			colours.push_back(colorToHex(c));
		j["recent_colours"] = std::move(colours);
		settings_->toJSON(j);

		// The text first: nothing is written unless all of it is ready. A name
		// that is not valid UTF-8 (only possible through the library's API) is
		// written with U+FFFD in place of its bad bytes rather than failing.
		const std::string text = j.dump(2, ' ', false, json::error_handler_t::replace);

		// Written beside the file, then put in its place (std::filesystem::rename
		// replaces the old file in one step): a failure on the way leaves the
		// previous file untouched.
		// Its name is this save's own: two windows saving the same project at
		// once must not write into one temporary file, nor remove each other's,
		// and a file the user named "<project>.tmp" is left alone. And it is
		// short: in any folder Windows can make (247 characters) it is within
		// the 259 a path may have, so whatever file can be opened can be saved.
		std::filesystem::path temporary = path;
		{
			static constexpr char CHARACTERS[] = "0123456789abcdefghijklmnopqrstuvwxyz";
			std::random_device device;
			std::uniform_int_distribution<int> any(0, 35);
			std::string name = "~";
			for (int i = 0; i < 6; ++i) name += CHARACTERS[any(device)];
			temporary.replace_filename(name + ".tmp");
		}
		auto fail = [&] {
			std::error_code ignored;
			std::filesystem::remove(temporary, ignored);
			throw std::runtime_error(
				hypergraph_logic::text(LogicText::tr("No se puede abrir el archivo: %1"), pathText(path)));
		};
		// The rename would replace even a file marked read-only, which writing to
		// it never did: such a file is the user's way of keeping it as it is.
		{
			std::error_code ec;
			const auto status = std::filesystem::status(path, ec);
			if (!ec && std::filesystem::exists(status)
				&& (status.permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none)
				fail();
		}
		{
			std::ofstream out(temporary, std::ios::out | std::ios::trunc);
			if (!out.is_open()) fail();
			out << text;
			out.flush();
			if (!out) { out.close(); fail(); }
		}
		std::error_code renamed;
		std::filesystem::rename(temporary, path, renamed);
		if (renamed) fail();

		file_path_ = path;
		file_mark_ = contentMark(text);
		unsaved_changes_ = false;
		saved_step_ = currentStep();
		for (const auto& editor : editors_) editor->markSaved();
		joint_editor_->markSaved();
	}

	void Project::save() {
		if (file_path_.empty())
			throw std::logic_error(
				"Project::save: no file path set. Use save(path) first.");
		save(file_path_);
	}

	// ============================================================================
	// load
	// ============================================================================

	void Project::check(const std::filesystem::path& path) {
		const json j = readProjectFile(path);
		j.at("name").get<std::string>();
		const ProjectSettings settings = ProjectSettings::fromJSON(j);
		// GraphicalHypergraph::fromJSON refuses a graph that is not well formed;
		// the joint is checked with its own fields too, without making one (its
		// fromJSON would need the joint slot, which the open project holds).
		for (const auto& dj : j.at("diagrams")) GraphicalHypergraph::fromJSON(dj, settings.layout);
		JointGraphicalHypergraph::checkJSON(j.at("joint"), settings.layout);
		if (j.contains("recent_colours")) {
			for (const auto& c : j.at("recent_colours")) {
				try { colorFromHex(c.get<std::string>()); }
				catch (const std::invalid_argument& e) {
					throw std::runtime_error(hypergraph_logic::text(LogicText::tr("El archivo del proyecto está dañado: %1"), e.what()));
				}
			}
		}
		activeIndexOf(j);
	}

	std::unique_ptr<Project> Project::load(const std::filesystem::path& path) {
		std::uint64_t mark = 0;
		const json j = readProjectFile(path, &mark);

		auto p = std::make_unique<Project>(j.at("name").get<std::string>());
		p->editors_.clear();

		// First the settings: the diagrams are made to match them as they are read.
		// Projects saved before a setting existed keep its usual value.
		*p->settings_ = ProjectSettings::fromJSON(j);

		// The file carries the full layout of every diagram: open them as they
		// were saved, without laying them out again.
		// (A graph saved with no layout at all, which fromJSON accepts, is laid
		// out: the editors draw what they are given.)
		auto initialLayout = [](const GraphicalHypergraph& g) {
			return g.getLayerLayout().empty() && !g.getAllNodes().empty() ? InitialLayout::Compute : InitialLayout::Keep;
		};
		std::unordered_set<std::string> ids;
		for (const auto& dj : j.at("diagrams")) {
			// With the project's settings: a layout drawn with them is kept, and
			// following the project (follow) does not lay it out again.
			auto gh = GraphicalHypergraph::fromJSON(dj, p->settings_->layout);
			giveOwnId(ids, gh);
			const InitialLayout layout = initialLayout(gh);
			p->editors_.emplace_back(std::make_unique<HypergraphEditor>(std::move(gh), layout));
			p->follow(*p->editors_.back());
		}

		p->joint_editor_.reset();
		auto joint = JointGraphicalHypergraph::fromJSON(j.at("joint"), p->settings_->layout);
		const InitialLayout joint_layout = initialLayout(*joint);
		p->joint_editor_ = std::make_unique<JointHypergraphEditor>(std::move(joint), joint_layout);
		p->follow(*p->joint_editor_);
		p->syncJointNames(); // files saved before the joint followed renames

		// Projects saved before recent colours existed simply start with none.
		// The app keeps MAX_RECENT_COLOURS, each once; a file edited elsewhere may
		// list more, which would all be drawn as swatches: only the first are kept.
		if (j.contains("recent_colours")) {
			for (const auto& c : j.at("recent_colours")) {
				try {
					const Color colour = colorFromHex(c.get<std::string>());
					if (static_cast<int>(p->recent_colours_.size()) < MAX_RECENT_COLOURS
						&& std::find(p->recent_colours_.begin(), p->recent_colours_.end(), colour) == p->recent_colours_.end())
						p->recent_colours_.push_back(colour);
				}
				catch (const std::invalid_argument& e) {
					throw std::runtime_error(hypergraph_logic::text(LogicText::tr("El archivo del proyecto está dañado: %1"), e.what()));
				}
			}
		}

		// -1 is the joint; a damaged file may hold anything else, which would
		// later index outside the diagrams.
		const std::optional<int> active = activeIndexOf(j);
		const int diagrams = static_cast<int>(p->editors_.size());
		p->active_index_ = (active && *active >= -1 && *active < diagrams) ? *active : (diagrams > 0 ? 0 : -1);
		p->file_path_ = path;
		p->file_mark_ = mark;
		p->forgetHistory();

		return p;
	}

} // namespace app_logic