// SPDX-License-Identifier: MPL-2.0
#include "GroupMenu.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoToast.h"
#include "GroupsWindow.h"
#include "MockGroups.h"
#include "SaveGroupDialog.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>
#include <QVBoxLayout>

void addGroupMenu(QMenuBar* bar, QWidget* window) {
    QMenu* menu = bar->addMenu(QStringLiteral("&Window"));
    menu->addAction(QStringLiteral("Save Windows as Group…"), window, [window] {
        int windows = 0;
        int tabs = 0;
        for (const QWidget* top : QApplication::topLevelWidgets()) {
            if (const auto* strip = top->findChild<QTabWidget*>(); strip && top->isVisible()) {
                ++windows;
                tabs += strip->count();
            }
        }
        askForGroupName(window, windows, tabs);
    });
    QMenu* open = menu->addMenu(QStringLiteral("Open Window Group"));
    open->setObjectName(QStringLiteral("openGroupMenu"));
    const auto rebuild = [open, window] {
        open->clear();
        for (const MockGroup& group : MockGroups::instance().groups())
            open->addAction(group.name, window, [window, name = group.name] {
                faifo::Toast::showMessage(window, QStringLiteral("Opened “%1”").arg(name));
            });
        if (open->isEmpty())
            open->addAction(QStringLiteral("No Window Groups"))->setEnabled(false);
    };
    rebuild();
    QObject::connect(&MockGroups::instance(), &MockGroups::changed, open, rebuild);
    menu->addAction(QStringLiteral("Edit Window Groups…"), window,
                    [] { GroupsWindow::showWindow(); });
}

void showLostFolder(faifocode::TerminalTab* pane, const QString& folder) {
    auto* notice = new QWidget(pane);
    auto* margins = new QVBoxLayout(notice);
    margins->setContentsMargins(8, 8, 8, 0);
    auto* banner = new faifo::Banner(
        faifo::BannerTone::Warning, QStringLiteral("The saved folder is gone"),
        QStringLiteral("%1 could not be opened, so this is your home folder.").arg(folder));
    margins->addWidget(banner);
    QObject::connect(banner->setAction(QStringLiteral("Dismiss")), &QAbstractButton::clicked, pane,
                     [notice, pane] {
                         notice->hide();
                         notice->deleteLater();
                         pane->view()->setFocus(Qt::OtherFocusReason);
                     });
    qobject_cast<QVBoxLayout*>(pane->layout())->insertWidget(0, notice);
}
