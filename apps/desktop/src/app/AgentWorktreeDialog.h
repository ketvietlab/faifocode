#pragma once

#include "git/GitTypes.h"

#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QAbstractButton;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QRadioButton;

namespace faifo {
class Button;
class Dialog;
} // namespace faifo

namespace faifocode {

// Whether a card named `cardName` is open over `window`. A closed card lingers until the
// event loop deletes it, so finding one is not enough.
[[nodiscard]] bool agentDialogOpen(const QWidget* window, const QString& cardName);

// The form of the "Create worktree" and "New conversation" dialogs. present() shows it as an
// in-window faifo::Dialog card, as the mock's FaifoDialog (#422).
class AgentWorktreeDialog final : public QWidget {
    Q_OBJECT

  public:
    enum class Purpose { Worktree, Conversation };
    // Reads the branches of a checkout that is not on this computer: answers with lines of
    // `ref\t*\t` (`*` on the one checked out) and whether they could be read.
    using BranchSource =
        std::function<void(const QString& root, std::function<void(const QByteArray&, bool)>)>;

    explicit AgentWorktreeDialog(const QString& repositoryPath, QWidget* parent = nullptr,
                                 Purpose purpose = Purpose::Worktree,
                                 QString primaryWorktreePath = {},
                                 QVector<GitWorktree> worktrees = {},
                                 // Set in a machine window: every path is the machine's and
                                 // none is looked up on this computer.
                                 BranchSource branchSource = {});
    [[nodiscard]] QString branchName() const;
    [[nodiscard]] QString baseBranch() const;
    [[nodiscard]] QString selectedWorktreePath() const;
    [[nodiscard]] bool createWorktree() const;
    // Create worktree only: whether Agent Workspace opens on the new worktree.
    [[nodiscard]] bool startConversation() const;
    // Create worktree from a conversation's picker: the worktree is that conversation's, so
    // the "Start a conversation in it" choice gives way to a note saying so.
    void useForThisConversation();
    // Conversation layout only: replaces the listed worktrees, keeping the one the
    // reader picked when it is still there.
    void setWorktrees(const QVector<GitWorktree>& worktrees);
    // Opens the form in a card over `anchor`'s window and returns the card, which owns the
    // form and deletes itself once closed. The card accepts only a valid form: read the
    // answers in a slot on its accepted().
    faifo::Dialog* present(QWidget* anchor);

  private:
    void populateWorktrees(const QVector<GitWorktree>& worktrees, const QString& repositoryPath);
    void loadLocalBranches(const QString& root);
    void showBranches(const QByteArray& output, bool success);
    [[nodiscard]] bool pathExists(const QString& path) const;
    [[nodiscard]] QString comparablePath(const QString& path) const;
    void updateActions();
    void tryAccept();
    // The combo a branch list is published to: the base-branch field of whichever
    // layout is in use.
    [[nodiscard]] QComboBox* branchCombo() const;
    // Enables only the chosen section, so the dialog reads as one decision.
    void updateSections();
    [[nodiscard]] bool branchesReady() const;
    // Contains-matching, case-insensitive completion for a long list.
    static void makeSearchable(QComboBox* combo);
    [[nodiscard]] bool creatingWorktree() const;

    Purpose purpose_{Purpose::Worktree};
    BranchSource branchSource_;
    QString primaryWorktreePath_;
    // The worktree the dialog was opened from, selected when nothing else was picked.
    QString anchorPath_;
    QLineEdit* branch_{nullptr};
    QComboBox* base_{nullptr};
    // Conversation layout only: the two sections and the base branch a new
    // worktree starts from.
    QComboBox* newWorktreeBase_{nullptr};
    QRadioButton* existingWorktree_{nullptr};
    QRadioButton* newWorktree_{nullptr};
    QAbstractButton* startConversation_{nullptr};
    QLabel* conversationNote_{nullptr};
    QLabel* error_{nullptr};
    QLabel* status_{nullptr};
    // The card's primary action, once presented.
    QPointer<faifo::Button> confirm_;
    QPointer<faifo::Dialog> card_;
    QSet<QString> localBranches_;
    quint64 branchLoadGeneration_{0};
    bool branchesReady_{false};
};

// The form of "Delete conversation"; present() shows it as an in-window faifo::Dialog card.
class AgentConversationDeleteDialog final : public QWidget {
    Q_OBJECT

  public:
    // `linkedWorktreePaths` are exactly the checkouts deletion would remove; they are listed so
    // the user sees what goes before opting in.
    // `reference` is the conversation's @agent/NNNN, when it has one.
    explicit AgentConversationDeleteDialog(const QStringList& linkedWorktreePaths,
                                           const QString& reference = {},
                                           QWidget* parent = nullptr);
    [[nodiscard]] bool deleteLinkedWorktree() const;
    // As AgentWorktreeDialog::present.
    faifo::Dialog* present(QWidget* anchor);

  signals:
    // Archive instead: the card closes and the conversation is archived, not deleted.
    void archiveRequested();

  private:
    QCheckBox* deleteLinked_{nullptr};
    QPointer<faifo::Button> confirm_;
};

} // namespace faifocode
