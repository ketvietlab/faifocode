// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionMemory.h"

#include <QDateTime>
#include <QSettings>

#include <algorithm>

namespace faifocode::attention {
namespace {

const QString sinceKey = QStringLiteral("attention/since");
const QString dismissedKey = QStringLiteral("attention/dismissed");
const QString commentsKey = QStringLiteral("attention/readComments");
// Sorts before every time.
const QString noComment = QStringLiteral("-");

QString latest(const QStringList& times) {
    const auto last = std::max_element(times.cbegin(), times.cend());
    return last == times.cend() ? noComment : *last;
}

} // namespace

Memory::Memory() {
    QSettings settings;
    since_ = settings.value(sinceKey).toLongLong();
    if (since_ <= 0) {
        since_ = QDateTime::currentMSecsSinceEpoch();
        settings.setValue(sinceKey, since_);
    }
    dismissedOrder_ = settings.value(dismissedKey).toStringList();
    dismissed_ = {dismissedOrder_.cbegin(), dismissedOrder_.cend()};
    // "owner/name#4 2026-12-20T10:00:00Z", oldest first.
    for (const QString& line : settings.value(commentsKey).toStringList()) {
        const QString pullRequest = line.section(u' ', 0, 0);
        const QString time = line.section(u' ', 1);
        if (pullRequest.isEmpty() || time.isEmpty() || read_.contains(pullRequest))
            continue;
        read_.insert(pullRequest, time);
        readOrder_.append(pullRequest);
    }
}

bool Memory::dismiss(const QString& fact) {
    if (fact.isEmpty() || dismissed_.contains(fact))
        return false;
    dismissed_.insert(fact);
    dismissedOrder_.append(fact);
    while (dismissedOrder_.size() > kMaximumDismissed)
        dismissed_.remove(dismissedOrder_.takeFirst());
    QSettings().setValue(dismissedKey, dismissedOrder_);
    return true;
}

bool Memory::restore(const QStringList& facts) {
    bool restored = false;
    for (const QString& fact : facts) {
        if (!dismissed_.remove(fact))
            continue;
        dismissedOrder_.removeOne(fact);
        restored = true;
    }
    if (restored)
        QSettings().setValue(dismissedKey, dismissedOrder_);
    return restored;
}

int Memory::newComments(const QString& pullRequest, const QStringList& times) const {
    const auto read = read_.constFind(pullRequest);
    if (read == read_.cend())
        return 0;
    return static_cast<int>(std::count_if(times.cbegin(), times.cend(),
                                          [&read](const QString& time) { return time > *read; }));
}

void Memory::meetComments(const QString& pullRequest, const QStringList& times) {
    if (pullRequest.isEmpty() || read_.contains(pullRequest))
        return;
    read_.insert(pullRequest, latest(times));
    readOrder_.append(pullRequest);
    while (readOrder_.size() > kMaximumPullRequests)
        read_.remove(readOrder_.takeFirst());
    saveComments();
}

bool Memory::readComments(const QString& pullRequest, const QStringList& times) {
    const QString time = latest(times);
    const auto read = read_.find(pullRequest);
    if (read == read_.end() || time <= *read)
        return false;
    *read = time;
    saveComments();
    return true;
}

void Memory::saveComments() {
    QStringList lines;
    lines.reserve(readOrder_.size());
    for (const QString& pullRequest : std::as_const(readOrder_))
        lines.append(pullRequest + u' ' + read_.value(pullRequest));
    QSettings().setValue(commentsKey, lines);
}

} // namespace faifocode::attention
