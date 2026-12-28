// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace faifocode::attention {

// The pull request comments the user already read on this computer. It holds identities and times
// only, is bounded, and changes nothing at the source.
class Memory final {
  public:
    Memory();

    // Comments later than the last ones read; none for a pull request seen for the first time.
    [[nodiscard]] int newComments(const QString& pullRequest, const QStringList& times) const;
    // Takes the comments a pull request has when it is first seen as read.
    void meetComments(const QString& pullRequest, const QStringList& times);
    bool readComments(const QString& pullRequest, const QStringList& times);

    static constexpr int kMaximumPullRequests = 300;

  private:
    void saveComments();

    // Pull request to the time of its last read comment (UTC ISO 8601), or "-" for none yet.
    QHash<QString, QString> read_;
    QStringList readOrder_;
};

} // namespace faifocode::attention
