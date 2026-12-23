// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <optional>

class QResizeEvent;
class QScrollArea;
class QVBoxLayout;
namespace faifo {
class IconButton;
}

namespace faifocode {

struct WorkspacePullRequest {
    enum class State { Open, Merged, Closed };
    enum class Ci { Unknown, Running, Failed, Passed };

    QString repository;
    qint64 number{};
    QString head;
    QString title;
    QStringList tasks;
    State state{State::Open};
    Ci ci{Ci::Unknown};
    bool draft{false};
    // For Attention; the pane links to GitHub, which says these itself. `commentTimes` are when
    // other people commented, UTC, oldest first; `commentsKnown` is false when nobody read them.
    // An empty conflict or review was not read either, which is not the same as none.
    std::optional<bool> conflict;
    std::optional<bool> changesRequested;
    bool commentsKnown{false};
    QStringList commentTimes;
    // When the Engine asked GitHub for this row, in ms; 0 when it did not say.
    qint64 readAt{0};

    bool operator==(const WorkspacePullRequest&) const = default;
};

struct WorkspacePullRequests {
    enum class Freshness { Loading, Current, Stale, Unavailable };

    QString scope;
    QString label;
    QList<WorkspacePullRequest> rows;
    Freshness freshness{Freshness::Loading};
    // What the user can do about a status that is not current; empty for the general sentence.
    QString notice;

    [[nodiscard]] bool hasOpen() const;
    bool operator==(const WorkspacePullRequests&) const = default;
};

faifo::IconButton* makePullRequestsButton(QWidget* parent);
void setPullRequestButtonDot(faifo::IconButton* button, bool visible);

class PullRequestsPane final : public QWidget {
    Q_OBJECT

  public:
    explicit PullRequestsPane(QWidget* parent = nullptr);
    void setSnapshot(const WorkspacePullRequests& snapshot);
    // Brings a pull request's row on screen, listing all when the filter hides it. False when
    // the pane is hidden, shows another scope or does not list it.
    bool reveal(const QString& scope, const QString& repository, qint64 number);

  protected:
    void resizeEvent(QResizeEvent* event) override;

  private:
    void rebuild();
    void updateActionLabels();

    WorkspacePullRequests snapshot_;
    QScrollArea* scroll_;
    QVBoxLayout* rows_;
    bool showAll_{false};
};

} // namespace faifocode
