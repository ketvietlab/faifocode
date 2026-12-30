#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineFileSystem.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "ui/TitleBand.h"
#include "workspace/ExplorerPanel.h"

#include <QAction>
#include <QActionGroup>
#include <QBoxLayout>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QMenu>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <functional>
#include <utility>

// The mock's per-conversation views (mockups/qt WorkspaceScreen): the header's Git | Editor |
// Chat switch lays the conversation out with its transcript in the middle (Chat), or beside the
// explorer and the content tabs (Editor) or the worktree's changes and their diff (Git), with
// the conversation in a column on the right and the header across the window.

namespace faifocode {
namespace {

using conversation_view::View;

// Lays the columns out again once the workspace has its new width.
class ResizeFollower final : public QObject {
  public:
    ResizeFollower(QObject* parent, std::function<void()> resized)
        : QObject(parent), resized_(std::move(resized)) {}

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Resize)
            resized_();
        return QObject::eventFilter(watched, event);
    }

  private:
    std::function<void()> resized_;
};

} // namespace

void MainWindow::connectConversationViews() {
    connect(
        agentWorkspace_, &AgentWorkspaceView::conversationViewRequested, this,
        [this](const QString& view) { showConversationView(conversation_view::fromName(view)); });
    // Each conversation keeps its own view: follow the conversation on screen.
    const auto follow = [this] {
        const QString key = conversationViewKey();
        if (key == conversationViewKey_)
            return;
        // A new conversation gets its id with its first turn and keeps the view it started in;
        // choosing another conversation instead leaves the new one listed without an id.
        const QVariantList conversations = agentWorkspace_->conversations();
        const bool numbered = std::none_of(
            conversations.cbegin(), conversations.cend(), [](const QVariant& conversation) {
                return conversation.toMap().value(QStringLiteral("id")).toString().isEmpty();
            });
        if (conversationViewKey_.endsWith(QLatin1Char('\n')) &&
            key.startsWith(conversationViewKey_) &&
            conversationViews_.contains(conversationViewKey_) && numbered)
            conversationViews_.insert(key, conversationViews_.take(conversationViewKey_));
        conversationViewKey_ = key;
        applyConversationView();
    };
    connect(agentWorkspace_, &AgentWorkspaceView::conversationsChanged, this, follow);
    connect(agentWorkspace_, &AgentWorkspaceView::activePathChanged, this, follow);
    // From Git, the header's Changes, Terminal and Report open in the Editor view, as in the
    // mock. Connected before the openers, so the view is laid out when they add their tab.
    for (const auto signal :
         {&AgentWorkspaceView::changesRequested, &AgentWorkspaceView::terminalRequested,
          &AgentWorkspaceView::workReportRequested}) {
        connect(agentWorkspace_, signal, this, [this] {
            if (conversationView() == View::Git)
                showConversationView(View::Editor, false);
        });
    }
    workspaceSplit_->installEventFilter(
        new ResizeFollower(this, [this] { scheduleConversationViewLayout(); }));
    connect(workspaceSplit_, &QSplitter::splitterMoved, this,
            &MainWindow::rememberConversationViewWidths);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &MainWindow::scheduleConversationViewLayout);
}

void MainWindow::installConversationViewActions(QMenu* viewMenu) {
    auto* group = new QActionGroup(this);
    group->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    const auto add = [this, viewMenu, group](const QString& text, const QString& name,
                                             const View view) {
        auto* action = viewMenu->addAction(text);
        action->setObjectName(name);
        action->setCheckable(true);
        action->setData(conversation_view::name(view));
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, view] { showConversationView(view); });
        conversationViewActions_.append(action);
    };
    add(tr("Git View"), QStringLiteral("gitViewAction"), View::Git);
    add(tr("Editor View"), QStringLiteral("editorViewAction"), View::Editor);
    add(tr("Chat View"), QStringLiteral("chatViewAction"), View::Chat);
}

bool MainWindow::conversationViewsAvailable() const {
    return agentWorkspace_ != nullptr &&
           (machine_.isRemote() || selectedMachineId_ == QStringLiteral("local")) &&
           !agentWorkspace_->transcriptOnly();
}

QString MainWindow::conversationViewKey() const {
    if (agentWorkspace_ == nullptr || agentManager_ == nullptr)
        return {};
    const QString path = agentWorkspace_->activePath();
    return path + QLatin1Char('\n') + agentManager_->activeConversationId(path);
}

