#pragma once

#include <QList>
#include <QString>

#include <functional>

class QWidget;

namespace faifocode {

class TerminalTab;

struct PaneNoticeAction final {
    QString label;
    std::function<void()> run;
};

// A warning above a pane's text that stays until it is dismissed, or until one of `actions` is
// chosen; the last of them is the suggested one.
QWidget* showPaneNotice(TerminalTab* pane, const QString& objectName, const QString& title,
                        const QString& text, const QList<PaneNoticeAction>& actions = {});

} // namespace faifocode
