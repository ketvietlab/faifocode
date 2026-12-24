#pragma once

#include <QJsonObject>
#include <QWidget>

class QScrollArea;

namespace faifocode {

class MachineConversationSession;

// The approval and question cards of one remote conversation. Each answer goes through the
// conversation's own machine (ADR 0119 "Approvals and questions"); while the machine cannot act
// the buttons are disabled, and a card whose answer failed shows as expired.
class MachineApprovalCards final : public QWidget {
    Q_OBJECT

  public:
    explicit MachineApprovalCards(QWidget* parent = nullptr);

    void setSession(MachineConversationSession* session);
    void refresh();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    void fitHeight();
    QWidget* createCard(const QJsonObject& request, bool canAct);
    QWidget* createQuestionCard(const QJsonObject& request, bool canAct);

    MachineConversationSession* session_{nullptr};
    QScrollArea* scroll_{nullptr};
    QWidget* content_{nullptr};
};

} // namespace faifocode
