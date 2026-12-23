#include "atlas/AtlasTab.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "machine/MachineAtlasCopies.h"

#include <QLabel>
#include <QLocale>
#include <QStackedWidget>
#include <QWebView>

// The part of the tab for an Atlas on a Linux machine: it shows a copy of the bundle, and says
// when that may differ from the machine.

namespace faifocode {

void AtlasTab::retry() {
    if (copy_ && waitingForCopy_)
        copy_->refresh();
    launch();
}

QString AtlasTab::servedDirectory() const { return copy_ ? copy_->folder() : atlas_.directory; }

void AtlasTab::useCopyOf(const AtlasDescriptor& atlas) {
    if (copy_ && copy_->id() == atlas.atlasId())
        return;
    copyReload_.stop();
    waitingForCopy_ = false;
    if (copy_) {
        disconnect(copy_.get(), nullptr, this, nullptr);
        process_.stop(); // It serves the folder that may go away now.
        copy_.reset();
    }
    if (atlas.onMachine()) {
        copy_ = MachineAtlasCopies::instance()->open(atlas);
        connect(copy_.get(), &MachineAtlasCopy::changed, this, &AtlasTab::copyChanged);
        connect(copy_.get(), &MachineAtlasCopy::contentChanged, this, [this] {
            // A manifest that is not valid yet keeps the preview as it is.
            const bool valid = !copy_->served().path.isEmpty();
            lastValidNotice_->setVisible(!valid && browser_);
            if (valid && reloadsCopy_ && !waitingForCopy_)
                copyReload_.start();
        });
    }
    updateCopyNotice();
}

void AtlasTab::copyChanged() {
    if (waitingForCopy_ && !deferred_) {
        if (copy_->ready() && !copy_->served().path.isEmpty())
            launch();
        else
            showCopyProgress();
    }
    updateCopyNotice();
}

void AtlasTab::showCopyProgress() {
    const auto problem = copy_->problem();
    const bool copying = problem.isEmpty();
    locate_->hide();
    retry_->setVisible(!copying);
    QString text = problem;
    if (copying && copy_->totalFiles() > 0)
        text = tr("Copying %1 from %2: %3 of %4 files")
                   .arg(atlas_.title, atlas_.machineName)
                   .arg(copy_->copiedFiles())
                   .arg(copy_->totalFiles());
    else if (copying)
        text = tr("Reading %1 on %2...").arg(atlas_.title, atlas_.machineName);
    status_->setText(text);
    pages_->setCurrentWidget(messagePage_);
}

// Says when the preview may differ from the machine. The page itself does while there is no copy.
void AtlasTab::updateCopyNotice() {
    QString title;
    QString message;
    auto tone = faifo::BannerTone::Info;
    bool refresh = false;
    if (copy_ && copy_->ready() && !waitingForCopy_) {
        const auto copied = tr("This is a copy from %1.")
                                .arg(QLocale().toString(copy_->copiedAt(), QLocale::ShortFormat));
        const auto status = copy_->status();
        if (status != MachineAtlasCopy::Status::Copying && !copy_->problem().isEmpty()) {
            title = copy_->problem();
            message = copied;
            tone = faifo::BannerTone::Warning;
            refresh = status != MachineAtlasCopy::Status::Offline;
        } else if (!copy_->followed()) {
            title = tr("Changes on %1 do not show by themselves.").arg(atlas_.machineName);
            message = copied;
            refresh = true;
        } else if (copy_->leftOut() > 0) {
            title = tr("Some entries of this Atlas are not shown.");
            message = tr("Links and special files are not copied: %1").arg(copy_->leftOut());
        }
    }
    copyNotice_->setVisible(!title.isEmpty());
    if (title.isEmpty())
        return;
    copyNotice_->setTone(tone);
    copyNotice_->setTitle(title);
    copyNotice_->setMessage(message);
    copyNotice_->action()->setVisible(refresh);
}

// The library of a machine says while it loads, and why it could not.
void AtlasTab::updateMachineLibrary(const bool hasAtlases) {
    if (!index_->onMachine())
        return;
    const bool failed = !index_->error().isEmpty();
    const bool partial = index_->isPartial();
    const auto notAll =
        tr("Not all Atlases in this worktree on %1 are listed.").arg(index_->machineName());
    if (auto* footnote = picker_->findChild<QLabel*>(QStringLiteral("atlasLibraryFootnote")))
        footnote->setText(failed ? index_->error()
                          : partial
                              ? notAll
                              : tr("Bundles in this worktree on %1").arg(index_->machineName()));
    if (hasAtlases)
        return;
    const bool loaded = index_->isLoaded() && !failed;
    if (auto* title = picker_->findChild<QLabel*>(QStringLiteral("atlasEmptyTitle")))
        title->setText(failed    ? tr("The Atlases could not be read.")
                       : partial ? tr("This list is not complete.")
                       : loaded  ? tr("Your first idea is waiting.")
                                 : tr("Reading Atlases on %1...").arg(index_->machineName()));
    empty_->setText(failed    ? index_->error()
                    : partial ? notAll
                    : loaded ? tr("Describe what you want to build. Your Agent will create screens "
                                  "and interactive flows in this workspace.")
                             : QString{});
    if (auto* create = picker_->findChild<QWidget*>(QStringLiteral("atlasEmptyCreateButton")))
        create->setVisible(loaded);
}

} // namespace faifocode
