#pragma once

#include "codeintel/HoverContent.h"

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>

#include <cstdint>
#include <optional>

namespace faifo {
class HoverCard;
}

namespace ketplus {

class EditorWidget;

// Hover for an editor (ADR 0137): when the pointer rests on a name, a card with what the file
// itself says about it (tree-sitter locals on the live buffer), else what the project's SCIP
// index says, else nothing. The SCIP lookup runs on a worker thread; a newer hover discards an
// older answer.
class EditorHover final : public QObject {
    Q_OBJECT
  public:
    explicit EditorHover(EditorWidget* editor);
    ~EditorHover() override;

    // The local part of a hover at a byte position, without the card; for tests.
    [[nodiscard]] std::optional<codeintel::HoverContent> localContentAt(qint64 position) const;
    // Shows the hover for a byte position as the dwell would.
    void hoverAt(qint64 position);
    [[nodiscard]] faifo::HoverCard* card() const;
    // Increases with each finished lookup, shown or not; for tests.
    [[nodiscard]] std::uint64_t answers() const noexcept { return answers_; }

  signals:
    void answered();

  private:
    struct Pending final {
        qint64 start{0};
        qint64 end{0};
        std::optional<codeintel::HoverContent> local;
        bool combineType{false}; // a local without a type: take the index's signature
        bool import{false};
        QString importStatement;
    };

    void dwellStart(int x, int y);
    void dismiss();
    void lookUpIndex(const Pending& pending);
    void show(const codeintel::HoverContent& content, qint64 start, qint64 end);
    void handleLink(const QUrl& url);
    [[nodiscard]] Pending localAt(qint64 position) const;
    [[nodiscard]] QRect targetRect(qint64 start, qint64 end) const;

    EditorWidget* editor_;
    QPointer<faifo::HoverCard> card_;
    std::uint64_t generation_{0};
    std::uint64_t answers_{0};
};

} // namespace ketplus
