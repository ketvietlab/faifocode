#include "app/SettingsIdleCompaction.h"
#include "FaifoSelect.h"
#include "FaifoToggle.h"
#include <QAbstractButton>
#include <QLabel>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
SettingsIdleCompaction::SettingsIdleCompaction(Requester requester, QWidget* parent)
    : QWidget(parent), requester_(std::move(requester)) {
    setObjectName(QStringLiteral("idleCompaction"));
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(10);
    const auto label = [this](const QString& text, const QString& name) {
        auto* value = new QLabel(text, this);
        value->setObjectName(name);
        value->setTextFormat(Qt::PlainText);
        value->setWordWrap(true);
        return value;
    };
    column->addWidget(label(tr("Context while away"), "settingsWorkspaceSubheading"));
    enabled_ =
        new faifo::Checkbox(tr("Compact long conversations before their cache expires"), this);
    enabled_->setObjectName(QStringLiteral("idleCompactionEnabled"));
    enabled_->setAccessibleName(enabled_->text());
    enabled_->setEnabled(false);
    column->addWidget(enabled_);
    column->addWidget(label(
        tr("A Claude or Codex conversation, or a team's leader, that has rested for most of its "
           "prompt cache lifetime with more than 200,000 tokens of context is compacted, so the "
           "next message does not resend the whole history at full price. Developers start each "
           "task with a fresh context and reviewers keep one context per pull request; neither "
           "is compacted."),
        "settingsWorkspaceHelp"));
    handover_ = new faifo::Select(this);
    handover_->setObjectName(QStringLiteral("handoverLimit"));
    handover_->setAccessibleName(tr("Hand over to a new context"));
    handover_->addItem(tr("Never hand over automatically"), 0);
    for (const int limit : {100, 200, 300, 500})
        handover_->addItem(tr("Hand over above %1,000 tokens").arg(limit), limit * 1000);
    handover_->setEnabled(false);
    column->addWidget(handover_);
    column->addWidget(label(
        tr("A conversation outside a team whose finished turn left more context than this writes "
           "a handover note, and the next message starts a new context that reads it. /handover "
           "does the same on demand. Claude and Codex report the context size."),
        "settingsWorkspaceHelp"));
    status_ = label({}, "idleCompactionStatus");
    column->addWidget(status_);
    connect(enabled_, &QAbstractButton::clicked, this, [this](bool checked) {
        request(
            QStringLiteral("agentOptions.apply"),
            {{QStringLiteral("options"), QJsonObject{{QStringLiteral("idle_compaction"), checked}}},
             {QStringLiteral("expected_revision"), revision_}});
    });
    connect(handover_, &QComboBox::activated, this, [this](int index) {
        request(
            QStringLiteral("agentOptions.apply"),
            {{QStringLiteral("options"),
              QJsonObject{{QStringLiteral("idle_compaction"), enabled_->isChecked()},
                          {QStringLiteral("handover_tokens"), handover_->itemData(index).toInt()}}},
             {QStringLiteral("expected_revision"), revision_}});
    });
    QTimer::singleShot(0, this, &SettingsIdleCompaction::refresh);
}

void SettingsIdleCompaction::refresh() { request(QStringLiteral("agentOptions.read"), {}); }

void SettingsIdleCompaction::request(const QString& operation, const QJsonObject& payload) {
    if (!requester_) {
        status_->setText(tr("Connect to an updated FaifoEngine on this computer to change this."));
        return;
    }
    const bool saving = operation.endsWith(QStringLiteral(".apply"));
    enabled_->setEnabled(false);
    handover_->setEnabled(false);
    status_->clear();
    const QPointer<SettingsIdleCompaction> guard(this);
    requester_(
        operation, payload, [this, guard, saving](const QJsonObject& result, const QString& error) {
            if (!guard)
                return;
            const QJsonObject options = result.value(QStringLiteral("options")).toObject();
            if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool() ||
                !options.value(QStringLiteral("idle_compaction")).isBool()) {
                revision_ = -1;
                const QString reason =
                    !error.isEmpty() ? error
                                     : result.value(QStringLiteral("error_message")).toString();
                status_->setText(
                    (saving ? tr("Could not save this choice. %1 Reopen Settings to check "
                                 "the saved value.")
                            : tr("Could not read this choice. %1"))
                        .arg(reason)
                        .trimmed());
                return;
            }
            revision_ = result.value(QStringLiteral("revision")).toInteger();
            const QSignalBlocker blocker(enabled_);
            enabled_->setChecked(options.value(QStringLiteral("idle_compaction")).toBool());
            enabled_->setEnabled(true);
            // An older engine names no handover limit.
            const QJsonValue limit = options.value(QStringLiteral("handover_tokens"));
            if (!limit.isDouble())
                return;
            if (handover_->findData(limit.toInt()) < 0)
                handover_->addItem(tr("Hand over above %1 tokens").arg(limit.toInt()),
                                   limit.toInt());
            handover_->setCurrentIndex(handover_->findData(limit.toInt()));
            handover_->setEnabled(true);
        });
}
} // namespace faifocode
