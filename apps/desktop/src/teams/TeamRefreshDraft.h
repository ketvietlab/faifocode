#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>

class QScrollArea;
class QTimer;
class QVBoxLayout;
class QWidget;

namespace faifo {
class Banner;
class Button;
class Dialog;
class TextArea;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// The handover as a list of headings and "- " items, with what the engine adds from the board.
// `board` is empty for a note alone.
// `closed` is a past round's, whose board lines are already filled in.
QWidget* teamHandoverView(const QString& note, const QJsonObject& board, QWidget* parent,
                          bool closed = false);

// A closed round's handover as plain text, for the leader chat's card.
QString teamHandoverText(const QJsonObject& handover);

// teams.refresh_handover/1: the steps of the refresh dialog after "Write handover": the leader
// writing, the user reading and editing, and the ways on when it could not write. The draft
// lives in the engine, so closing the dialog keeps it.
class TeamRefreshDraft final : public QObject {
    Q_OBJECT

  public:
    // `start` is the dialog's first page and `cancel` and `refresh` its footer buttons.
    TeamRefreshDraft(faifo::Dialog* dialog, TeamDirectory* teams, const QString& teamId,
                     QWidget* start, QVBoxLayout* layout, faifo::Button* cancel,
                     faifo::Button* refresh);

    // The team and `refresh` of the last team.get.
    void update(const QJsonObject& team, const QJsonObject& refresh);
    // The draft team.refresh uses; empty without one.
    [[nodiscard]] QJsonObject chosen() const;
    // Whether the draft team.refresh would use is the text that was read.
    [[nodiscard]] bool current() const;
    // On the step that shows the handover above the Refresh button.
    [[nodiscard]] bool reading() const { return shown_ && step_ == Step::Read; }

  signals:
    // The engine refused; `message` is its text.
    void refused(const QString& message);
    // Ask for team.get again.
    void stale();
    // A step changed the height of the dialog's body.
    void resized();
    // current() may have changed.
    void readChanged();

  private:
    enum class Step { Start, Writing, Read, Edit, Failed };

    void show(Step step);
    void fetch();
    void send(const QString& command, QJsonObject payload, std::function<void()> done = {});
    void save(const QString& note, std::function<void()> done = {});
    void prepare();
    void discard(bool close);
    void rebuildPage();
    void tick();
    // The draft was saved elsewhere while the user typed: they choose which text stays.
    void conflict();
    void resolve(bool keepMine);

    QPointer<faifo::Dialog> dialog_;
    TeamDirectory* teams_;
    QString teamId_;
    QString key_;
    QWidget* start_;
    QWidget* page_{nullptr};
    QVBoxLayout* pageLayout_{nullptr};
    faifo::Button* cancel_;
    faifo::Button* refresh_;
    faifo::Button* edit_{nullptr};
    faifo::Button* boardOnly_{nullptr};
    faifo::Button* undo_{nullptr};
    faifo::Button* stop_{nullptr};
    faifo::Button* own_{nullptr};
    faifo::Button* retry_{nullptr};
    faifo::Button* write_{nullptr};
    faifo::Button* done_{nullptr};
    QPointer<faifo::TextArea> editor_;
    QPointer<QObject> elapsed_;
    QTimer* clock_;
    QTimer* autosave_;
    Step step_{Step::Start};
    bool shown_{false};
    bool editing_{false};
    bool available_{false};
    QJsonObject team_;
    // team.get's `leader_handover` of a draft; empty without one.
    QJsonObject draft_;
    // The answer of team.refresh_handover.get, and the draft it was read at.
    QJsonObject content_;
    QString fetched_;
    // What the editor holds and the engine has not stored.
    QString typed_;
    bool dirty_{false};
    // The note of the last save sent, and what Done does once a save on its way is over.
    QString sending_;
    std::function<void()> after_;
    // The draft revision the editor's text started from.
    qint64 base_{0};
    bool conflicted_{false};
    faifo::Banner* handingOver_{nullptr};
    QPointer<QWidget> conflictRow_;
};

} // namespace faifocode
