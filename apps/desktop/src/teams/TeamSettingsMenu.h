#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace faifocode {

class TeamDirectory;

// The team's settings, one list for the team page's ⋯ and the sidebar team's ⋯: New team…,
// who merges, automatic turns, Review…, Context…, Repository…, Change provider…, another
// reviewer, Content language, Refresh team…, Past rounds… and Delete team…. `add` appends them to
// `menu`; `run` acts on the entry the menu returned and says whether it was one of them.
class TeamSettingsMenu final {
  public:
    // What the menu cannot do itself: the window opens these dialogs.
    struct Requests {
        std::function<void(const QString& repository)> newTeam;
        std::function<void(const QString& teamId)> changeProvider;
        std::function<void(const QString& teamId)> addReviewer;
        std::function<void(const QString& teamId)> deleteTeam;
    };

    TeamSettingsMenu(QMenu& menu, TeamDirectory* teams, const QJsonObject& team);
    bool run(QAction* chosen, QWidget* context, const Requests& requests) const;

  private:
    void send(const QString& what, const QJsonObject& payload, const QString& source = {}) const;

    TeamDirectory* teams_;
    QJsonObject team_;
    QString teamId_;
    bool userMerges_{false};
    bool paused_{false};
    QString language_;
    QAction* create_{nullptr};
    QAction* merges_{nullptr};
    QAction* pause_{nullptr};
    QAction* budget_{nullptr};
    QAction* updates_{nullptr};
    QAction* review_{nullptr};
    QAction* context_{nullptr};
    QAction* rules_{nullptr};
    QAction* repository_{nullptr};
    QAction* provider_{nullptr};
    QAction* reviewer_{nullptr};
    QAction* refresh_{nullptr};
    QAction* rounds_{nullptr};
    QAction* remove_{nullptr};
    QMenu* languages_{nullptr};
};

} // namespace faifocode
