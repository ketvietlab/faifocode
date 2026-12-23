#include "terminal_app/resume/TerminalResume.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/panes/PaneNotice.h"
#include "terminal_app/resume/ResumeSettings.h"

#include <QDateTime>
#include <QDir>
#include <QLocale>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

bool wantsText(const QString& profileId) {
    return TerminalProfileStore::shared().profile(profileId).restoreScrollback;
}

QString divider() {
    return QStringLiteral("──── Session restored · %1 ────")
        .arg(QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat));
}

} // namespace

TerminalResume::TerminalResume(TerminalWindows& windows, const QString& directory, QObject* parent)
    : QObject(parent), windows_(windows), files_(directory) {
    arrangementTimer_.setSingleShot(true);
    arrangementTimer_.setInterval(arrangementDelayMs);
    connect(&arrangementTimer_, &QTimer::timeout, this, &TerminalResume::saveArrangement);
    snapshotTimer_.setTimerType(Qt::VeryCoarseTimer);
    snapshotTimer_.setInterval(snapshotIntervalMs);
    connect(&snapshotTimer_, &QTimer::timeout, this, &TerminalResume::takeSnapshot);
    nextText_.setSingleShot(true);
    connect(&nextText_, &QTimer::timeout, this, &TerminalResume::saveNextText);
    settled_.setSingleShot(true);
    settled_.setInterval(settledMs);
    connect(&settled_, &QTimer::timeout, this, [this] { files_.endRestoring(); });
    connect(&windows_, &TerminalWindows::opened, this, &TerminalResume::follow);
    connect(&ResumeSettings::shared(), &ResumeSettings::changed, this,
            &TerminalResume::settingChanged);
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            &TerminalResume::dropUnwantedTexts);
}

void TerminalResume::openAtLaunch() {
    const QList<TerminalWindow*> requested = windows_.windows(); // For files from Finder.
    ResumeFiles::Layout layout;
    const bool on = ResumeSettings::isOn();
    const bool mine = on && files_.lock();
    if (mine)
        layout = files_.readLayout();
    undecided_ = layout.result == ResumeFiles::Result::Read && files_.restoringWasCutShort();

    if (layout.result == ResumeFiles::Result::Read && !undecided_) {
        open(layout);
        if (!requested.isEmpty()) {
            requested.constLast()->raise();
            requested.constLast()->activateWindow();
        }
    } else {
        windows_.openAtLaunch();
    }

    if (undecided_) {
        if (TerminalTab* pane = windows_.windows().constLast()->currentTab())
            showPaneNotice(pane, QStringLiteral("resumeCrashNotice"),
                           QStringLiteral("Your windows were not reopened"),
                           QStringLiteral("FaifoTerm closed while it was opening them the last "
                                          "time. Discarding deletes the saved windows and their "
                                          "text."),
                           {{QStringLiteral("Discard"), [this] { discard(); }},
                            {QStringLiteral("Reopen Windows"), [this] { reopen(); }}});
    } else if (layout.result == ResumeFiles::Result::Newer) {
        report(QStringLiteral("resumeNewerNotice"),
               QStringLiteral("Your windows were not reopened"),
               QStringLiteral("A newer FaifoTerm saved them. This version leaves them as they are "
                              "and does not save its own windows."));
    } else if (layout.result == ResumeFiles::Result::Damaged) {
        report(QStringLiteral("resumeDamagedNotice"),
               QStringLiteral("The saved windows could not be read"),
               QStringLiteral("The file was damaged, so FaifoTerm started without them."));
    }

    // What is left when Resume could not delete it before, or cannot be read.
    if ((!on || layout.result == ResumeFiles::Result::Damaged) && !files_.removeAll())
        reportDeletionFailure();
    if (mine && !undecided_ && layout.result != ResumeFiles::Result::Newer)
        startSaving();
}

void TerminalResume::reopen() {
    if (!std::exchange(undecided_, false))
        return;
    const ResumeFiles::Layout layout = files_.readLayout();
    if (layout.result == ResumeFiles::Result::Read)
        open(layout);
    startSaving();
}

void TerminalResume::discard() {
    if (!std::exchange(undecided_, false))
        return;
    dropEverything();
    startSaving();
}

void TerminalResume::open(const ResumeFiles::Layout& layout) {
    files_.beginRestoring();
    damagedTexts_ = 0;
    QSet<QString> ids;
    windows_.openArrangement(
        layout.arrangement, [&](TerminalWindow* window, const TerminalWindowLayout& saved) {
            TerminalArrangement one;
            one.windows.append(saved);
            QStringList texts;
            one.changePanes([&](const TerminalPaneSpec& pane) { texts.append(pane.savedText); });
            const QList<TerminalTab*> panes = window->panes();
            for (qsizetype index = 0; index < std::min(panes.size(), texts.size()); ++index) {
                if (texts.at(index).isEmpty())
                    continue;
                ids.insert(texts.at(index));
                restoreText(panes.at(index), texts.at(index));
            }
        });
    if (!files_.removeOthers(ids))
        reportDeletionFailure();
    settled_.start();
    if (damagedTexts_ > 0 || layout.incomplete)
        report(
            QStringLiteral("resumeDamagedNotice"),
            QStringLiteral("Some of what was saved could not be read"),
            layout.incomplete
                ? QStringLiteral("The file was damaged, so not every window was reopened.")
            : damagedTexts_ == 1
                ? QStringLiteral("The text of one terminal was damaged, so it opened without it.")
                : QStringLiteral("The text of %1 terminals was damaged, so they opened without "
                                 "it.")
                      .arg(damagedTexts_));
}

