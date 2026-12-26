#include "Node.h"
#include "LayoutTypes.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include "Text.h"

namespace hypergraph_logic {

	// ============================================================================
	// Colour hex helpers
	// ============================================================================
	std::string colorToHex(const Color& c) {
		static const char* hex = "0123456789ABCDEF";
		std::string out = "#";
		for (uint8_t component : { c.r, c.g, c.b, c.a }) {
			out += hex[component >> 4];
			out += hex[component & 0x0F];
		}
		return out;
	}

	Color colorFromHex(const std::string& s) {
		if ((s.size() != 7 && s.size() != 9) || s[0] != '#')
			throw std::invalid_argument("invalid colour: " + s);
		auto nibble = [&](char ch) -> uint8_t {
			if (ch >= '0' && ch <= '9') return static_cast<uint8_t>(ch - '0');
			if (ch >= 'A' && ch <= 'F') return static_cast<uint8_t>(ch - 'A' + 10);
			if (ch >= 'a' && ch <= 'f') return static_cast<uint8_t>(ch - 'a' + 10);
			throw std::invalid_argument("invalid colour: " + s);
		};
		auto component = [&](size_t pos) -> uint8_t {
			return static_cast<uint8_t>((nibble(s[pos]) << 4) | nibble(s[pos + 1]));
		};
		Color c;
		c.r = component(1);
		c.g = component(3);
		c.b = component(5);
		c.a = s.size() == 9 ? component(7) : 255;
		return c;
	}

	// ============================================================================
	// Box size
	// ============================================================================
	namespace {
		const BoxSize& defaultBox(NodeShape shape, const BoxSizes* sizes) noexcept {
			static const BoxSizes BUILT_IN;
			const BoxSizes& s = sizes ? *sizes : BUILT_IN;
			switch (shape) {
			case NodeShape::Circle:  return s.circle;
			case NodeShape::Rhombus: return s.rhombus;
			default:                 return s.rectangle; // rounded rectangles too
			}
		}
	}

	double NodeAttributes::defaultWidth(NodeShape shape, const BoxSizes* sizes) noexcept {
		return defaultBox(shape, sizes).width;
	}

	double NodeAttributes::defaultHeight(NodeShape shape, const BoxSizes* sizes) noexcept {
		return defaultBox(shape, sizes).height;
	}

	double NodeAttributes::boxWidth(const BoxSizes* sizes) const noexcept {
		return std::clamp(width.value_or(defaultWidth(shape, sizes)), MIN_NODE_WIDTH, MAX_NODE_WIDTH);
	}

	double NodeAttributes::boxHeight(const BoxSizes* sizes) const noexcept {
		return std::clamp(height.value_or(defaultHeight(shape, sizes)), MIN_NODE_HEIGHT, MAX_NODE_HEIGHT);
	}

	double NodeAttributes::defaultAshes(NodeShape shape, const BoxSizes* sizes) noexcept {
		return defaultBox(shape, sizes).ashes;
	}

	double NodeAttributes::ashesShare(const BoxSizes* sizes) const noexcept {
		return std::clamp(ashes.value_or(defaultAshes(shape, sizes)), MIN_ASHES_SHARE, MAX_ASHES_SHARE);
	}

	// ============================================================================
	// Construction
	// ============================================================================
	Node::Node(NodeAttributes attributes)
		: attributes_(std::move(attributes))
		, layer_(0)
		, desired_layer_(-1) {
	}

	Node::Node(std::string name)
		: Node(NodeAttributes(std::move(name))) {
	}

	Node::Node(const char* name)
		: Node(NodeAttributes(name)) {
	}

	Node::Node()
		: attributes_(std::nullopt)
		, layer_(0)
		, desired_layer_(-1) {
	}

	bool Node::isDummy() const noexcept {
		return !attributes_.has_value();
	}

	// ============================================================================
	// Attributes
	// ============================================================================
	const NodeAttributes& Node::getAttributes() const noexcept {
		static const NodeAttributes dummy_attributes{};
		return attributes_ ? *attributes_ : dummy_attributes;
	}

	void Node::setAttributes(NodeAttributes attributes) {
		if (isDummy()) {
			throw std::logic_error(text(LogicText::tr("No se pueden asignar atributos a una caja auxiliar.")));
		}
		attributes_ = std::move(attributes);
	}

