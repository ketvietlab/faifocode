#include "app/MachineTerminals.h"

#include "DaemonClient.h"
#include "teams/TeamDialogBody.h"
#include "terminal/DaemonPtyBackend.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoTokens.h"

#include <QButtonGroup>
#include <QDateTime>
#include <QJsonObject>
#include <QLocale>
#include <QScrollArea>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

QString describe(const QJsonObject& terminal) {
    const auto started =
        QDateTime::fromString(terminal.value("started_at").toString(), Qt::ISODateWithMs)
            .toLocalTime();
    const QString since =
        MachineTerminals::tr("opened %1").arg(QLocale().toString(started, QLocale::ShortFormat));
    if (terminal.value("state").toString() == QStringLiteral("exited"))
        return MachineTerminals::tr("Exited, %1").arg(since);
    const QString program = terminal.value("program").toString();
    return program.isEmpty() ? MachineTerminals::tr("Running, %1").arg(since)
                             : MachineTerminals::tr("Running %1, %2").arg(program, since);
}

} // namespace

MachineTerminals::MachineTerminals(remote::DaemonClient* daemon, QString machineName,
                                   QWidget* window)
    : QObject(window), daemon_(daemon), machineName_(std::move(machineName)), window_(window) {}

QString MachineTerminals::unavailableReason() const {
    return remote::DaemonPtyBackend::unavailableReason(daemon_, machineName_);
}

TerminalPanel::BackendFactory MachineTerminals::backends(const QString& terminalId) const {
    return [daemon = daemon_, name = machineName_, terminalId] {
        return std::make_unique<remote::DaemonPtyBackend>(daemon.data(), name, terminalId);
    };
}

bool MachineTerminals::askFirst(Done openNew) {
    if (asked_)
        return false;
    if (listing_)
        return true;
    list([this, openNew = std::move(openNew)](const QJsonArray& left, const QString& error) {
        // Only an answer counts as asked. A terminal is opened without one as well.
        asked_ = error.isEmpty();
        if (!left.isEmpty()) {
            showDialog(left, openNew);
            return;
        }
        const bool answered = std::exchange(asked_, true);
        openNew();
        asked_ = answered;
    });
    return true;
}

void MachineTerminals::choose(Done openNew) {
    if (listing_)
        return;
    if (const QString reason = unavailableReason(); !reason.isEmpty()) {
        emit messageRequested(reason);
        return;
    }
    list([this, openNew = std::move(openNew)](const QJsonArray& left, const QString& error) {
        if (!error.isEmpty())
            emit messageRequested(error);
        else if (left.isEmpty())
            emit messageRequested(tr("No terminals were left running on %1.").arg(machineName_));
        else
            showDialog(left, openNew);
    });
}

void MachineTerminals::list(std::function<void(const QJsonArray&, const QString&)> done) {
    if (!daemon_) {
        done({}, unavailableReason());
        return;
    }
    listing_ = true;
    daemon_->call(QStringLiteral("pty.list"), {}, {}, -1,
                  [self = QPointer(this), done = std::move(done)](const QJsonObject& result,
                                                                  const QString& error) {
                      if (!self)
                          return;
                      self->listing_ = false;
                      QJsonArray left;
                      for (const QJsonValue& terminal : result.value("terminals").toArray())
                          if (!terminal.toObject().value("attached").toBool())
                              left.append(terminal);
                      done(left, error);
                  });
}

void MachineTerminals::showDialog(const QJsonArray& left, Done openNew) {
    asked_ = true;
    auto* dialog = new faifo::Dialog(tr("Terminals left running on %1").arg(machineName_), window_);
    dialog->setObjectName(QStringLiteral("machineTerminalsDialog"));
    connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);

    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("machineTerminalsScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    auto* rows = new QWidget;
    auto* column = new QVBoxLayout(rows);
    column->setContentsMargins(0, 0, 0, 0);
    const int gap = qRound(faifo::Appearance::instance().scaled(faifo::Tokens::px(u"space-2")));
    column->setSpacing(gap);
    auto* group = new QButtonGroup(dialog);
    for (const QJsonValue& value : left) {
        const QJsonObject terminal = value.toObject();
        const QString path = terminal.value("path").toString();
        // A long path may go on in the next line after each folder.
        auto* row = new faifo::Choice(QString(path).replace(u'/', QStringLiteral("/\u200b")),
                                      describe(terminal), faifo::ToggleKind::Radio);
        row->setObjectName(QStringLiteral("machineTerminalChoice"));
        row->setAccessibleName(path);
        row->setProperty("path", path);
        row->setProperty("terminalId", terminal.value("terminal_id").toString());
        // The kit's smallest size is as tall as the text in the narrowest row, far more than here.
        row->setMinimumHeight(1);
        group->addButton(row);
        column->addWidget(row);
    }
    column->addStretch(1);
    group->buttons().constFirst()->setChecked(true);
    scroll->setWidget(rows);
    rows->setAutoFillBackground(false); // setWidget() turns it on.
    dialog->setBody(scroll);

    auto* end = dialog->addButton(tr("End"), faifo::ButtonVariant::Danger);
    end->setObjectName(QStringLiteral("machineTerminalEnd"));
    auto* create = dialog->addButton(tr("New terminal"));
    create->setObjectName(QStringLiteral("machineTerminalNew"));
    auto* show = dialog->addButton(tr("Open"), faifo::ButtonVariant::Primary);
    show->setObjectName(QStringLiteral("machineTerminalOpen"));

    connect(show, &QAbstractButton::clicked, dialog, [this, dialog, group] {
        const auto* row = qobject_cast<faifo::Choice*>(group->checkedButton());
        if (row == nullptr)
            return;
        const QString directory = row->property("path").toString();
        const QString id = row->property("terminalId").toString();
        dialog->accept();
        emit chosen(directory, id);
    });
    connect(create, &QAbstractButton::clicked, dialog, [dialog, openNew] {
        dialog->accept();
        openNew();
    });
    connect(end, &QAbstractButton::clicked, dialog, [this, dialog, group, end] {
        const QPointer<QAbstractButton> row = group->checkedButton();
        if (row == nullptr || !daemon_)
            return;
        end->setEnabled(false);
        daemon_->call(QStringLiteral("pty.close"),
                      {{"terminal_id", row->property("terminalId").toString()}}, {}, -1,
                      [self = QPointer(this), guard = QPointer(dialog), group, end,
                       row](const QJsonObject& result, const QString& error) {
                          if (!self || !guard)
                              return;
                          end->setEnabled(true);
                          // One that has ended by itself is gone as well.
                          if (!error.isEmpty() &&
                              result.value("error_code").toString() != "not_found") {
                              emit self->messageRequested(error);
                              return;
                          }
                          if (row) {
                              group->removeButton(row);
                              delete row;
                          }
                          if (group->buttons().isEmpty()) {
                              guard->accept();
                              return;
                          }
                          group->buttons().constFirst()->setChecked(true);
                      });
    });
    dialog->open();
    team_dialogs::keepFitted(dialog, scroll, rows);
    group->buttons().constFirst()->setFocus(Qt::OtherFocusReason);
}

} // namespace faifocode
