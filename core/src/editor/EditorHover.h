#pragma once

#include "editor/HoverContent.h"

#include <QObject>
#include <QPointer>
#include <QRect>

#include <optional>

namespace faifo {
class HoverCard;
}

namespace faifocode {

class EditorWidget;

// Hover for an editor (ADR 0137): when the pointer rests on a name the file defines, a card with
// what the file says about it, read from the tree-sitter tree of the live buffer. A name the file
// does not define gets no card. The lookup takes well under a millisecond, so it runs on the UI
// thread.
class EditorHover final : public QObject {
    Q_OBJECT
  public:
    explicit EditorHover(EditorWidget* editor);
    ~EditorHover() override;

    // The hover at a byte position, without the card; for tests.
    [[nodiscard]] std::optional<HoverContent> contentAt(qint64 position) const;
    // Shows the hover for a byte position as the dwell would.
    void hoverAt(qint64 position);
    [[nodiscard]] faifo::HoverCard* card() const;

  private:
    struct Answer final {
        qint64 start{0};
        qint64 end{0};
        std::optional<HoverContent> content;
    };

    void dwellStart(int x, int y);
    void show(const HoverContent& content, qint64 start, qint64 end);
    [[nodiscard]] Answer answerAt(qint64 position) const;
    [[nodiscard]] QRect targetRect(qint64 start, qint64 end) const;

    EditorWidget* editor_;
    QPointer<faifo::HoverCard> card_;
};

} // namespace faifocode