View MainWindow::conversationView() const {
    if (!agentWorkspaceMode_ || compactConversationWindow_ || !conversationViewsAvailable())
        return View::Chat;
    return conversationViews_.value(conversationViewKey(), View::Chat);
}

void MainWindow::showConversationView(const View view, const bool fillEditor) {
    if (machine_.isRemote() && view != View::Chat) {
        QString reason;
        if (view == View::Git) {
            reason = machineGitUnavailableReason();
        } else if (!MachineFileSystem::supportedBy(machine_.daemon)) {
            reason = tr("Update FaifoEngine on this machine.");
        }
        if (!reason.isEmpty() &&
            refuseOnMachine(view == View::Git ? tr("Git View") : tr("Editor View"), reason)) {
            applyConversationView();
            return;
        }
    }
    if (compactConversationWindow_ && view != View::Chat)
        setCompactConversationWindow(false);
    if (!agentWorkspaceMode_)
        setAgentWorkspaceVisible(true);
    if (!agentWorkspaceMode_ || !conversationViewsAvailable()) {
        if (agentWorkspaceMode_)
            applyConversationView();
        return;
    }
    conversationViewKey_ = conversationViewKey();
    if (view == View::Chat) {
        conversationViews_.remove(conversationViewKey_);
        // Back in Chat, the same documents stay open beside the transcript.
        agentDetailPaneHidden_ = false;
    } else {
        conversationViews_.insert(conversationViewKey_, view);
    }
    applyConversationView();
    if (view == View::Editor && fillEditor &&
        (agentDetailTabs_ == nullptr || agentDetailTabs_->count() == 0)) {
        // The machine editor starts with its Explorer. Local windows can also
        // open the first changed file or the conversation's changes.
        if (machine_.isRemote())
            return;
        const QDir root(gitSnapshot_.repositoryRoot);
        for (const auto& file : std::as_const(gitSnapshot_.files)) {
            const QString path = root.filePath(file.path);
            if (!file.ignored && QFileInfo(path).isFile()) {
                showAgentFile(path);
                return;
            }
        }
        openAgentChangesTab();
    } else if (view == View::Git) {
        // The middle shows a change's diff: the one already open, or the first change's.
        for (int index = 0; index < agentDetailTabs_->count(); ++index) {
            if (qobject_cast<GitDiffView*>(agentDetailTabs_->widget(index)) != nullptr) {
                agentDetailTabs_->setCurrentIndex(index);
                return;
            }
        }
        for (const auto& file : std::as_const(gitSnapshot_.files)) {
            if (!file.ignored) {
                // The diff its Source Control row asks for, so a click there reuses this tab.
                requestFileDiff(QDir(gitSnapshot_.repositoryRoot).filePath(file.path),
                                file.hasUnstagedChange() ? GitDiffMode::Unstaged
                                                         : GitDiffMode::Staged);
                return;
            }
        }
    }
}

void MainWindow::applyConversationView() {
    if (agentWorkspace_ == nullptr)
        return;
    const View view = conversationView();
    const bool switchShown = conversationViewsAvailable();
    agentWorkspace_->setConversationView(conversation_view::name(view),
                                         switchShown && !compactConversationWindow_);
    for (QAction* action : std::as_const(conversationViewActions_)) {
        const QSignalBlocker blocker(action);
        action->setChecked(agentWorkspaceMode_ &&
                           action->data().toString() == conversation_view::name(view));
    }
    const bool side = agentWorkspaceMode_ && view != View::Chat;
    if (side && conversationHeaderBar_ == nullptr) {
        // Across the window, under the band that stands in for the title bar elsewhere.
        auto* surface = productBand_->parentWidget();
        auto* layout = qobject_cast<QBoxLayout*>(surface->layout());
        conversationHeaderBar_ = agentWorkspace_->createHeaderBar(surface);
        layout->insertWidget(layout->indexOf(productBand_) + 1, conversationHeaderBar_);
    }
    if (conversationHeaderBar_ != nullptr)
        conversationHeaderBar_->setVisible(side);

    if (!side) {
        if (conversationViewShown_ == View::Chat)
            return;
        conversationViewShown_ = View::Chat;
        if (explorer_ != nullptr)
            explorer_->hide();
        if (gitChanges_ != nullptr)
            gitChanges_->hide();
        agentWorkspace_->setMinimumWidth(420);
        // The transcript goes back to the left of the content pane.
        workspaceSplit_->insertWidget(0, agentWorkspace_);
        if (!agentWorkspaceMode_)
            return;
        agentDetailPaneShown_ = false;
        updateAgentDetailTabs();
        if (agentDetailPane_ == nullptr || !agentDetailPane_->isVisible()) {
            QList<int> sizes(workspaceSplit_->count(), 0);
            sizes[workspaceSplit_->indexOf(agentWorkspace_)] = qMax(800, workspaceSplit_->width());
            workspaceSplit_->setSizes(sizes);
        }
        return;
    }

    conversationViewShown_ = view;
    followConversationCheckout();
    if (view == View::Editor) {
        ensureExplorer();
        if (gitChanges_ != nullptr)
            gitChanges_->hide();
    } else {
        ensureGitChanges()->show();
        if (explorer_ != nullptr)
            explorer_->hide();
        git_->scheduleRefresh(0);
    }
    ensureAgentDetailTabs();
    // The conversation moves to the column on the right.
    workspaceSplit_->insertWidget(workspaceSplit_->count(), agentWorkspace_);
    updateAgentDetailTabs();
}

