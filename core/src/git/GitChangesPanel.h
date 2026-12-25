#pragma once

#include "git/GitTypes.h"

#include <QSet>
#include <QString>
#include <QWidget>

class QVBoxLayout;
class QLabel;
class QLineEdit;
class QAbstractButton;
namespace faifo {
class Banner;
class EmptyState;
} // namespace faifo
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace faifocode {

class WorkspaceFileSystem;

class GitChangesPanel final : public QWidget {
    Q_OBJECT

  public:
    explicit GitChangesPanel(QWidget* parent = nullptr);

    void setFileSystem(WorkspaceFileSystem* fileSystem);
    void setSnapshot(const GitSnapshot& snapshot);
    void focusChanges();
    void setMutationRunning(bool running);
    void mutationFinished(const QString& operation, bool ok, const QString& error);
    // Says that the listed files may be out of date.
    void setStatusOutdated(bool outdated);

  signals:
    void diffRequested(const QString& path, faifocode::GitDiffMode mode);
    void fileOpenRequested(const QString& path);
    void refreshRequested();
    void stageRequested(const QString& path);
    void unstageRequested(const QString& path);
    // Confirmed: the file's working tree changes are to be dropped.
    // `revision` is the state of the file the user was asked about; empty on this computer.
    void discardRequested(const QString& path, const QString& revision);
    void commitRequested(const QString& message);
    void hideRequested();

  private:
    void addGroup(const QString& title, const QVector<const GitFileStatus*>& files,
                  GitDiffMode mode, const QString& repositoryRoot);
    void showContextMenu(const QPoint& position);
    void requestItemDiff(QTreeWidgetItem* item);
    void openItem(QTreeWidgetItem* item);
    [[nodiscard]] bool openable(const QString& path) const;
    [[nodiscard]] QString hintPath(const QString& path) const;
    WorkspaceFileSystem* fileSystem_{nullptr};

    void showEmpty(const QString& message);
    void showGitMissing();
    void createCommitControls(QVBoxLayout* layout);
    void updateCommitEnabled();
    QLineEdit* commitMessage_{nullptr};
    QAbstractButton* commitButton_{nullptr};
    faifo::Banner* mutationNotice_{nullptr};
    faifo::Banner* outdatedNotice_{nullptr};
    bool mutationRunning_{false};
    bool hasStagedChanges_{false};
    QLabel* repositoryLabel_{nullptr};
    QLabel* branchLabel_{nullptr};
    QWidget* repositorySummary_{nullptr};
    faifo::EmptyState* empty_{nullptr};
    QWidget* commitControls_{nullptr};
    QStackedWidget* pages_{nullptr};
    QTreeWidget* tree_{nullptr};
    // Folders the user closed, by group and path, kept across Git refreshes.
    QSet<QString> collapsedFolders_;
};

} // namespace faifocode