void TerminalResume::restoreText(TerminalTab* pane, const QString& id) {
    TerminalText text;
    const ResumeFiles::Result result =
        wantsText(pane->profileId()) ? files_.readText(id, text) : ResumeFiles::Result::Damaged;
    if (result == ResumeFiles::Result::Damaged) {
        if (wantsText(pane->profileId()))
            ++damagedTexts_;
        if (!files_.removeText(id))
            reportDeletionFailure();
        return;
    }
    // It keeps its name, so that what is saved stays right until it is saved again.
    Saved& entry = saved(pane);
    entry.id = id;
    entry.hasFile = result == ResumeFiles::Result::Read;
    pane->setTextBeforeStart(std::move(text), divider());
}

void TerminalResume::startSaving() {
    saving_ = true;
    savedLayout_.clear();
    snapshotTimer_.start();
    arrangementTimer_.start();
}

void TerminalResume::follow(TerminalWindow* window) {
    quitClosedAll_ = false;
    connect(window, &TerminalWindow::arrangementChanged, this, [this] {
        dropUnwantedTexts(); // Another profile was chosen for a pane.
        if (saving_ && !quitting_)
            arrangementTimer_.start();
    });
    connect(window, &TerminalWindow::closed, this, &TerminalResume::saveArrangement);
}

TerminalResume::Saved& TerminalResume::saved(TerminalTab* pane) {
    const auto known = panes_.find(pane);
    if (known != panes_.end())
        return *known;
    connect(&pane->session(), &TerminalSession::scrollbackCleared, this,
            [this, pane] { forgetText(pane); });
    connect(pane, &QObject::destroyed, this, [this, pane] {
        const Saved closed = panes_.take(pane);
        // The windows that close because the app quits are the ones to open again.
        if (closed.hasFile && !quitting_ && !files_.removeText(closed.id))
            reportDeletionFailure();
    });
    return *panes_.insert(pane, Saved{ResumeFiles::newId(), {}, 0, false});
}

bool TerminalResume::maySave() {
    if (!saving_ || quitting_)
        return false;
    if (ResumeSettings::isOn())
        return true;
    dropEverything();
    return false;
}

TerminalArrangement TerminalResume::arrangement() {
    TerminalArrangement now;
    QList<TerminalTab*> panes;
    for (const TerminalWindow* window : windows_.windows()) {
        TerminalWindowLayout layout = window->savedLayout();
        if (layout.tabs.isEmpty()) // It is closing.
            continue;
        if (window->isActiveWindow())
            now.front = static_cast<int>(now.windows.size());
        now.windows.append(std::move(layout));
        panes.append(window->panes());
    }
    qsizetype next = 0;
    now.changePanes([&](TerminalPaneSpec& pane) { pane.savedText = saved(panes.at(next++)).id; });
    if (!now.fitsLimits()) // The first windows are better than none.
        now = TerminalArrangement::fromJson(now.toJson());
    arrangedIds_.clear();
    now.changePanes([this](const TerminalPaneSpec& pane) { arrangedIds_.insert(pane.savedText); });
    return now;
}

QList<TerminalTab*> TerminalResume::savedPanes() const {
    // Also the profiles as another FaifoTerm may have changed them.
    const TerminalProfileStore stored;
    QList<TerminalTab*> panes;
    for (auto pane = panes_.cbegin(); pane != panes_.cend(); ++pane)
        if (arrangedIds_.contains(pane->id) && wantsText(pane.key()->profileId()) &&
            stored.profile(pane.key()->profileId()).restoreScrollback)
            panes.append(pane.key());
    return panes;
}

void TerminalResume::takeSnapshot() {
    if (!maySave())
        return;
    static_cast<void>(arrangement()); // Knows the panes that were opened since.
    queue_ = savedPanes();
    nextText_.start(0);
}

void TerminalResume::saveNextText() {
    if (!maySave())
        return;
    const qsizetype limit = ResumeFiles::textLimit(arrangedIds_.size());
    while (!queue_.isEmpty()) {
        TerminalTab* pane = queue_.takeFirst();
        if (panes_.contains(pane) && wantsText(pane->profileId()) && saveText(pane, limit)) {
            nextText_.start(0);
            return;
        }
    }
    saveArrangement();
}