void MainWindow::layoutConversationView() {
    if (!agentWorkspaceMode_ || conversationViewShown_ == View::Chat ||
        agentDetailPane_ == nullptr || agentWorkspace_ == nullptr)
        return;
    const qreal zoom = faifo::Appearance::instance().zoom();
    const auto geometry =
        conversation_view::layout(conversationViewShown_, workspaceSplit_->width(), host_->width(),
                                  zoom, conversationViewWidths_);
    QWidget* list = conversationViewShown_ == View::Editor ? static_cast<QWidget*>(explorer_)
                                                           : static_cast<QWidget*>(gitChanges_);
    if (list != nullptr)
        list->setVisible(geometry.listWidth > 0);
    agentWorkspace_->setMinimumWidth(qRound(faifo::Appearance::scale(240, zoom)));
    QList<int> sizes(workspaceSplit_->count(), 0);
    if (list != nullptr && geometry.listWidth > 0)
        sizes[workspaceSplit_->indexOf(list)] = geometry.listWidth;
    sizes[workspaceSplit_->indexOf(agentDetailPane_)] = geometry.contentWidth;
    sizes[workspaceSplit_->indexOf(agentWorkspace_)] = geometry.chatWidth;
    workspaceSplit_->setSizes(sizes);
}

void MainWindow::rememberConversationViewWidths() {
    if (!agentWorkspaceMode_ || conversationViewShown_ == View::Chat || agentWorkspace_ == nullptr)
        return;
    const qreal zoom = faifo::Appearance::instance().zoom();
    if (zoom <= 0)
        return;
    const QList<int> sizes = workspaceSplit_->sizes();
    QWidget* list = conversationViewShown_ == View::Editor ? static_cast<QWidget*>(explorer_)
                                                           : static_cast<QWidget*>(gitChanges_);
    // A list the window folded away keeps the width it had.
    if (list != nullptr && list->isVisible()) {
        const int width = sizes.value(workspaceSplit_->indexOf(list));
        if (width > 0)
            conversationViewWidths_.list = width / zoom;
    }
    const int chat = sizes.value(workspaceSplit_->indexOf(agentWorkspace_));
    if (chat > 0)
        conversationViewWidths_.chat = chat / zoom;
}

void MainWindow::scheduleConversationViewLayout() {
    if (conversationViewLayoutPending_ || conversationViewShown_ == View::Chat)
        return;
    conversationViewLayoutPending_ = true;
    QTimer::singleShot(0, this, [this] {
        conversationViewLayoutPending_ = false;
        layoutConversationView();
    });
}

bool MainWindow::showConversationSourceControl() {
    // Source Control lives in the conversation's Git view; a folder without Git, or a remote
    // machine, keeps the Source Control screen.
    if (!conversationViewsAvailable() || !gitSnapshot_.isRepository())
        return false;
    showConversationView(View::Git);
    return conversationView() == View::Git;
}

void MainWindow::openFileInEditorView(const QString& filePath) {
    if (machine_.isRemote() && !MachineFileSystem::supportedBy(machine_.daemon)) {
        refuseOnMachine(tr("Editor View"), tr("Update FaifoEngine on this machine."));
        return;
    }
    if (agentWorkspaceMode_ && conversationViewsAvailable())
        showConversationView(View::Editor, false);
    openFile(filePath);
}

} // namespace faifocode
