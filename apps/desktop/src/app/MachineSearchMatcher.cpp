#include "app/MachineSearchMatcher.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QPointer>
#include <QThreadPool>

#include <optional>
#include <utility>

namespace faifocode {

struct MachineSearchMatcher::Job final {
    std::atomic_bool cancelled{false};
    Request request;

    // The worker's while `working`, otherwise the owner's.
    WorkspaceSearchFileResult file; // One whose matches continue in the next item.
    WorkspaceSearchSummary summary;

    // The owner's.
    WorkspaceSearchFileCallback onFile;
    FinishedCallback onFinished;
    QList<QJsonArray> pages;
    std::optional<MachineSearch::Outcome> outcome;
    WorkspaceSearchSummary delivered; // What onFile received; `summary` may be the worker's.
    bool working{false};

    QList<WorkspaceSearchFileResult> search(const QJsonArray& items);
};

namespace {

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

QList<WorkspaceSearchFileResult> MachineSearchMatcher::Job::search(const QJsonArray& items) {
    const QDir folder(request.root);
    QList<WorkspaceSearchFileResult> found;
    for (const auto& value : items) {
        if (cancelled)
            break;
        const auto item = value.toObject();
        const QString relative = item.value("path").toString();
        const int remaining = request.maximumMatches - summary.matchCount;
        if (remaining <= 0) {
            summary.truncated = true;
            break;
        }
        // An open tab's text, saved or not, takes precedence over the file. One match past the
        // limit is asked for, so that a tab with more than fit is known to be incomplete.
        auto matches = item.value("open").toBool()
                           ? searchText(request.openFiles.value(relative), request.expression,
                                        remaining + 1, &cancelled)
                           : matchesIn(item);
        if (matches.size() > remaining) {
            matches.resize(remaining);
            summary.truncated = true;
        }
        summary.matchCount += static_cast<int>(matches.size());
        file.path = folder.filePath(relative);
        file.relativePath = relative;
        file.matches.append(matches);
        if (item.value("more").toBool())
            continue;
        if (auto complete = std::exchange(file, {}); !complete.matches.isEmpty()) {
            ++summary.fileCount;
            found.append(std::move(complete));
        }
    }
    return found;
}

void MachineSearchMatcher::start(Request request, WorkspaceSearchFileCallback onFile,
                                 FinishedCallback onFinished) {
    cancel();
    job_ = std::make_shared<Job>();
    job_->request = std::move(request);
    job_->onFile = std::move(onFile);
    job_->onFinished = std::move(onFinished);
}

void MachineSearchMatcher::add(const QJsonArray& items) {
    if (!job_ || job_->outcome)
        return;
    job_->pages.append(items);
    work();
}

void MachineSearchMatcher::end(const MachineSearch::Outcome& outcome) {
    if (!job_ || job_->outcome)
        return;
    job_->outcome = outcome;
    work();
}

void MachineSearchMatcher::abort(const QString& error) {
    const auto job = std::exchange(job_, nullptr);
    if (!job)
        return;
    job->cancelled = true;
    auto summary = job->delivered;
    summary.truncated = true;
    job->onFinished(summary, {.error = error});
}

void MachineSearchMatcher::cancel() {
    if (const auto job = std::exchange(job_, nullptr))
        job->cancelled = true;
}

void MachineSearchMatcher::work() {
    const auto job = job_;
    if (job->working)
        return;
    if (job->pages.isEmpty()) {
        if (!job->outcome)
            return;
        job_.reset();
        // The search ended inside a file: what came of it still counts.
        if (!job->file.matches.isEmpty()) {
            ++job->summary.fileCount;
            const QPointer<MachineSearchMatcher> self(this);
            job->onFile(job->file);
            if (!self)
                return;
        }
        job->onFinished(job->summary, *job->outcome);
        return;
    }
    job->working = true;
    // The shared pool: the window can close without waiting for a slow line. Delivered through
    // the application, because this object may be gone by then.
    QThreadPool::globalInstance()->start(
        [self = QPointer<MachineSearchMatcher>(this), job, items = job->pages.takeFirst()] {
            auto found = job->search(items);
            if (job->cancelled)
                return;
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, job, found = std::move(found)] {
                    job->working = false;
                    for (const auto& file : found) {
                        // A callback may start another search or close the window.
                        if (!self || job->cancelled)
                            return;
                        ++job->delivered.fileCount;
                        job->delivered.matchCount += static_cast<int>(file.matches.size());
                        job->onFile(file);
                    }
                    if (self && !job->cancelled)
                        self->work();
                },
                Qt::QueuedConnection);
        });
}

} // namespace faifocode
