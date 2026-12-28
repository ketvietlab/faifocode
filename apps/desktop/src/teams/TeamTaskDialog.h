#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QWidget>

class QLabel;
class QScrollArea;

namespace faifo {
class Dialog;
class Select;
class TextField;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// #466: one task, laid out as mockups/qt's task dialog: its state and lane, the facts (owner,
// reviewer, pull request, branch, worktree, dependencies), the description as Markdown (a long
// one is cut, with Show all), the acceptance criteria and the history, read a page at a time
// with team.task.get (ADR 0115). It scrolls inside the dialog and follows the team while open.
// Hand over… opens a second dialog that needs a new owner and a reason (#457). Edit…, Change
// state… and Close findings… are the user's own controls (TeamTaskForms).
class TeamTaskDialog final : public QWidget {
    Q_OBJECT

  public:
    TeamTaskDialog(TeamDirectory* teams, const QString& teamId, const QString& taskId,
                   QWidget* parent = nullptr);

    [[nodiscard]] faifo::Select* handoverOwner() const { return owner_; }
    [[nodiscard]] faifo::TextField* handoverReason() const { return reason_; }
    [[nodiscard]] QString error() const;
    // Opens the handover dialog over this one; null when the task cannot change hands.
    faifo::Dialog* openHandover();
    void handOver();
    // The handover command's key: one handover of this task at a time (TeamCommands).
    [[nodiscard]] QString handoverKey() const;

    // Wider than a form's dialog, for a description to read and three facts to a line, as
    // mockups/qt's task dialog.
    static constexpr int kCardWidth = 768;

    // How many times the details were built; the tests count rebuilds with it.
    [[nodiscard]] int buildsForTesting() const { return builds_; }

    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                  const QString& taskId);

  signals:
    // Open the owner: the page opens that conversation.
    void ownerRequested(const QString& sessionId);
    // Whether the task has an owner to open and can change hands; the footer follows.
    void actionsChanged(bool hasOwner, bool canHandOver);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

  private:
    static QWidget* pullRequestLink(const QString& value, QWidget* parent);
    void rebuild();
    // T-14: the review findings read for the task's current revision and head, or nothing.
    [[nodiscard]] QJsonValue auditFindings() const;
    // T-6: the team changed. Builds again only when what the dialog shows changed, and reads
    // the history again only when the task did.
    void follow();
    // What the dialog shows of the team: its task, and the members it names.
    [[nodiscard]] QJsonObject shownInput() const;
    // The team's task, or the archived one team.task.get still answers with.
    [[nodiscard]] QJsonObject shownTask(const QJsonObject& team) const;
    void fitHeight();
    // The newest page of history, or with `earlier` the page before the first entry shown.
    void readHistory(bool earlier = false);

    TeamDirectory* teams_;
    QString teamId_;
    QString taskId_;
    QString ownerSession_;
    QScrollArea* scroll_;
    QWidget* details_{nullptr};
    // The handover's fields live here between two openings of its dialog.
    QWidget* form_;
    faifo::Select* owner_;
    faifo::TextField* reason_;
    QLabel* error_;
    QPointer<faifo::Dialog> handover_;
    // History entries [historyStart_, historyStart_ + history_.size()) of historyTotal_. The
    // history only grows, so a newer page joins the entries read before.
    QJsonArray history_;
    // Read-only details are fetched separately from compact paired task summaries.
    QJsonObject auditDetails_;
    qsizetype historyStart_{0};
    qsizetype historyTotal_{0};
    bool historyRead_{false};
    bool historyPending_{false};
    bool historyAgain_{false};
    bool wholeDescription_{false};
    // The steps the user opened or folded, against the default of only the current one.
    QSet<int> openedSteps_;
    bool canHandOver_{false};
    // The footer's Change state… and Close findings… follow these.
    QString state_;
    int openFindings_{0};
    QJsonObject shown_;
    int builds_{0};
};

} // namespace faifocode
