#pragma once

#include "setup/SetupPlan.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

// The one shell script a setup job runs, on this machine or on a Runner: it checks the approved
// files and directories, skips setup steps that already finished there, runs the rest in order
// and stops at the first that fails. It says where it is in lines only it knows the tag of.
namespace faifocode::daemon::setup {

struct DriverOptions final {
    QString tag;       // of this job's marker lines
    bool fresh{false}; // forget the steps that finished before
};

[[nodiscard]] QString driverScript(const SetupPlan& plan, const DriverOptions& options);

// What a job's output says about its steps. `step` is 1-based; 0 before the first.
struct SetupProgress final {
    int step{0};
    int total{0};
    QString section;
    QString name;
    int reused{-1};  // setup steps skipped because they had finished; -1 when not said yet
    QString outcome; // done, failed, cancelled, changed, directory, output or empty
    QString detail;  // the path of changed, directory and output
    int exitCode{0};
};
// Follows a job's output page by page, so a long log never hides which step is running.
class ProgressReader final {
  public:
    explicit ProgressReader(const QString& tag = {});
    void feed(const QByteArray& output);
    [[nodiscard]] const SetupProgress& progress() const { return progress_; }

  private:
    void line(const QByteArray& line);
    QByteArray mark_;
    QByteArray partial_;
    SetupProgress progress_;
};
[[nodiscard]] QJsonObject progressJson(const SetupProgress& progress);

} // namespace faifocode::daemon::setup
