#pragma once

#include "app/MachineSearch.h"
#include "workspace/WorkspaceSearch.h"

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QRegularExpression>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace faifocode {

// ADR 0144 phase 3: turns the pages of a machine's text search into results. A file open in a tab
// comes back only named, and its text is searched here. That happens on a worker, one page after
// the other, because a slow expression would otherwise hold up the window. The callbacks run on
// this object's thread, and never after cancel().
class MachineSearchMatcher final : public QObject {
    Q_OBJECT

  public:
    struct Request final {
        // The searched folder on the machine.
        QString root;
        QRegularExpression expression;
        // Relative path to the text its tab holds.
        QHash<QString, QString> openFiles;
        int maximumMatches{defaultSearchMatchLimit};
    };
    using FinishedCallback = std::function<void(const WorkspaceSearchSummary& summary,
                                                const MachineSearch::Outcome& outcome)>;

    explicit MachineSearchMatcher(QObject* parent = nullptr) : QObject(parent) {}
    ~MachineSearchMatcher() override { cancel(); }

    // Drops the previous search and waits for the pages of this one.
    void start(Request request, WorkspaceSearchFileCallback onFile, FinishedCallback onFinished);
    void add(const QJsonArray& items);
    // No page follows. `onFinished` runs once the ones added are searched.
    void end(const MachineSearch::Outcome& outcome);
    // The machine is gone: `onFinished` runs now with what was delivered, as incomplete results.
    // Pages still waiting and what the worker is searching are dropped. Does nothing when no
    // search is left.
    void abort(const QString& error);
    // Never waits: a worker inside a slow line stops after it, and what it found is dropped.
    void cancel();

  private:
    struct Job;

    void work();

    std::shared_ptr<Job> job_;
};

} // namespace faifocode
