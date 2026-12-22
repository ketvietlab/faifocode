#pragma once

#include <QJsonObject>
#include <QPointer>
#include <QWidget>

class QLabel;
class QListWidget;
class QStackedWidget;

namespace faifo {
class Badge;
class Button;
class Checkbox;
class EmptyState;
class Select;
class TextArea;
class TextField;
} // namespace faifo

namespace faifocode {

class ScheduleClient;
class ScheduleEditor;

// Management-only window: list, empty state, detail and run history. Creating a schedule
// happens from New conversation or New team, so this window has no create action.
class ScheduleWindow final : public QWidget {
    Q_OBJECT

  public:
    ScheduleWindow(ScheduleClient* client, QWidget* parent = nullptr);

    void present(const QString& scheduleId);
    // Selects the schedule and opens its editor. The list window stays behind it.
    void editSchedule(const QString& scheduleId);
    [[nodiscard]] int raiseCount() const { return raiseCount_; }
    void noteRaised() { ++raiseCount_; }

  signals:
    void conversationRequested(const QString& sessionId);

  private:
    void build();
    void reload();
    void reloadList();
    void reloadDetail();
    void refreshBanner();
    void refreshMachine();
    void select(const QString& id);
    void applyEnabled(const QString& id, bool enabled);
    void runNow();
    void editSelected();
    void confirmDelete();
    void showFailure(const QJsonObject& result, const QString& error);
    [[nodiscard]] bool matches(const QJsonObject& schedule) const;
    [[nodiscard]] QJsonObject selectedSchedule() const;

    ScheduleClient* client_;
    QString selectedId_;
    QString actionError_;
    int raiseCount_{0};
    bool rebuilding_{false};

    QLabel* machine_{nullptr};
    QLabel* banner_{nullptr};
    faifo::Badge* count_{nullptr};
    faifo::Select* filter_{nullptr};
    faifo::TextField* search_{nullptr};
    QStackedWidget* stack_{nullptr};
    faifo::EmptyState* empty_{nullptr};
    QListWidget* list_{nullptr};
    QWidget* detail_{nullptr};
    QLabel* detailName_{nullptr};
    faifo::Checkbox* detailEnabled_{nullptr};
    QLabel* target_{nullptr};
    QLabel* repeat_{nullptr};
    QLabel* busy_{nullptr};
    QLabel* missed_{nullptr};
    QLabel* createdBy_{nullptr};
    QLabel* nextRun_{nullptr};
    faifo::TextArea* prompt_{nullptr};
    QWidget* history_{nullptr};
    faifo::Button* showMore_{nullptr};
    faifo::Button* runNowButton_{nullptr};
    faifo::Button* pause_{nullptr};
    faifo::Button* edit_{nullptr};
    faifo::Button* remove_{nullptr};
    QPointer<ScheduleEditor> editor_;
};

} // namespace faifocode
