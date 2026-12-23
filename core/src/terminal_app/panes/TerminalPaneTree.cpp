#include "terminal_app/panes/TerminalPaneTree.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace faifocode {

namespace {

constexpr int formatVersion = 1;
// Damaged data must not nest without end, nor squeeze a pane to nothing.
constexpr int maximumDepth = TerminalPaneTree::maximumPanes;
constexpr double minimumShare = 0.01;

int extent(const QRect& rect, const Qt::Orientation orientation) {
    return orientation == Qt::Horizontal ? rect.width() : rect.height();
}

int start(const QRect& rect, const Qt::Orientation orientation) {
    return orientation == Qt::Horizontal ? rect.x() : rect.y();
}

// The part of `rect` from `from`, `length` long, along `orientation`.
QRect slice(const QRect& rect, const Qt::Orientation orientation, const int from,
            const int length) {
    return orientation == Qt::Horizontal ? QRect(from, rect.y(), length, rect.height())
                                         : QRect(rect.x(), from, rect.width(), length);
}

} // namespace

template <typename AnyNode> AnyNode* TerminalPaneTree::find(AnyNode& node, const int id) {
    if (node.id == id)
        return &node;
    for (auto& child : node.children) {
        if (AnyNode* found = find<AnyNode>(child, id); found != nullptr)
            return found;
    }
    return nullptr;
}

TerminalPaneTree::TerminalPaneTree(const TerminalPaneSpec& spec) { root_.spec = spec; }

QList<int> TerminalPaneTree::panes() const {
    QList<int> found;
    collectPanes(root_, found);
    return found;
}

bool TerminalPaneTree::contains(const int pane) const { return findPane(pane) != nullptr; }

TerminalPaneSpec TerminalPaneTree::spec(const int pane) const {
    const Node* node = findPane(pane);
    return node == nullptr ? TerminalPaneSpec{} : node->spec;
}

void TerminalPaneTree::setSpec(const int pane, const TerminalPaneSpec& spec) {
    if (contains(pane))
        find(root_, pane)->spec = spec;
}

void TerminalPaneTree::setFocusedPane(const int pane) {
    if (pane == focused_ || !contains(pane))
        return;
    focused_ = pane;
    zoomed_ = false;
}

void TerminalPaneTree::setZoomed(const bool zoomed) { zoomed_ = zoomed && !root_.children.empty(); }

int TerminalPaneTree::split(const int pane, const Qt::Orientation orientation) {
    if (!contains(pane) || panes().size() >= maximumPanes)
        return noPane;
    Node* node = find(root_, pane);
    Node added;
    added.id = nextId_++;
    added.spec = node->spec;

    if (Node* parent = parentOf(root_, pane);
        parent != nullptr && parent->orientation == orientation) {
        node->share /= 2;
        added.share = node->share;
        const auto position = std::find_if(parent->children.begin(), parent->children.end(),
                                           [pane](const Node& child) { return child.id == pane; });
        focused_ = added.id;
        parent->children.insert(position + 1, std::move(added));
    } else {
        Node original = std::move(*node);
        Node divided;
        divided.id = nextId_++;
        divided.share = original.share;
        divided.orientation = orientation;
        original.share = added.share = 0.5;
        focused_ = added.id;
        divided.children.push_back(std::move(original));
        divided.children.push_back(std::move(added));
        *node = std::move(divided);
    }
    zoomed_ = false;
    return focused_;
}

bool TerminalPaneTree::remove(const int pane) {
    Node* parent = contains(pane) ? parentOf(root_, pane) : nullptr;
    if (parent == nullptr)
        return false;
    auto& children = parent->children;
    const auto position = std::find_if(children.begin(), children.end(),
                                       [pane](const Node& child) { return child.id == pane; });
    const auto index = std::distance(children.begin(), position);
    const double freed = position->share;

    // The pane before it takes the room and the focus, or the one after for the first pane: the
    // one it was most likely split from.
    Node& heir = children[static_cast<size_t>(index == 0 ? 1 : index - 1)];
    heir.share += freed;
    QList<int> heirs;
    collectPanes(heir, heirs);
    if (focused_ == pane) {
        focused_ = index == 0 ? heirs.first() : heirs.last();
        zoomed_ = false;
    }
    children.erase(position);
    simplify(*parent);
    // A split that became one of its children may now lie in a split of the same orientation.
    if (Node* above = parentOf(root_, parent->id); above != nullptr)
        simplify(*above);
    if (root_.children.empty())
        zoomed_ = false;
    return true;
}

QHash<int, QRect> TerminalPaneTree::geometry(const QRect& area, const int dividerWidth) const {
    if (zoomed_)
        return {{focused_, area}};
    Placement placement;
    place(root_, area, dividerWidth, placement);
    QHash<int, QRect> rects;
    for (const int pane : std::as_const(placement.panes))
        rects.insert(pane, placement.rects.value(pane));
    return rects;
}

