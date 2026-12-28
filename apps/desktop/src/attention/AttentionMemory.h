// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

namespace faifocode::attention {

// What the user already put away on this computer: failures dismissed, and pull request comments
// read. It holds identities and times only, is bounded, and changes nothing at the source.
class Memory final {
  public:
    Memory();

    // Jobs that ended before Attention first ran are history, not news.
    [[nodiscard]] qint64 since() const { return since_; }
    [[nodiscard]] bool dismissed(const QString& fact) const { return dismissed_.contains(fact); }
    // True when it changed something.
    bool dismiss(const QString& fact);
    // Brings failures back, as Undo does.
    bool restore(const QStringList& facts);

    // Comments later than the last ones read; none for a pull request seen for the first time.
    [[nodiscard]] int newComments(const QString& pullRequest, const QStringList& times) const;
    // Takes the comments a pull request has when it is first seen as read.
    void meetComments(const QString& pullRequest, const QStringList& times);
    bool readComments(const QString& pullRequest, const QStringList& times);

    static constexpr int kMaximumDismissed = 500;
    static constexpr int kMaximumPullRequests = 300;

  private:
    void saveComments();

    qint64 since_{0};
    QStringList dismissedOrder_;
    QSet<QString> dismissed_;
    // Pull request to the time of its last read comment (UTC ISO 8601), or "-" for none yet.
    QHash<QString, QString> read_;
    QStringList readOrder_;
};

} // namespace faifocode::attention
