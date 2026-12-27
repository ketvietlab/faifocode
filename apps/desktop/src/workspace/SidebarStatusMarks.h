// What a folded line of the sidebar says about the conversations it holds: the marks of their
// states, taken from each row's own status and the kit's recipe for it.
#pragma once

#include "FaifoConversationRecipes.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

#include <optional>

namespace faifocode {

struct SidebarStatusSummary final {
    int failed{0};
    // For the user: a question or a reply.
    int waiting{0};
    int working{0};
    // The heaviest of the states at rest: waiting on a job, done, stopped, not started.
    std::optional<faifo::ConversationStatus> rest;

    void add(faifo::ConversationStatus status);
    void add(const QVariantMap& conversation);
    // Error, then NeedsInput (both kinds of waiting for the user), Working and the rest.
    [[nodiscard]] std::optional<faifo::ConversationStatus> worst() const;
    // "1 reply failed", "1 waiting for you", "2 working": those of the three that count.
    [[nodiscard]] QStringList attentionWords() const;
    // The attention words, or the state at rest in words.
    [[nodiscard]] QString words() const;
};

// Marks side by side, each with its number where it has one. It draws nothing of its own
// logic: a Working mark turns on the kit's clock, only while the widget is shown.
class SidebarStatusMarks final : public QWidget {
  public:
    struct Mark {
        faifo::ConversationStatus status;
        int count{0}; // none is drawn at 0

        friend bool operator==(const Mark&, const Mark&) = default;
    };
    // The marks of a folded count line: failed, waiting and working with their numbers, else
    // the one mark of the state at rest.
    [[nodiscard]] static QVector<Mark> counted(const SidebarStatusSummary& summary);

    // `trailingSpace` keeps the marks off the sidebar's edge where no parent places them.
    explicit SidebarStatusMarks(QWidget* parent, bool trailingSpace = false);

    // Hidden without marks. `words` is the tooltip and the accessible name.
    void setMarks(const QVector<Mark>& marks, const QString& words);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    void resizeToMarks();
    void updateSpinner();
    [[nodiscard]] QFont countFont(faifo::ConversationStatus status) const;

    QVector<Mark> marks_;
    bool trailingSpace_{false};
    bool spinning_{false};
};

} // namespace faifocode