QList<TerminalPaneTree::Divider> TerminalPaneTree::dividers(const QRect& area,
                                                            const int dividerWidth) const {
    if (zoomed_)
        return {};
    Placement placement;
    place(root_, area, dividerWidth, placement);
    return placement.dividers;
}

void TerminalPaneTree::moveDivider(const int split, const int index, const int position,
                                   const QRect& area, const int dividerWidth,
                                   const QSize& minimum) {
    Node* node = find(root_, split);
    if (node == nullptr || index < 0 || index + 1 >= static_cast<int>(node->children.size()))
        return;
    Placement placement;
    place(root_, area, dividerWidth, placement);
    Node& before = node->children[static_cast<size_t>(index)];
    Node& after = node->children[static_cast<size_t>(index) + 1];
    const QRect beforeRect = placement.rects.value(before.id);
    const QRect afterRect = placement.rects.value(after.id);
    const int room = extent(beforeRect, node->orientation) + extent(afterRect, node->orientation);
    const int least = minimumExtent(before, node->orientation, dividerWidth, minimum);
    const int most = room - minimumExtent(after, node->orientation, dividerWidth, minimum);
    // Too small for both minimums: leave the divider alone.
    if (room <= 0 || least > most)
        return;
    const int length = std::clamp(position - start(beforeRect, node->orientation), least, most);
    const double shares = before.share + after.share;
    before.share = shares * length / room;
    after.share = shares - before.share;
}

int TerminalPaneTree::neighbour(const int pane, const Direction direction, const QRect& area,
                                const int dividerWidth) const {
    Placement placement;
    place(root_, area, dividerWidth, placement);
    if (!placement.panes.contains(pane))
        return noPane;
    const QRect from = placement.rects.value(pane);
    const bool horizontal = direction == Direction::Left || direction == Direction::Right;
    int best = noPane;
    int bestDistance = 0;
    int bestOverlap = 0;
    for (const int candidate : std::as_const(placement.panes)) {
        const QRect to = placement.rects.value(candidate);
        int distance = 0;
        switch (direction) {
        case Direction::Left:
            distance = from.left() - to.right();
            break;
        case Direction::Right:
            distance = to.left() - from.right();
            break;
        case Direction::Up:
            distance = from.top() - to.bottom();
            break;
        case Direction::Down:
            distance = to.top() - from.bottom();
            break;
        }
        const int overlap =
            horizontal ? std::min(from.bottom(), to.bottom()) - std::max(from.top(), to.top()) + 1
                       : std::min(from.right(), to.right()) - std::max(from.left(), to.left()) + 1;
        if (candidate == pane || distance <= 0 || overlap <= 0)
            continue;
        if (best == noPane || distance < bestDistance ||
            (distance == bestDistance && overlap > bestOverlap)) {
            best = candidate;
            bestDistance = distance;
            bestOverlap = overlap;
        }
    }
    return best;
}

QJsonObject TerminalPaneTree::toJson() const {
    return {
        {QStringLiteral("version"), formatVersion},
        {QStringLiteral("focused"), static_cast<int>(panes().indexOf(focused_))},
        {QStringLiteral("zoomed"), zoomed_},
        {QStringLiteral("root"), nodeToJson(root_)},
    };
}

std::optional<TerminalPaneTree> TerminalPaneTree::fromJson(const QJsonObject& json) {
    if (json.value(QStringLiteral("version")).toInt() != formatVersion)
        return std::nullopt;
    TerminalPaneTree tree;
    int room = maximumPanes;
    std::optional<Node> root =
        tree.nodeFromJson(json.value(QStringLiteral("root")).toObject(), 0, room);
    if (!root)
        return std::nullopt;
    root->share = 1.0;
    tree.root_ = std::move(*root);
    const QList<int> panes = tree.panes();
    tree.focused_ = panes.value(json.value(QStringLiteral("focused")).toInt(), panes.first());
    tree.setZoomed(json.value(QStringLiteral("zoomed")).toBool());
    return tree;
}

const TerminalPaneTree::Node* TerminalPaneTree::findPane(const int id) const {
    const Node* node = find(root_, id);
    return node != nullptr && node->children.empty() ? node : nullptr;
}

TerminalPaneTree::Node* TerminalPaneTree::parentOf(Node& node, const int id) {
    for (Node& child : node.children) {
        if (child.id == id)
            return &node;
        if (Node* found = parentOf(child, id); found != nullptr)
            return found;
    }
    return nullptr;
}

void TerminalPaneTree::collectPanes(const Node& node, QList<int>& panes) {
    if (node.children.empty())
        panes.append(node.id);
    for (const Node& child : node.children)
        collectPanes(child, panes);
}

