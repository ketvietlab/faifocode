#include "terminal/TerminalCommandMenu.h"

#include "terminal/TerminalView.h"

#include <QAction>
#include <QMenu>
#include <QPointer>

namespace faifocode {

void addTerminalCommandActions(QMenu* menu, TerminalView& view, const TerminalCommand& command) {
    const auto add = [menu, target = QPointer<TerminalView>(&view),
                      id = command.id](const QString& text, const char* name, auto action) {
        QAction* item = menu->addAction(text);
        item->setObjectName(QString::fromLatin1(name));
        QObject::connect(item, &QAction::triggered, menu, [target, id, action] {
            if (target != nullptr)
                action(*target, id);
        });
        return item;
    };
    const bool hasCommand = !command.command.isEmpty();
    // Text read from the screen can have a completion or a right prompt in it.
    add(hasCommand && !command.commandIsExact ? QStringLiteral("Copy Command as Shown")
                                              : QStringLiteral("Copy Command"),
        "terminalCopyCommand", [](TerminalView& v, const quint64 id) { v.copyCommand(id); })
        ->setEnabled(hasCommand);
    const bool hasOutput = command.outputEndRow > command.outputRow;
    add(hasOutput && !command.outputIsComplete ? QStringLiteral("Copy Output (Start Missing)")
                                               : QStringLiteral("Copy Output"),
        "terminalCopyOutput", [](TerminalView& v, const quint64 id) { v.copyCommandOutput(id); })
        ->setEnabled(hasOutput);
    add(QStringLiteral("Select Output"), "terminalSelectOutput",
        [](TerminalView& v, const quint64 id) { v.selectCommandOutput(id); })
        ->setEnabled(hasOutput);
    // A disabled item says why.
    QString rerun = QStringLiteral("Re-run Command");
    if (hasCommand && !command.commandIsExact)
        rerun += QStringLiteral(" (Text Not Exact)");
    else if (command.isRunning())
        rerun += QStringLiteral(" (Still Running)");
    else if (view.commandIsRunning())
        rerun += QStringLiteral(" (Pane Is Busy)");
    else if (view.awaitsConnection())
        rerun += QStringLiteral(" (Not Connected)");
    add(rerun, "terminalRerunCommand", [](TerminalView& v, const quint64 id) {
        v.rerunCommand(id);
    })->setEnabled(view.canRerunCommand(command));

    const QList<TerminalCommandAction>& actions = view.commandActions();
    if (!actions.isEmpty())
        menu->addSeparator();
    for (const TerminalCommandAction& action : actions)
        add(action.text, "terminalHostCommandAction",
            [action](TerminalView& v, const quint64 id) { v.runCommandAction(action, id); });
}

void addTerminalSelectionActions(QMenu* menu, TerminalView& view) {
    const QList<TerminalSelectionAction>& actions = view.selectionActions();
    if (actions.isEmpty())
        return;
    const bool enabled = view.selection().has_value();
    for (const TerminalSelectionAction& action : actions) {
        QAction* item = menu->addAction(action.text);
        item->setObjectName(QStringLiteral("terminalHostSelectionAction"));
        item->setEnabled(enabled);
        QObject::connect(item, &QAction::triggered, menu,
                         [target = QPointer<TerminalView>(&view), action] {
                             if (target != nullptr)
                                 target->runSelectionAction(action);
                         });
    }
}

void addTerminalCommandMenu(QMenu* menu, const std::function<TerminalView*()>& view) {
    QMenu* commands = menu->addMenu(QStringLiteral("Command"));
    commands->setObjectName(QStringLiteral("terminalCommandMenu"));
    const auto addNone = [commands] {
        commands->addAction(QStringLiteral("No Command"))->setEnabled(false);
    };
    addNone();
    QObject::connect(commands, &QMenu::aboutToShow, commands, [commands, view, addNone] {
        commands->clear();
        TerminalView* current = view();
        const std::optional<TerminalCommand> command =
            current == nullptr ? std::nullopt : current->currentCommand();
        if (command)
            addTerminalCommandActions(commands, *current, *command);
        else
            addNone();
    });
}

} // namespace faifocode
