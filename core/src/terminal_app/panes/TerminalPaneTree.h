#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QString>

#include <optional>
#include <vector>

namespace faifocode {

// What a pane starts with, enough to open it again.
struct TerminalPaneSpec final {
    QString directory;
    QString profileId;
    QString savedText{}; // Names the file with its text; only Resume (#613) sets it.

    bool operator==(const TerminalPaneSpec&) const = default;
};

// How one FaifoTerm tab is divided into panes (#611), without widgets: a tree whose leaves are
// panes and whose splits lay two or more children side by side or stacked, each with a share of
// the room. The focused and the zoomed pane belong to it, so that toJson() is the whole layout a
// window group (#612) or Resume (#613) saves. Panes are named by ids that hold for this tree only.
class TerminalPaneTree final {
  public:
    enum class Direction { Left, Right, Up, Down };

    // The gap after child `index` of `split`. Horizontal lays the children side by side, as in
    // QSplitter.
    struct Divider final {
        int split{0};
        int index{0};
        Qt::Orientation orientation{Qt::Horizontal};
        QRect rect;
    };

    static constexpr int maximumPanes = 32;
    static constexpr int noPane = -1;

    // One focused pane.
    explicit TerminalPaneTree(const TerminalPaneSpec& spec = {});

    // In reading order: left to right, top to bottom.
    [[nodiscard]] QList<int> panes() const;
    [[nodiscard]] bool contains(int pane) const;
    [[nodiscard]] TerminalPaneSpec spec(int pane) const;
    void setSpec(int pane, const TerminalPaneSpec& spec);

    [[nodiscard]] int focusedPane() const noexcept { return focused_; }
    // Leaves the zoom when another pane than the zoomed one gets the focus.
    void setFocusedPane(int pane);
    [[nodiscard]] bool isZoomed() const noexcept { return zoomed_; }
    // Shows the focused pane alone. A single pane cannot be zoomed.
    void setZoomed(bool zoomed);

    // Halves `pane` and focuses the new pane, on the right or below, with the same spec. Returns
    // noPane when the tree is full.
    int split(int pane, Qt::Orientation orientation);
    // Gives the room of `pane` to the panes beside it. False for the last pane, which stays.
    bool remove(int pane);

    // Where each visible pane goes. Zoomed, that is the focused pane alone and no divider.
    [[nodiscard]] QHash<int, QRect> geometry(const QRect& area, int dividerWidth) const;
    [[nodiscard]] QList<Divider> dividers(const QRect& area, int dividerWidth) const;
    // Moves the start of a divider to `position`, a coordinate of `area` along its split. Every
    // pane it resizes keeps `minimum` where there is room for it.
    void moveDivider(int split, int index, int position, const QRect& area, int dividerWidth,
                     const QSize& minimum);
    // The pane next to `pane` on that side, the one sharing most of its edge, or noPane. Zoom
    // does not matter: it hides the neighbours but keeps their place.
    [[nodiscard]] int neighbour(int pane, Direction direction, const QRect& area,
                                int dividerWidth) const;

    [[nodiscard]] QJsonObject toJson() const;
    // Reads what it can: shares and entries that make no sense are repaired or left out. Nothing
    // when the format is unknown or no pane is left.
    [[nodiscard]] static std::optional<TerminalPaneTree> fromJson(const QJsonObject& json);

  private:
    struct Node final {
        int id{0};
        double share{1.0}; // Of the parent split; siblings add up to 1.
        Qt::Orientation orientation{Qt::Horizontal};
        std::vector<Node> children; // Empty for a pane.
        TerminalPaneSpec spec;      // Of a pane.
    };

    struct Placement final {
        QHash<int, QRect> rects; // Of panes and splits.
        QList<int> panes;
        QList<Divider> dividers;
    };

    template <typename AnyNode> [[nodiscard]] static AnyNode* find(AnyNode& node, int id);
    [[nodiscard]] const Node* findPane(int id) const;
    [[nodiscard]] static Node* parentOf(Node& node, int id);
    static void collectPanes(const Node& node, QList<int>& panes);
    static void place(const Node& node, const QRect& rect, int dividerWidth, Placement& placement);
    [[nodiscard]] static int minimumExtent(const Node& node, Qt::Orientation orientation,
                                           int dividerWidth, const QSize& minimum);
    static void normalizeShares(std::vector<Node>& children);
    static void simplify(Node& node);
    [[nodiscard]] static QJsonObject nodeToJson(const Node& node);
    [[nodiscard]] std::optional<Node> nodeFromJson(const QJsonObject& json, int depth, int& room);

    Node root_;
    int nextId_{1};
    int focused_{0};
    bool zoomed_{false};
};

} // namespace faifocode