void TerminalPaneTree::place(const Node& node, const QRect& rect, const int dividerWidth,
                             Placement& placement) {
    placement.rects.insert(node.id, rect);
    if (node.children.empty()) {
        placement.panes.append(node.id);
        return;
    }
    const int count = static_cast<int>(node.children.size());
    const int origin = start(rect, node.orientation);
    const int room = std::max(0, extent(rect, node.orientation) - (count - 1) * dividerWidth);
    // Rounding the running total, not each share, so the panes always fill the room exactly.
    double total = 0;
    int from = 0;
    for (int index = 0; index < count; ++index) {
        const Node& child = node.children[static_cast<size_t>(index)];
        total += child.share;
        const int to = index + 1 == count
                           ? room
                           : std::clamp(static_cast<int>(std::lround(room * total)), from, room);
        const int offset = origin + from + index * dividerWidth;
        place(child, slice(rect, node.orientation, offset, to - from), dividerWidth, placement);
        if (index + 1 < count) {
            placement.dividers.append(
                {node.id, index, node.orientation,
                 slice(rect, node.orientation, offset + to - from, dividerWidth)});
        }
        from = to;
    }
}

int TerminalPaneTree::minimumExtent(const Node& node, const Qt::Orientation orientation,
                                    const int dividerWidth, const QSize& minimum) {
    if (node.children.empty())
        return orientation == Qt::Horizontal ? minimum.width() : minimum.height();
    // Along the split the shares decide: the smallest child must still reach its own minimum.
    int largest = 0;
    for (const Node& child : node.children) {
        const int least = minimumExtent(child, orientation, dividerWidth, minimum);
        largest = std::max(largest, node.orientation == orientation
                                        ? static_cast<int>(std::ceil(least / child.share))
                                        : least);
    }
    if (node.orientation == orientation)
        largest += static_cast<int>(node.children.size() - 1) * dividerWidth;
    return largest;
}

void TerminalPaneTree::normalizeShares(std::vector<Node>& children) {
    const bool usable = std::all_of(children.begin(), children.end(), [](const Node& child) {
        return std::isfinite(child.share) && child.share > 0;
    });
    double total = 0;
    for (Node& child : children) {
        child.share = usable ? std::clamp(child.share, minimumShare, 1.0) : 1.0;
        total += child.share;
    }
    // Shares that already add up stay as they are, so a layout reads back exactly.
    if (std::abs(total - 1.0) < 1e-9)
        return;
    for (Node& child : children)
        child.share /= total;
}

// A split of one child is that child, and a child split the same way joins its parent.
void TerminalPaneTree::simplify(Node& node) {
    if (node.children.size() == 1) {
        Node only = std::move(node.children.front());
        only.share = node.share;
        node = std::move(only);
    }
    std::vector<Node> flat;
    for (Node& child : node.children) {
        if (child.children.empty() || child.orientation != node.orientation) {
            flat.push_back(std::move(child));
            continue;
        }
        for (Node& grandchild : child.children) {
            grandchild.share *= child.share;
            flat.push_back(std::move(grandchild));
        }
    }
    node.children = std::move(flat);
}

QJsonObject TerminalPaneTree::nodeToJson(const Node& node) {
    QJsonObject json{{QStringLiteral("share"), node.share}};
    if (node.children.empty()) {
        json.insert(QStringLiteral("directory"), node.spec.directory);
        json.insert(QStringLiteral("profile"), node.spec.profileId);
        if (!node.spec.savedText.isEmpty())
            json.insert(QStringLiteral("session"),
                        QJsonObject{{QStringLiteral("text"), node.spec.savedText}});
        return json;
    }
    QJsonArray panes;
    for (const Node& child : node.children)
        panes.append(nodeToJson(child));
    json.insert(QStringLiteral("split"), node.orientation == Qt::Horizontal
                                             ? QStringLiteral("right")
                                             : QStringLiteral("down"));
    json.insert(QStringLiteral("panes"), panes);
    return json;
}

std::optional<TerminalPaneTree::Node> TerminalPaneTree::nodeFromJson(const QJsonObject& json,
                                                                     const int depth, int& room) {
    if (json.isEmpty() || room <= 0 || depth > maximumDepth)
        return std::nullopt;
    Node node;
    node.id = nextId_++;
    node.share = json.value(QStringLiteral("share")).toDouble();
    if (!json.contains(QStringLiteral("panes"))) {
        node.spec.directory = json.value(QStringLiteral("directory")).toString();
        node.spec.profileId = json.value(QStringLiteral("profile")).toString();
        node.spec.savedText = json.value(QStringLiteral("session"))
                                  .toObject()
                                  .value(QStringLiteral("text"))
                                  .toString();
        --room;
        return node;
    }
    node.orientation = json.value(QStringLiteral("split")).toString() == QStringLiteral("down")
                           ? Qt::Vertical
                           : Qt::Horizontal;
    for (const QJsonValue& value : json.value(QStringLiteral("panes")).toArray()) {
        if (std::optional<Node> child = nodeFromJson(value.toObject(), depth + 1, room))
            node.children.push_back(std::move(*child));
    }
    if (node.children.empty())
        return std::nullopt;
    normalizeShares(node.children);
    simplify(node);
    return node;
}

} // namespace faifocode
