// How a TerminalWindow is saved and opened again.
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindowLayout.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QScreen>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

// The file may have been edited, so a path that is not absolute is not looked up either.
bool canOpenFolder(const QString& path) {
    const QFileInfo info(path);
    return info.isAbsolute() && info.isDir() && info.isExecutable();
}

// Says above the pane's text that it is not where it was saved. It stays until it is dismissed.
void showLostFolder(TerminalTab* pane, const QString& folder) {
    auto* notice = new QWidget(pane);
    notice->setObjectName(QStringLiteral("lostFolderNotice"));
    const int margin = qRound(faifo::Appearance::instance().scaled(8));
    auto* margins = new QVBoxLayout(notice);
    margins->setContentsMargins(margin, margin, margin, 0);
    auto* banner =
        new faifo::Banner(faifo::BannerTone::Warning, QStringLiteral("The saved folder is gone"),
                          QStringLiteral("%1 could not be opened, so this is your home folder.")
                              .arg(terminalTitleText(folder, 200)));
    margins->addWidget(banner);
    QObject::connect(banner->setAction(QStringLiteral("Dismiss")), &QAbstractButton::clicked, pane,
                     [notice, pane] {
                         notice->hide();
                         notice->deleteLater();
                         pane->view()->setFocus(Qt::OtherFocusReason);
                     });
    qobject_cast<QVBoxLayout*>(pane->layout())->insertWidget(0, notice);
}

} // namespace

TerminalWindow::TerminalWindow(const TerminalWindowLayout& saved, SecureKeyboardEntry* secureEntry,
                               QWidget* parent)
    : TerminalWindow(secureEntry, parent) {
    customTitle_ = terminalTitleText(saved.customTitle);
    for (const TerminalTabLayout& tab : saved.tabs) {
        TerminalPaneTree panes = tab.panes;
        QHash<qsizetype, QString> lost; // By place in reading order.
        const QList<int> ids = panes.panes();
        for (qsizetype index = 0; index < ids.size(); ++index) {
            TerminalPaneSpec spec = panes.spec(ids.at(index));
            if (canOpenFolder(spec.directory))
                continue;
            if (!spec.directory.isEmpty())
                lost.insert(index, spec.directory);
            spec.directory = QDir::homePath();
            panes.setSpec(ids.at(index), spec);
        }
        TerminalPaneArea* area = insertTab(std::move(panes));
        area->setTitleSettings(tab.title);
        const QList<TerminalTab*> opened = area->panes();
        for (const auto& [index, folder] : lost.asKeyValueRange())
            showLostFolder(opened.at(index), folder);
    }
    if (tabs_->count() == 0)
        addTab({});
    tabs_->setCurrentIndex(qBound(0, saved.currentTab, tabs_->count() - 1));
    // Every session takes the focus when it starts, also one behind another tab, and they all
    // start before this runs.
    QTimer::singleShot(0, this, [this] {
        if (TerminalTab* tab = currentTab())
            tab->view()->setFocus(Qt::OtherFocusReason);
    });
}

TerminalWindowLayout TerminalWindow::savedLayout() const {
    TerminalWindowLayout saved;
    saved.state = isFullScreen()  ? TerminalWindowLayout::State::FullScreen
                  : isMaximized() ? TerminalWindowLayout::State::Maximized
                                  : TerminalWindowLayout::State::Normal;
    const QRect before = normalGeometry();
    saved.geometry = saved.state == TerminalWindowLayout::State::Normal || !before.isValid()
                         ? geometry()
                         : before;
    saved.screen = {screen()->name(), screen()->availableGeometry()};
    saved.customTitle = customTitle_;
    saved.currentTab = tabs_->currentIndex();
    for (int index = 0; index < tabs_->count(); ++index) {
        const TerminalPaneArea* area = panesAt(index);
        TerminalPaneTree layout = area->layout();
        const QList<int> ids = layout.panes();
        const QList<TerminalTab*> panes = area->panes();
        for (qsizetype pane = 0; pane < ids.size(); ++pane) {
            TerminalPaneSpec spec = layout.spec(ids.at(pane));
            // Where the shell is now, when it says so and is on this computer (#602).
            if (const QString now = panes.at(pane)->session().currentDirectory(); !now.isEmpty())
                spec.directory = now;
            layout.setSpec(ids.at(pane), spec);
        }
        saved.tabs.append({std::move(layout), area->titleSettings()});
    }
    return saved;
}

} // namespace faifocode
