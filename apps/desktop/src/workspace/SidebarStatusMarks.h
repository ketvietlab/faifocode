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
    // The width these marks would take, for a parent that has to choose which fit.
    [[nodiscard]] int widthFor(const QVector<Mark>& marks) const;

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

// A team's "5/8 done" at the end of its line, before the state mark. Hidden without tasks.
class SidebarTaskCount final : public QWidget {
  public:
    explicit SidebarTaskCount(QWidget* parent);

    // `last` keeps the number off the sidebar's edge when no mark follows it. The tooltip and
    // the accessible name always say it in full.
    void setCount(int done, int total, bool last);
    // Drops "done". The list decides it for every line together.
    void setCompact(bool compact);
    [[nodiscard]] QString text() const { return text_; }
    // The room the count takes with "done"; 0 without tasks.
    [[nodiscard]] int wordWidth() const;
    // The layout may give it no less than the bare number, so "done" never widens the sidebar.
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void present();
    [[nodiscard]] QFont textFont() const;
    [[nodiscard]] int widthOf(const QString& text) const;
    [[nodiscard]] QString withWord() const;

    QString number_;
    QString text_;
    bool compact_{false};
    bool last_{false};
};

} // namespace faifocode
