#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QWidget>

class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace faifo {
class Banner;
class Checkbox;
} // namespace faifo

namespace faifocode {

namespace team_page {
class Text;
}

// T-69: the worktrees part of Delete team…, as team.worktrees.list answers them, in three groups:
// those with nothing to lose (ticked), those with work only on this computer (not ticked) and
// those that cannot go now (locked, with the reason).
class TeamDeleteWorktrees final : public QWidget {
    Q_OBJECT

  public:
    explicit TeamDeleteWorktrees(const QJsonObject& team, QWidget* parent = nullptr);

    void setRows(const QJsonArray& rows);
    // The list could not be read: every worktree stays.
    void setError(const QString& error);
    // Kept conversations keep the worktrees they work in.
    void setDeletesConversations(bool deletes);
    [[nodiscard]] bool loading() const { return loading_; }
    // The ticked ones as team.delete takes them, {path, mark}.
    [[nodiscard]] QJsonArray chosen() const;
    // The paths the user unticked, and the same ones given back to a list opened again.
    [[nodiscard]] QStringList kept() const;
    void keep(const QStringList& paths);
    // Their whole rows, for what the app says afterwards.
    [[nodiscard]] QJsonArray chosenRows() const;

  signals:
    // The ticks or the list changed: the dialog's button and height follow.
    void changed();

  private:
    enum class Group { Safe, Work, Locked };
    struct Choice {
        bool on{false};
        // The mark it was made on: a tick does not carry over to a worktree that changed.
        QJsonValue mark;
    };
    struct Entry {
        QJsonObject row;
        faifo::Checkbox* box{nullptr};
        team_page::Text* state{nullptr};
    };

    [[nodiscard]] Group group(const QJsonObject& row) const;
    [[nodiscard]] bool ticked(const QJsonObject& row) const;
    [[nodiscard]] QString owner(const QJsonObject& row) const;
    void rebuild();
    void addGroup(QVBoxLayout* list, Group which);
    void refresh();

    QJsonObject team_;
    QJsonArray rows_;
    QList<Entry> entries_;
    QHash<QString, Choice> chosen_; // what the user ticked or unticked, by path
    bool deletesConversations_{true};
    bool loading_{true};
    team_page::Text* summary_;
    team_page::Text* status_;
    QScrollArea* scroll_;
    faifo::Checkbox* all_{nullptr};
    faifo::Banner* failed_;
    faifo::Banner* loses_;
    team_page::Text* branches_;
};

} // namespace faifocode