bool TerminalResume::saveText(TerminalTab* pane, const qsizetype limit) {
    Saved& entry = saved(pane);
    const quint64 revision = pane->session().textRevision();
    const bool isSaved = entry.revision == revision && entry.limit <= limit &&
                         (!entry.hasFile || files_.hasText(entry.id));
    if (pane->textIsWaiting() || isSaved)
        return false;
    const TerminalText text = pane->session().savedText(limit);
    if (text.lines.isEmpty()) {
        forgetText(pane);
    } else if (files_.writeText(entry.id, text)) {
        entry.hasFile = true;
    } else {
        report(QStringLiteral("resumeWriteNotice"),
               QStringLiteral("Your windows could not be saved"),
               QStringLiteral("If FaifoTerm closes now, it may not reopen them as they are. It "
                              "will try again. The disk may be full."));
        return true;
    }
    entry.revision = revision;
    entry.limit = limit;
    // It may have been turned off elsewhere just before the file was written.
    if (!ResumeSettings::isOn())
        dropEverything();
    return true;
}

void TerminalResume::saveArrangement() {
    if (!maySave())
        return;
    arrangementTimer_.stop();
    const TerminalArrangement now = arrangement();
    if (now.windows.isEmpty()) {
        if (!quitClosedAll_) // The user closed them, so none opens the next time.
            dropEverything();
        return;
    }
    const QByteArray content = ResumeFiles::layoutContent(now);
    if (content != savedLayout_ || !files_.hasLayout()) {
        if (!files_.writeLayout(content)) {
            report(QStringLiteral("resumeWriteNotice"),
                   QStringLiteral("Your windows could not be saved"),
                   QStringLiteral("If FaifoTerm closes now, it may not reopen them as they are. "
                                  "It will try again. The disk may be full."));
            return;
        }
        savedLayout_ = content;
    }
    if (!ResumeSettings::isOn()) {
        dropEverything();
        return;
    }
    QSet<QString> kept;
    for (const Saved& entry : std::as_const(panes_))
        if (entry.hasFile && arrangedIds_.contains(entry.id))
            kept.insert(entry.id);
    if (!files_.removeOthers(kept))
        reportDeletionFailure();
}

void TerminalResume::saveBeforeQuit() {
    if (quitting_)
        return;
    if (maySave()) {
        nextText_.stop();
        static_cast<void>(arrangement());
        const qsizetype limit = ResumeFiles::textLimit(arrangedIds_.size());
        for (TerminalTab* pane : savedPanes())
            saveText(pane, limit);
        saveArrangement();
    }
    if (settled_.isActive()) {
        settled_.stop();
        files_.endRestoring();
    }
    quitting_ = true;
    arrangementTimer_.stop();
}

void TerminalResume::quitCancelled() {
    if (!std::exchange(quitting_, false))
        return;
    // Windows that closed before one refused are not open any more, and their text goes. When all
    // did, what was saved stays until a window opens.
    quitClosedAll_ = arrangement().windows.isEmpty();
    savedLayout_.clear();
    saveArrangement();
}

void TerminalResume::forgetText(TerminalTab* pane) {
    const auto entry = panes_.find(pane);
    if (entry == panes_.end() || !std::exchange(entry->hasFile, false))
        return;
    entry->revision.reset();
    if (!files_.removeText(entry->id)) // The next write of the arrangement tries again.
        reportDeletionFailure();
}

void TerminalResume::dropUnwantedTexts() {
    const auto& profiles = TerminalProfileStore::shared().profiles();
    if (std::all_of(profiles.begin(), profiles.end(),
                    [](const TerminalProfile& profile) { return profile.restoreScrollback; }))
        return;
    const QList<TerminalTab*> known = panes_.keys();
    for (TerminalTab* pane : known)
        if (!wantsText(pane->profileId()))
            forgetText(pane);
    if (saving_)
        return;
    // Another process saves, or the user has not decided: what is saved is only known on disk.
    files_.readLayout().arrangement.changePanes([this](const TerminalPaneSpec& pane) {
        if (!wantsText(pane.profileId) && !files_.removeText(pane.savedText))
            reportDeletionFailure();
    });
}

void TerminalResume::dropEverything() {
    savedLayout_.clear();
    for (Saved& entry : panes_) {
        entry.hasFile = false;
        entry.revision.reset();
    }
    if (!files_.removeAll())
        reportDeletionFailure();
}

void TerminalResume::settingChanged(const bool on) {
    if (on) {
        if (!saving_ && files_.lock())
            startSaving();
        else if (saving_)
            arrangementTimer_.start();
        return;
    }
    undecided_ = false;
    queue_.clear();
    settled_.stop();
    dropEverything();
}

void TerminalResume::report(const QString& name, const QString& title, const QString& text) {
    const QList<TerminalWindow*> open = windows_.windows();
    if (open.isEmpty() || reported_.contains(name))
        return;
    const auto active = std::find_if(open.begin(), open.end(), [](const TerminalWindow* window) {
        return window->isActiveWindow();
    });
    TerminalTab* pane = (active == open.end() ? open.constLast() : *active)->currentTab();
    if (pane == nullptr)
        return;
    reported_.insert(name);
    showPaneNotice(pane, name, title, text);
}

void TerminalResume::reportDeletionFailure() {
    report(QStringLiteral("resumeDeleteNotice"), QStringLiteral("Saved text could not be deleted"),
           QStringLiteral("Delete the folder %1 yourself to remove it.")
               .arg(QDir::toNativeSeparators(files_.directory())));
}

} // namespace faifocode
