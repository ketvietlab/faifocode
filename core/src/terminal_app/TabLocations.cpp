#include "terminal_app/TabLocations.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"

#include <QApplication>
#include <QDir>
#include <QFontMetricsF>
#include <QIcon>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>

namespace faifocode {
namespace {

// A long branch must not push the other tabs out of the strip.
constexpr qreal widestText = 260;

// Compares text only: asking the file system here could block on the very disk that is slow.
bool isWithin(const QString& path, const QString& root) {
    return !root.isEmpty() &&
           (path == root ||
            path.startsWith(root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')));
}

} // namespace

TabLocations::TabLocations(QTabWidget* tabs, GitLocationReader* reader, QObject* parent)
    : QObject(parent), tabs_(tabs), reader_(reader) {
    clock_.start();
    // The labels fit already. Qt would cut them again, to a text box that is narrower than the one
    // the kit draws in, so even short names would lose letters.
    tabs_->setElideMode(Qt::ElideNone);
    connect(reader_, &GitLocationReader::located, this, &TabLocations::showLocation);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, [this] {
        for (int index = 0; index < tabs_->count(); ++index)
            update(index);
    });
}

TabLocations::~TabLocations() {
    for (const Pane& pane : std::as_const(panes_))
        reader_->forget(pane.key);
}

GitLocationReader* TabLocations::sharedReader() {
    static const QString name = QStringLiteral("terminalGitLocations");
    auto* reader = qApp->findChild<GitLocationReader*>(name, Qt::FindDirectChildrenOnly);
    if (reader == nullptr) {
        reader = new GitLocationReader(qApp);
        reader->setObjectName(name);
    }
    return reader;
}

TabLocations::Pane& TabLocations::paneFor(QWidget* pane) {
    const auto known = panes_.find(pane);
    if (known != panes_.end())
        return *known;
    connect(pane, &QObject::destroyed, this, [this, pane] {
        const auto closed = panes_.constFind(pane);
        if (closed != panes_.cend()) {
            reader_->forget(closed->key);
            delete closed->wait;
            panes_.erase(closed);
        }
    });
    Pane added;
    added.key = reader_->newKey();
    added.wait = new QTimer(this);
    added.wait->setSingleShot(true);
    // The default may fire 5% late, which would break the promised longest wait.
    added.wait->setTimerType(Qt::PreciseTimer);
    connect(added.wait, &QTimer::timeout, this, [this, pane] {
        if (const auto waiting = panes_.find(pane); waiting != panes_.end())
            ask(*waiting);
    });
    return *panes_.insert(pane, added);
}

TabLocations::Tab& TabLocations::tabFor(QWidget* page) {
    const auto known = known_.find(page);
    if (known != known_.end())
        return *known;
    connect(page, &QObject::destroyed, this, [this, page] { known_.remove(page); });
    return *known_.insert(page, {});
}

void TabLocations::setDirectory(QWidget* pane, const QString& directory) {
    Pane& known = paneFor(pane);
    const QString path = QDir::cleanPath(directory);
    if (known.facts.directory == path)
        return;
    known.facts.directory = path;
    // Moving inside a checkout keeps its label until Git answers; leaving it does not.
    // The shell can name a checkout through a symbolic link, while Git names what it leads to.
    const GitLocation& last = known.facts.location;
    if (!isWithin(path, last.root) && !isWithin(path, last.enteredRoot))
        known.facts.location = {};
    known.wait->stop();
    known.pace.folderChanged(now());
    reader_->locate(known.key, path);
    updateTabOf(pane);
}

void TabLocations::commandFinished(QWidget* pane) {
    const auto known = panes_.find(pane);
    if (known != panes_.end() && !known->facts.directory.isEmpty())
        askAfter(*known, known->pace.commandFinished(now()));
}

void TabLocations::ask(Pane& pane) {
    pane.pace.asked(now());
    reader_->locate(pane.key, pane.facts.directory);
}

void TabLocations::askAfter(Pane& pane, const std::optional<LocationPace::Time> wait) {
    if (!wait)
        return;
    if (*wait == LocationPace::Time::zero())
        ask(pane);
    else
        pane.wait->start(*wait);
}

void TabLocations::setTitle(QWidget* pane, const QString& title, const bool ended) {
    Pane& known = paneFor(pane);
    known.facts.title = title;
    known.facts.ended = ended;
    updateTabOf(pane);
}

void TabLocations::showPane(QWidget* page, QWidget* pane) {
    tabFor(page).pane = pane;
    update(tabs_->indexOf(page));
}

void TabLocations::setTitleChosen(QWidget* page, const bool chosen) {
    tabFor(page).titleChosen = chosen;
    update(tabs_->indexOf(page));
}

void TabLocations::setNotice(QWidget* page, const QString& notice) {
    Tab& tab = tabFor(page);
    if (tab.notice == notice)
        return;
    tab.notice = notice;
    updateAccessibleName(tabs_->indexOf(page), tab);
}

QString TabLocations::directory(const QWidget* page) const {
    return panes_.value(known_.value(page).pane).facts.directory;
}

TabLabel TabLocations::label(const QWidget* page) const { return known_.value(page).label; }

void TabLocations::showLocation(const quint64 key, const GitLocation& location) {
    for (auto pane = panes_.begin(); pane != panes_.end(); ++pane) {
        if (pane->key != key)
            continue;
        // An answer for a folder the shell has left was already on its way.
        if (pane->facts.directory != location.path)
            return;
        askAfter(*pane, pane->pace.answered(now()));
        if (!(pane->facts.location == location)) {
            pane->facts.location = location;
            updateTabOf(pane.key());
        }
        return;
    }
}

bool TabLocations::fits(const QString& text) const {
    // The font the kit draws tabs in.
    const auto& appearance = faifo::Appearance::instance();
    QFont font = tabs_->tabBar()->font();
    font.setPixelSize(
        qRound(appearance.scaled(faifo::tabRecipe(true, {}, appearance.theme()).fontPixels)));
    return QFontMetricsF(font).horizontalAdvance(text) <= appearance.scaled(widestText);
}

void TabLocations::updateTabOf(const QWidget* pane) {
    for (int index = 0; index < tabs_->count(); ++index) {
        if (known_.value(tabs_->widget(index)).pane == pane) {
            update(index);
            return;
        }
    }
}

void TabLocations::update(const int index) {
    QWidget* page = tabs_->widget(index);
    const auto tab = known_.find(page);
    if (tab == known_.end())
        return;
    const auto pane = panes_.constFind(tab->pane);
    if (pane == panes_.cend())
        return;
    TabFacts facts = pane->facts;
    facts.titleChosen = tab->titleChosen;
    const TabLabel label = tabLabel(facts, [this](const QString& text) { return fits(text); });
    if (label == tab->label)
        return;
    tab->label = label;
    tabs_->setTabText(index, label.text);
    tabs_->setTabToolTip(index, label.toolTip);
    tabs_->setTabIcon(index, label.dirty ? faifo::Icons::icon(QStringLiteral("dot")) : QIcon());
    updateAccessibleName(index, *tab);
    emit labelChanged(page);
}

void TabLocations::updateAccessibleName(const int index, const Tab& tab) {
    const QString& name = tab.label.accessibleName;
    tabs_->tabBar()->setAccessibleTabName(
        index, tab.notice.isEmpty() ? name : QStringLiteral("%1. %2").arg(name, tab.notice));
}

} // namespace faifocode
