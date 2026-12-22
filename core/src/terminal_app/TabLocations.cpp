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
    // The labels fit already. Qt would cut them again, to a text box that is narrower than the one
    // the kit draws in, so even short names would lose letters.
    tabs_->setElideMode(Qt::ElideNone);
    connect(reader_, &GitLocationReader::located, this, &TabLocations::showLocation);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, [this] {
        for (int index = 0; index < tabs_->count(); ++index)
            if (known_.contains(tabs_->widget(index)))
                update(tabs_->widget(index));
    });
}

TabLocations::~TabLocations() {
    for (const Tab& tab : std::as_const(known_))
        reader_->forget(tab.key);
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

TabLocations::Tab& TabLocations::tabFor(QWidget* page) {
    const auto known = known_.find(page);
    if (known != known_.end())
        return *known;
    connect(page, &QObject::destroyed, this, [this, page] {
        const auto closed = known_.constFind(page);
        if (closed != known_.cend()) {
            reader_->forget(closed->key);
            known_.erase(closed);
        }
    });
    Tab tab;
    tab.key = reader_->newKey();
    return *known_.insert(page, tab);
}

void TabLocations::setDirectory(QWidget* page, const QString& directory) {
    Tab& tab = tabFor(page);
    const QString path = QDir::cleanPath(directory);
    if (tab.facts.directory == path)
        return;
    tab.facts.directory = path;
    // Moving inside a checkout keeps its label until Git answers; leaving it does not.
    if (!isWithin(path, tab.facts.location.root))
        tab.facts.location = {};
    reader_->locate(tab.key, path);
    update(page);
}

void TabLocations::commandFinished(QWidget* page) {
    const auto tab = known_.constFind(page);
    if (tab != known_.cend() && !tab->facts.directory.isEmpty())
        reader_->locate(tab->key, tab->facts.directory);
}

void TabLocations::setShellTitle(QWidget* page, const QString& title, const bool ended) {
    Tab& tab = tabFor(page);
    tab.facts.shellTitle = title;
    tab.facts.ended = ended;
    update(page);
}

void TabLocations::setCustomTitle(QWidget* page, const QString& title) {
    tabFor(page).facts.customTitle = title.simplified();
    update(page);
}

QString TabLocations::directory(const QWidget* page) const {
    const auto tab = known_.constFind(page);
    return tab == known_.cend() ? QString() : tab->facts.directory;
}

TabLabel TabLocations::label(const QWidget* page) const {
    const auto tab = known_.constFind(page);
    return tab == known_.cend() ? TabLabel{} : tab->label;
}

void TabLocations::showLocation(const quint64 key, const GitLocation& location) {
    for (auto tab = known_.begin(); tab != known_.end(); ++tab) {
        if (tab->key != key)
            continue;
        // An answer for a folder the shell has left was already on its way.
        if (tab->facts.directory == location.path && !(tab->facts.location == location)) {
            tab->facts.location = location;
            update(const_cast<QWidget*>(tab.key()));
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

void TabLocations::update(QWidget* page) {
    const auto tab = known_.find(page);
    const int index = tabs_->indexOf(page);
    const TabLabel label = tabLabel(tab->facts, [this](const QString& text) { return fits(text); });
    if (index < 0 || label == tab->label)
        return;
    tab->label = label;
    tabs_->setTabText(index, label.text);
    tabs_->setTabToolTip(index, label.toolTip);
    tabs_->setTabIcon(index, label.dirty ? faifo::Icons::icon(QStringLiteral("dot")) : QIcon());
    tabs_->tabBar()->setAccessibleTabName(index, label.accessibleName);
    emit labelChanged(page);
}

} // namespace faifocode