	const std::string& Node::getName() const noexcept {
		return getAttributes().name;
	}

	void Node::setName(const std::string& name) {
		if (isDummy()) {
			throw std::logic_error(text(LogicText::tr("No se puede renombrar una caja auxiliar.")));
		}
		attributes_->name = name;
	}

	NodeShape Node::getShape() const noexcept {
		return getAttributes().shape;
	}

	const Color& Node::getColour() const noexcept {
		return getAttributes().colour;
	}

	const Color& Node::getFontColour() const noexcept {
		return getAttributes().font_colour;
	}

	int Node::getFontSize() const noexcept {
		return getAttributes().font_size;
	}

	FireState Node::getFireState() const noexcept {
		return getAttributes().fire;
	}

	bool Node::isFire() const noexcept {
		return getAttributes().isFire();
	}

	bool Node::hasAshes() const noexcept {
		return getAttributes().hasAshes();
	}

	// ============================================================================
	// Geometry
	// ============================================================================
	double Node::getWidth() const noexcept {
		if (isDummy()) return DUMMY_NODE_WIDTH;
		return widthWith(*attributes_);
	}

	double Node::widthWith(const NodeAttributes& attributes) const noexcept {
		return std::max(attributes.boxWidth(box_sizes_.get()), lines_width_);
	}

	double Node::getHeight() const noexcept {
		if (isDummy()) return DUMMY_NODE_HEIGHT;
		return attributes_->boxHeight(box_sizes_.get());
	}

	double Node::getBoundaryHalfHeight(double dx) const noexcept {
		if (isDummy()) return 0.0;

		const double half_w = getWidth() / 2.0;
		const double half_h = getHeight() / 2.0;
		const double adx = std::min(std::abs(dx), half_w);

		switch (attributes_->shape) {
		case NodeShape::Circle:
			// Ellipse equation, which reduces to the circle for the square bounding box.
			return half_h * std::sqrt(std::max(0.0, 1.0 - (adx / half_w) * (adx / half_w)));
		case NodeShape::Rhombus:
			// Vertices at (±half_w, 0) and (0, ±half_h): the boundary is linear in |dx|.
			return half_h * (1.0 - adx / half_w);
		case NodeShape::RoundedRectangle: {
			// Flat in the middle, then a quarter circle in each corner.
			const double r = std::min({ ROUNDED_NODE_RADIUS, half_w, half_h });
			const double into_corner = adx - (half_w - r);
			if (into_corner <= 0.0) return half_h;
			return half_h - r + std::sqrt(std::max(0.0, r * r - into_corner * into_corner));
		}
		default:
			return half_h;
		}
	}

	int Node::getLayer() const noexcept {
		return layer_;
	}

	void Node::setLayer(int layer) noexcept {
		layer_ = layer;
	}

	int Node::getDesiredLayer() const noexcept {
		return desired_layer_;
	}

	void Node::setDesiredLayer(int desired_layer) noexcept {
		desired_layer_ = desired_layer;
	}

	// ============================================================================
	// Adjacency queries
	// ============================================================================

	std::vector<NodePtr> Node::getChildren() const {
		std::vector<NodePtr> result;
		result.reserve(children_.size());

		for (const auto& it : children_) {
			if (auto desc = it.lock()) {
				result.push_back(desc);
			}
		}

		return result;
	}

	std::vector<NodePtr> Node::getParents() const {
		std::vector<NodePtr> result;
		result.reserve(parents_.size());

		for (const auto& it : parents_) {
			if (auto asc = it.lock()) {
				result.push_back(asc);
			}
		}

		return result;
	}

	// Both walk the links once, with one set of the boxes already reached and a
	// stack instead of recursion: a box reached along several paths is not
	// walked again (each call used to keep its own set, so a "ladder" of
	// diamonds doubled the work with every layer), and a very deep graph
	// cannot overflow the call stack.
	namespace {
		template <typename Next>
		std::unordered_set<Node*> reachable(const Node& start, Next next) {
			std::unordered_set<Node*> result;
			std::vector<const Node*> stack{ &start };
			while (!stack.empty()) {
				const Node* current = stack.back();
				stack.pop_back();
				for (const auto& weak : next(*current)) {
					if (auto other = weak.lock()) {
						if (result.insert(other.get()).second) stack.push_back(other.get());
					}
				}
			}
			result.erase(const_cast<Node*>(&start)); // only on a cycle (a damaged graph)
			return result;
		}
	}

