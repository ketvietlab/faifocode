#pragma once

#include "schedules/ScheduleRules.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QWidget>

class QLabel;

namespace faifo {
class Button;
class Checkbox;
class Dialog;
class FieldRow;
class SegmentedControl;
class Select;
class TextArea;
class TextField;
} // namespace faifo

namespace faifocode {

class ScheduleClient;

// Edit-only. The target is shown and sent back unchanged for a team start; it is not a choice.
class ScheduleEditor final : public QObject {
    Q_OBJECT

  public:
    ScheduleEditor(ScheduleClient* client, const QJsonObject& schedule, QWidget* anchor);
    ~ScheduleEditor() override;

    void open();
    [[nodiscard]] faifo::Dialog* dialog() const;
    [[nodiscard]] QString scheduleId() const;

  private:
    void fill();
    void applyKind();
    void updateSummary();
    void save();
    void showIssue(const QString& code, const QString& message, const QString& field = {});
    [[nodiscard]] ScheduleRule collect() const;

    ScheduleClient* client_;
    QJsonObject schedule_;
    bool teamStart_{false};
    bool preserved_{false};
    QString preservedRule_;

    QPointer<faifo::Dialog> dialog_;
    faifo::FieldRow* nameRow_{nullptr};
    faifo::TextField* name_{nullptr};
    faifo::FieldRow* promptRow_{nullptr};
    faifo::TextArea* prompt_{nullptr};
    QLabel* promptNote_{nullptr};
    faifo::FieldRow* ruleRow_{nullptr};
    faifo::SegmentedControl* repeat_{nullptr};
    faifo::TextField* date_{nullptr};
    faifo::TextField* time_{nullptr};
    faifo::Checkbox* days_[7]{};
    faifo::Select* hours_{nullptr};
    faifo::TextField* anchorDate_{nullptr};
    faifo::TextField* anchorTime_{nullptr};
    faifo::Select* timezone_{nullptr};
    faifo::FieldRow* busyRow_{nullptr};
    faifo::Select* busy_{nullptr};
    faifo::FieldRow* missedRow_{nullptr};
    faifo::Select* missed_{nullptr};
    QWidget* onceRow_{nullptr};
    QWidget* timeRow_{nullptr};
    QWidget* daysRow_{nullptr};
    QWidget* hoursRow_{nullptr};
    QWidget* anchorRow_{nullptr};
    QWidget* zoneRow_{nullptr};
    QLabel* summary_{nullptr};
    QLabel* banner_{nullptr};
    QLabel* raw_{nullptr};
};

} // namespace faifocode
