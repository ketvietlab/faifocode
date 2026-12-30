#pragma once
#include <QJsonObject>
#include <QWidget>
#include <functional>
class QAbstractButton;
class QComboBox;
class QLabel;

namespace faifocode {
// Settings → Providers: whether the local daemon compacts a resting conversation, or a team's
// leader, shortly before its provider's prompt cache expires (ADR 0139). The daemon keeps the
// choice; it applies when clicked, fenced by the daemon's revision.
class SettingsIdleCompaction final : public QWidget {
    Q_OBJECT
  public:
    using Reply = std::function<void(const QJsonObject&, const QString&)>;
    // Operations "agentOptions.read" and "agentOptions.apply" (daemon agent.options.*).
    using Requester = std::function<void(const QString&, const QJsonObject&, Reply)>;
    explicit SettingsIdleCompaction(Requester requester, QWidget* parent = nullptr);
    void refresh();

  private:
    void request(const QString& operation, const QJsonObject& payload);
    Requester requester_;
    QAbstractButton* enabled_;
    QComboBox* handover_;
    QLabel* status_;
    qint64 revision_{-1};
};
} // namespace faifocode