	std::unordered_set<Node*> Node::getAllAncestors() const {
		return reachable(*this, [](const Node& n) -> const auto& { return n.parents_; });
	}

	std::unordered_set<Node*> Node::getAllDescendants() const {
		return reachable(*this, [](const Node& n) -> const auto& { return n.children_; });
	}

	// ============================================================================
	// Mutation
	// ============================================================================

	void Node::addParent(const NodePtr& parent) {
		if (!parent) return;

		for (const auto& it : parents_) {
			auto asc = it.lock();
			if (asc && asc == parent) return;
		}

		parents_.push_back(parent);
	}

	void Node::addChild(const NodePtr& child) {
		if (!child) return;

		for (const auto& it : children_) {
			auto desc = it.lock();
			if (desc && desc == child) return;
		}

		children_.push_back(child);
	}

	bool Node::removeParent(const NodePtr& parent) {
		if (!parent) return false;

		auto it = std::remove_if(parents_.begin(), parents_.end(),
			[&parent](const WeakNodePtr& weak) {
				auto ptr = weak.lock();
				return !ptr || ptr == parent;
			});

		if (it == parents_.end()) return false;

		parents_.erase(it, parents_.end()); // Actually remove the parent and any expired weak pointers
		return true;
	}

	bool Node::removeChild(const NodePtr& child) {
		if (!child) return false;

		auto it = std::remove_if(children_.begin(), children_.end(),
			[&child](const WeakNodePtr& weak) {
				auto ptr = weak.lock();
				return !ptr || ptr == child;
			});

		if (it == children_.end()) return false;

		children_.erase(it, children_.end()); // Actually remove the child and any expired weak pointers
		return true;
	}

	// ============================================================================
	// Replace helper
	// ============================================================================
	static void replaceComponent(const NodePtr& oldNode, const std::vector<NodePtr>& newNodes, std::vector<WeakNodePtr>& connections) {
		if (!oldNode || newNodes.empty()) return;

		auto it = std::find_if(connections.begin(), connections.end(),
			[&oldNode](const WeakNodePtr& weak) {
				auto ptr = weak.lock();
				return ptr && ptr == oldNode;
			});

		if (it == connections.end()) return;

		size_t position = std::distance(connections.begin(), it);

		connections.erase(it); // Remove the old node (and any expired weak pointers)

		for (const auto& newNode : newNodes) {
			if (newNode) {
				connections.insert(connections.begin() + position, newNode);
				position++;
			}
		}
	}

	// Note: For rewiring purposes, it is actually pretty important that none of 
	// these methods remove the bidirectional connection from the other side, since
	// the graph will take care of that when necessary, and it is easier to manage 
	// the connections if they are not removed in the middle of the rewiring process.
	void Node::replaceChild(const NodePtr& oldChild, const NodePtr& newChild) {
		replaceChild(oldChild, std::vector<NodePtr>{newChild});
	}

	void Node::replaceChild(const NodePtr& oldChild, const std::vector<NodePtr>& newChildren) {
		std::vector<NodePtr> validNewChildren;
		for (const auto& newChild : newChildren) {
			if (!newChild) continue;
			// Check if newChild is already in children_ (avoid duplicates)
			auto it = std::find_if(children_.begin(), children_.end(),
				[&newChild](const WeakNodePtr& weak) {
					auto ptr = weak.lock();
					return ptr && ptr == newChild;
				});
			if (it != children_.end()) continue;

			validNewChildren.push_back(newChild);
		}

		replaceComponent(oldChild, validNewChildren, children_);
	}

	void Node::replaceParent(const NodePtr& oldParent, const NodePtr& newParent) {
		if (!newParent) return;
		// Check if newParent is already in parents_ (avoid duplicates)
		auto it = std::find_if(parents_.begin(), parents_.end(),
			[&newParent](const WeakNodePtr& weak) {
				auto ptr = weak.lock();
				return ptr && ptr == newParent;
			});
		if (it != parents_.end()) return; // Already exists, don't replace

		replaceComponent(oldParent, std::vector<NodePtr>{newParent}, parents_);
	}
}