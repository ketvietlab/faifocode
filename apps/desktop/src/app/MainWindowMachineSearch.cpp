// ADR 0144 phase 3: Search and Quick Open in a machine window. The panel and Spotlight are the
// ones a This Mac window uses; only where files are listed and read differs.
#include "DaemonClient.h"
#include "app/MachineSearch.h"
#include "app/MainWindow.h"
#include "editor/EditorWidget.h"
#include "workspace/SearchPanel.h"
#include <QDir>
#include <QJsonArray>
#include <QSettings>
#include <QStatusBar>

#include <memory>

namespace faifocode {

namespace {

// The most files a machine's daemon lists for one search.
constexpr int maximumMachineFileLimit = 200'000;

QList<WorkspaceSearchMatch> matchesIn(const QJsonObject& item) {
    QList<WorkspaceSearchMatch> matches;
    for (const auto& value : item.value("matches").toArray()) {
        const auto match = value.toArray();
        matches.append({match.at(0).toInt(), match.at(1).toInt(), match.at(2).toInt(),
                        match.at(3).toString()});
    }
    return matches;
}

} // namespace

QString MainWindow::machineSearchUnavailableReason() const {
    if (!machine_.isRemote())
        return {};
    if (!machine_.daemon || !machine_.daemon->isReady())
        return tr("%1 is not connected.").arg(machine_.name);
    if (!MachineSearch::supportedBy(machine_.daemon))
        return tr("Update FaifoEngine on this machine.");
    return {};
}

int MainWindow::fullWorkspaceFileLimit() const {
    return machine_.isRemote() ? maximumMachineFileLimit : maximumWorkspaceFileLimit;
}

QString MainWindow::fullScanKey(const QString& root) const {
    // The same path on two machines is two folders.
    return machine_.isRemote() ? machine_.id + QLatin1Char(':') + root : root;
}

void MainWindow::startMachineSearch(const QString& root, const WorkspaceSearchOptions& options,
                                    const QRegularExpression& expression,
                                    const QHash<QString, QString>& openBuffers) {
    struct Progress final {
        // A file whose matches continue in the next item.
        WorkspaceSearchFileResult file;
        WorkspaceSearchSummary summary;
    };
    const QDir folder(root);
    QHash<QString, QString> openFiles;
    for (auto it = openBuffers.cbegin(); it != openBuffers.cend(); ++it) {
        const QString relative = folder.relativeFilePath(it.key());
        if (!relative.startsWith(QStringLiteral("../")) && !QDir::isAbsolutePath(relative))
            openFiles.insert(relative, it.value());
    }
    const auto progress = std::make_shared<Progress>();
    const auto report = [this, progress] {
        const auto file = std::exchange(progress->file, {});
        if (file.matches.isEmpty())
            return;
        ++progress->summary.fileCount;
        if (definitionSearch_)
            definitionResults_.append(file);
        else if (searchPanel_ != nullptr)
            searchPanel_->addFileResult(file);
    };
    const QJsonObject request{{"kind", "text"},
                              {"path", root},
                              {"maximum_files", workspaceFileLimit(root)},
                              {"query", options.query},
                              {"match_case", options.matchCase},
                              {"whole_word", options.wholeWord},
                              {"regex", options.regex},
                              {"include", options.includePatterns},
                              {"open_files", QJsonArray::fromStringList(openFiles.keys())}};
    machineTextSearch_->start(
        request,
        [progress, report, openFiles, expression, folder](const QJsonArray& items) {
            for (const auto& value : items) {
                const auto item = value.toObject();
                const QString relative = item.value("path").toString();
                const int remaining = defaultSearchMatchLimit - progress->summary.matchCount;
                if (remaining <= 0) {
                    progress->summary.truncated = true;
                    break;
                }
                // An open tab's text, saved or not, takes precedence over the file.
                auto matches = item.value("open").toBool()
                                   ? searchText(openFiles.value(relative), expression, remaining)
                                   : matchesIn(item);
                if (matches.size() > remaining) {
                    matches.resize(remaining);
                    progress->summary.truncated = true;
                }
                progress->summary.matchCount += static_cast<int>(matches.size());
                progress->file.path = folder.filePath(relative);
                progress->file.relativePath = relative;
                progress->file.matches.append(matches);
                if (!item.value("more").toBool())
                    report();
            }
        },
        [this, progress, report](const MachineSearch::Outcome& outcome) {
            report();
            auto summary = progress->summary;
            summary.truncated = summary.truncated || outcome.truncated || !outcome.error.isEmpty();
            const bool definition = definitionSearch_;
            if (definition && !outcome.error.isEmpty()) {
                finishWorkspaceSearch(summary, true);
                statusBar()->showMessage(outcome.error, 6000);
                return;
            }
            finishWorkspaceSearch(summary, false);
            if (definition || searchPanel_ == nullptr)
                return;
            // Incomplete results keep Replace All off (setResultsTruncated).
            if (!outcome.error.isEmpty())
                searchPanel_->setStatusText(
                    summary.matchCount == 0
                        ? outcome.error
                        : tr("%1 The results are incomplete.").arg(outcome.error));
            else if (outcome.timedOut)
                searchPanel_->setStatusText(
                    tr("The search took too long and stopped. Narrow it to see every result."));
            else if (summary.truncated && summary.matchCount == 0)
                searchPanel_->setStatusText(
                    tr("No results in the files searched. This folder has too many to search "
                       "them all."));
        });
}

void MainWindow::listMachineFiles(const QString& root) {
    if (!machineSearchUnavailableReason().isEmpty())
        return;
    workspaceIndexing_ = true;
    const int limit = workspaceFileLimit(root);
    const auto files = std::make_shared<WorkspaceFileList>();
    machineFileList_->start(
        {{"kind", "files"}, {"path", root}, {"maximum_files", limit}},
        [files](const QJsonArray& items) {
            for (const auto& item : items)
                files->relativePaths.append(item.toString());
        },
        [this, root, limit, files](const MachineSearch::Outcome& outcome) {
            if (!outcome.error.isEmpty()) {
                workspaceIndexing_ = false;
                statusBar()->showMessage(tr("Files: %1").arg(outcome.error), 6000);
                return;
            }
            // Only a list that reached the file limit grows by raising it.
            files->truncated = outcome.truncated && files->relativePaths.size() >= limit;
            // Queued: it may ask about a large folder, which must not hold up the connection.
            const quint64 generation = machineFileGeneration_;
            QMetaObject::invokeMethod(
                this,
                [this, root, files, generation] {
                    if (generation == machineFileGeneration_)
                        finishWorkspaceFileIndex(root, *files);
                },
                Qt::QueuedConnection);
        });
}

void MainWindow::resetMachineSearch() {
    const bool searching = searchPanel_ != nullptr && searchPanel_->isSearching();
    cancelWorkspaceSearch();
    definitionSearch_ = false;
    definitionResults_.clear();
    if (machineFileList_ != nullptr)
        machineFileList_->cancel();
    ++machineFileGeneration_;
    workspaceIndexing_ = false;
    workspaceFiles_.clear();
    workspaceFilesRoot_.clear();
    workspaceFilesTruncated_ = false;
    workspaceFilesIndexedAt_ = 0;
    if (searching || (searchPanel_ != nullptr && !searchPanel_->resultPaths().isEmpty())) {
        // The listed files belong to the folder that was left.
        searchPanel_->setSearching(false);
        searchPanel_->clearResults();
        searchPanel_->setStatusText(tr("The folder changed. Search again."));
    }
}

} // namespace faifocode
