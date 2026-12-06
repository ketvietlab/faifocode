#include "app/AgentWorktreeDialog.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoRecipes.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoTokens.h"

#include "app/AgentWorktreeCreator.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRadioButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyleOptionButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace ketplus {
namespace {
// Native macOS radio indicators can retain a near-black outline under our dark palette.
// Keep the native label/focus treatment and draw only the indicator from semantic colours.
class WorktreeRadioButton final : public QRadioButton {
  public:
    using QRadioButton::QRadioButton;

  protected:
    void paintEvent(QPaintEvent* event) override {
        QRadioButton::paintEvent(event);
        QStyleOptionButton option;
        initStyleOption(&option);
        const QRectF indicator =
            style()->subElementRect(QStyle::SE_RadioButtonIndicator, &option, this);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto group = isEnabled() ? QPalette::Active : QPalette::Disabled;
        const QColor accent = palette().color(group, QPalette::Text);
        QColor outline = palette().color(group, QPalette::Text);
        outline.setAlphaF(0.65);
        painter.setPen(QPen(isChecked() ? accent : outline, 1.5));
        painter.setBrush(palette().color(QPalette::Window));
        painter.drawEllipse(indicator.adjusted(1, 1, -1, -1));
        if (isChecked()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            const qreal inset = indicator.width() * 0.3;
            painter.drawEllipse(indicator.adjusted(inset, inset, -inset, -inset));
        }
    }
};

struct BranchList {
    QByteArray output;
    bool success{false};
};
BranchList loadBranches(const QString& root) {
    QProcess git;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("GIT_TERMINAL_PROMPT", "0");
    git.setProcessEnvironment(env);
    git.setWorkingDirectory(root);
    git.start("git", {"for-each-ref", "--sort=refname", "--format=%(refname)%09%(HEAD)%09%(symref)",
                      "refs/heads", "refs/remotes"});
    BranchList result;
    if (!git.waitForStarted(3000))
        return result;
    // Read incrementally so repositories with many refs cannot grow output without bound.
    for (int elapsed = 0; elapsed < 10000; elapsed += 100) {
        git.waitForFinished(100);
        result.output += git.readAllStandardOutput();
        if (result.output.size() > 1024 * 1024)
            break;
        if (git.state() == QProcess::NotRunning) {
            result.success = git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0;
            return result;
        }
    }
    git.kill();
    git.waitForFinished(1000);
    return {};
}

QString worktreeLabel(const GitWorktree& worktree) {
    QString name = worktree.branch;
    if (name.isEmpty())
        name = QObject::tr("Detached %1").arg(worktree.head.left(8));
    const QString directoryName = QFileInfo(worktree.path).fileName();
    if (!directoryName.isEmpty() && directoryName != name)
        name.append(QStringLiteral(" — %1").arg(directoryName));
    return name;
}

QString canonicalPath(const QString& path) {
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

// faifo::Select paints its own value, and an editable combo lays a line edit over it. The style
// sheet style leaves a combo's line edit unpainted, so the value showed twice: this fills the
// line edit before it paints and puts its text where the kit draws the value.
class SelectValueCover final : public QObject {
  public:
    SelectValueCover(faifo::Select* select, QLineEdit* edit)
        : QObject(edit), select_(select), edit_(edit) {
        edit->setFrame(false);
        align();
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched != edit_)
            return false;
        if (event->type() == QEvent::Paint) {
            QPainter painter(edit_);
            painter.fillRect(edit_->rect(), select_->recipe().background);
        } else if (event->type() == QEvent::Move || event->type() == QEvent::Show) {
            align();
        }
        return false;
    }

  private:
    void align() {
        const faifo::FieldRecipe recipe = select_->recipe();
        const faifo::Appearance& kit = faifo::Appearance::instance();
        QFont font = select_->font();
        font.setPixelSize(qRound(kit.scaled(recipe.fontPixels)));
        edit_->setFont(font);
        // QLineEdit insets its text by 2 px of its own.
        edit_->setTextMargins(
            std::max(0, qRound(kit.scaled(recipe.paddingInline)) - edit_->x() - 2), 0, 0, 0);
    }

    faifo::Select* select_;
    QLineEdit* edit_;
};

} // namespace

bool agentDialogOpen(const QWidget* window, const QString& cardName) {
    const auto cards = window->findChildren<faifo::Dialog*>(cardName, Qt::FindDirectChildrenOnly);
    return std::any_of(cards.cbegin(), cards.cend(),
                       [](const faifo::Dialog* card) { return card->isOpen(); });
}

AgentWorktreeDialog::AgentWorktreeDialog(const QString& repositoryPath, QWidget* parent,
                                         const Purpose purpose, QString primaryWorktreePath,
                                         QVector<GitWorktree> worktrees)
    : QWidget(parent), purpose_(purpose),
      primaryWorktreePath_(primaryWorktreePath.isEmpty() ? repositoryPath
                                                         : std::move(primaryWorktreePath)),
      branch_(new faifo::TextField(this)), base_(new faifo::Select(this)), error_(new QLabel(this)),
      status_(new QLabel(this)) {
    const bool conversation = purpose_ == Purpose::Conversation;
    setObjectName(conversation ? QStringLiteral("agentConversationDialog")
                               : QStringLiteral("agentWorktreeDialog"));
    branch_->setObjectName("worktreeBranchName");
    error_->setObjectName(QStringLiteral("worktreeDialogError"));
    error_->setWordWrap(true);
    const auto applyErrorColor = [this] {
        auto colors = error_->palette();
        colors.setColor(
            QPalette::WindowText,
            faifo::badgeRecipe(faifo::BadgeTone::Danger, faifo::Appearance::instance().theme())
                .text);
        error_->setPalette(colors);
    };
    applyErrorColor();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, error_,
            applyErrorColor);
    error_->hide();
    status_->setWordWrap(true);

    base_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    base_->setMinimumContentsLength(40);
    base_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    if (conversation) {
        // Two separate jobs, so two separate sections: running the conversation in
        // a checkout that already exists, and cutting a new branch to run it in.
        // A worktree is a checkout of a branch, so only the second names a branch.
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        existingWorktree_ = new WorktreeRadioButton(tr("Work in an existing worktree"), this);
        existingWorktree_->setObjectName(QStringLiteral("useExistingWorktreeRadio"));
        newWorktree_ = new WorktreeRadioButton(tr("Create a new worktree"), this);
        newWorktree_->setObjectName(QStringLiteral("createNewWorktreeRadio"));
        // The two radios live in separate group boxes, which would make them
        // separately exclusive; one group keeps the choice a single decision.
        auto* section = new QButtonGroup(this);
        section->addButton(existingWorktree_);
        section->addButton(newWorktree_);
        existingWorktree_->setChecked(true);

        auto* existingBox = new QGroupBox(this);
        existingBox->setObjectName(QStringLiteral("existingWorktreeSection"));
        auto* existingLayout = new QVBoxLayout(existingBox);
        existingLayout->addWidget(existingWorktree_);
        auto* existingHelp =
            new QLabel(tr("The conversation runs in a checkout you already have. Nothing is "
                          "created and no branch is changed."),
                       existingBox);
        existingHelp->setWordWrap(true);
        existingHelp->setEnabled(false);
        existingLayout->addWidget(existingHelp);
        auto* existingForm = new QFormLayout;
        existingForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        base_->setObjectName(QStringLiteral("worktreeBaseWorktree"));
        makeSearchable(base_);
        populateWorktrees(worktrees, repositoryPath);
        existingForm->addRow(tr("Worktree"), base_);
        existingLayout->addLayout(existingForm);
        layout->addWidget(existingBox);

        auto* newBox = new QGroupBox(this);
        newBox->setObjectName(QStringLiteral("newWorktreeSection"));
        auto* newLayout = new QVBoxLayout(newBox);
        newLayout->addWidget(newWorktree_);
        auto* newHelp = new QLabel(
            tr("A new branch is cut from the branch you pick and checked out in a folder next to "
               "%1. The conversation runs there, where it cannot disturb your other work.")
                .arg(QFileInfo(primaryWorktreePath_).fileName()),
            newBox);
        newHelp->setWordWrap(true);
        newHelp->setEnabled(false);
        newLayout->addWidget(newHelp);
        auto* newForm = new QFormLayout;
        newForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        branch_->setPlaceholderText(tr("new branch name"));
        newForm->addRow(tr("New branch"), branch_);
        newWorktreeBase_ = new faifo::Select(this);
        newWorktreeBase_->setObjectName(QStringLiteral("worktreeBaseBranch"));
        newWorktreeBase_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        newWorktreeBase_->setMinimumContentsLength(40);
        newWorktreeBase_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        makeSearchable(newWorktreeBase_);
        newWorktreeBase_->addItem(tr("Loading branches…"));
        newWorktreeBase_->setEnabled(false);
        newForm->addRow(tr("Branch from"), newWorktreeBase_);
        newLayout->addLayout(newForm);
        status_->setText(tr("Local and remote-tracking branches; no automatic fetch."));
        newLayout->addWidget(status_);
        layout->addWidget(newBox);

        layout->addWidget(error_);
        connect(section, &QButtonGroup::buttonToggled, this, [this] { updateSections(); });
        connect(base_, &QComboBox::currentIndexChanged, this, [this] {
            error_->hide();
            // Branches are shared by every checkout, but the branch of the selected
            // worktree is the natural base for one cut from it.
            loadLocalBranches(selectedWorktreePath());
            updateActions();
        });
        updateSections();
    } else {
        // The mock's Create worktree: the branch name with where its folder goes, then the
        // branch it starts from.
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        base_->setObjectName(QStringLiteral("worktreeBaseBranch"));
        makeSearchable(base_);
        base_->addItem(tr("Loading branches…"));
        base_->setEnabled(false);
        branch_->setPlaceholderText(QStringLiteral("feature/settings-search"));
        branch_->setAccessibleName(tr("Branch name"));
        base_->setAccessibleName(tr("Start from"));
        layout->addWidget(
            new faifo::FieldRow(tr("Branch name"), branch_,
                                tr("A new folder next to the repository: %1-<name>.")
                                    .arg(QFileInfo(primaryWorktreePath_).fileName())));
        layout->addWidget(new faifo::FieldRow(tr("Start from"), base_));
        startConversation_ = new faifo::Choice(tr("Start a conversation in it"),
                                               tr("Opens Agent Workspace on the new worktree"),
                                               faifo::ToggleKind::Checkbox, this);
        startConversation_->setObjectName(QStringLiteral("worktreeStartConversation"));
        startConversation_->setCheckable(true);
        startConversation_->setChecked(true);
        layout->addWidget(startConversation_);
        conversationNote_ =
            new QLabel(tr("This conversation moves to the new worktree from its next turn."), this);
        conversationNote_->setObjectName(QStringLiteral("worktreeConversationNote"));
        conversationNote_->setWordWrap(true);
        conversationNote_->hide();
        layout->addWidget(conversationNote_);
        status_->setText(tr("Local and remote-tracking branches; no automatic fetch."));
        layout->addWidget(status_);
        layout->addWidget(error_);
    }
    // Return confirms from any field, as the dialog's default button did.
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* confirm = new QShortcut(QKeySequence(key), this);
        confirm->setContext(Qt::WidgetWithChildrenShortcut);
        connect(confirm, &QShortcut::activated, this, [this] {
            if (confirm_ != nullptr && confirm_->isEnabled())
                tryAccept();
        });
    }
    connect(branch_, &QLineEdit::textChanged, this, [this] {
        error_->hide();
        updateActions();
    });
    connect(base_, &QComboBox::currentTextChanged, this, [this] { error_->hide(); });

    loadLocalBranches(conversation ? selectedWorktreePath() : repositoryPath);
    updateActions();
}

faifo::Dialog* AgentWorktreeDialog::present(QWidget* anchor) {
    const bool conversation = purpose_ == Purpose::Conversation;
    auto* card =
        new faifo::Dialog(conversation ? tr("New conversation") : tr("Create worktree"), anchor);
    card->setObjectName(objectName() + QStringLiteral("Card"));
    card->setCardWidth(conversation ? 560 : 440);
    connect(card, &faifo::Dialog::finished, card, &QObject::deleteLater);
    card->setBody(this);
    auto* cancel = card->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    cancel->setObjectName(QStringLiteral("worktreeDialogCancel"));
    confirm_ = card->addButton(tr("Create"), faifo::ButtonVariant::Primary);
    confirm_->setObjectName(QStringLiteral("worktreeDialogConfirm"));
    if (conversation) {
        // The label follows the chosen section, so the button is sized for the
        // wider of the two up front and never reflows under the pointer.
        int width = 0;
        for (const QString& text : {tr("Create"), tr("Start")}) {
            confirm_->setText(text);
            width = std::max(width, confirm_->sizeHint().width());
        }
        confirm_->setMinimumWidth(width);
    }
    connect(cancel, &QAbstractButton::clicked, card, &faifo::Dialog::reject);
    connect(confirm_, &QAbstractButton::clicked, this, &AgentWorktreeDialog::tryAccept);
    card_ = card;
    updateActions();
    card->open();
    (conversation ? static_cast<QWidget*>(base_) : static_cast<QWidget*>(branch_))->setFocus();
    return card;
}

QComboBox* AgentWorktreeDialog::branchCombo() const {
    return purpose_ == Purpose::Conversation ? newWorktreeBase_ : base_;
}

void AgentWorktreeDialog::makeSearchable(QComboBox* combo) {
    // A repository can hold hundreds of refs, so both lists are typed into rather
    // than scrolled: any part of a name matches, in any case.
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    if (auto* completer = combo->completer()) {
        completer->setFilterMode(Qt::MatchContains);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setCompletionMode(QCompleter::PopupCompletion);
    }
    if (auto* select = dynamic_cast<faifo::Select*>(combo))
        combo->lineEdit()->installEventFilter(new SelectValueCover(select, combo->lineEdit()));
}

bool AgentWorktreeDialog::creatingWorktree() const {
    return newWorktree_ != nullptr && newWorktree_->isChecked();
}

// Only the chosen section is live, so the dialog always reads as one decision.
void AgentWorktreeDialog::updateSections() {
    if (purpose_ != Purpose::Conversation)
        return;
    error_->hide();
    const bool creating = creatingWorktree();
    base_->setEnabled(!creating && base_->count() > 0);
    branch_->setEnabled(creating);
    newWorktreeBase_->setEnabled(creating && branchesReady());
    status_->setEnabled(creating);
    updateActions();
}

void AgentWorktreeDialog::setWorktrees(const QVector<GitWorktree>& worktrees) {
    if (purpose_ != Purpose::Conversation)
        return;
    const QString picked = base_->currentData().toString();
    const QSignalBlocker blocker(base_);
    populateWorktrees(worktrees, anchorPath_);
    const int index = picked.isEmpty() ? -1 : base_->findData(picked);
    if (index >= 0)
        base_->setCurrentIndex(index);
    // The signal is blocked while the list is rebuilt, so a selection that moved
    // loads its branches here.
    if (selectedWorktreePath() != picked)
        loadLocalBranches(selectedWorktreePath());
    base_->setEnabled(!creatingWorktree() && base_->count() > 0);
    updateActions();
}

void AgentWorktreeDialog::populateWorktrees(const QVector<GitWorktree>& worktrees,
                                            const QString& repositoryPath) {
    anchorPath_ = repositoryPath;
    base_->clear();
    const QString active = canonicalPath(repositoryPath);
    // The worktree the conversation is being started from wins; the one Git calls
    // current is only a fallback, because the two are compared in different path
    // forms and disagree when a checkout sits behind a symlink.
    int selected = -1;
    int current = -1;
    for (const GitWorktree& worktree : worktrees) {
        if (worktree.bare || worktree.prunable || worktree.path.isEmpty() ||
            !QFileInfo(worktree.path).isDir())
            continue;
        const QString path = canonicalPath(worktree.path);
        base_->addItem(worktreeLabel(worktree), path);
        base_->setItemData(base_->count() - 1, worktree.path, Qt::ToolTipRole);
        if (selected < 0 && path == active)
            selected = base_->count() - 1;
        if (current < 0 && worktree.current)
            current = base_->count() - 1;
    }
    if (selected < 0)
        selected = current;
    if (base_->count() == 0 && !repositoryPath.isEmpty()) {
        GitWorktree fallback;
        fallback.path = repositoryPath;
        base_->addItem(worktreeLabel(fallback), canonicalPath(repositoryPath));
        selected = 0;
    }
    if (selected < 0 && base_->count() > 0)
        selected = 0;
    if (selected >= 0)
        base_->setCurrentIndex(selected);
    base_->setEnabled(base_->count() > 0);
}

void AgentWorktreeDialog::loadLocalBranches(const QString& root) {
    const quint64 generation = ++branchLoadGeneration_;
    branchesReady_ = false;
    setProperty("localBranchesReady", false);
    auto* branches = branchCombo();
    if (root.isEmpty() || !QFileInfo(root).isDir()) {
        localBranches_.clear();
        branches->clear();
        status_->setText(tr("Could not load branches. Check the repository and try again."));
        branchesReady_ = true;
        setProperty("localBranchesReady", true);
        updateActions();
        return;
    }
    auto* watcher = new QFutureWatcher<BranchList>(this);
    connect(watcher, &QFutureWatcher<BranchList>::finished, this, [this, watcher, generation] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (generation != branchLoadGeneration_)
            return;
        auto* branches = branchCombo();
        localBranches_.clear();
        branches->clear();
        if (!result.success) {
            status_->setText(tr("Could not load branches. Check the repository and try again."));
            status_->show();
            branchesReady_ = true;
            setProperty("localBranchesReady", true);
            updateActions();
            return;
        }
        const bool conversation = purpose_ == Purpose::Conversation;
        int selected = -1;
        if (!conversation) {
            // Creating a worktree outside a conversation may start from a commit.
            branches->addItem(tr("Current HEAD (detached or current commit)"),
                              QStringLiteral("HEAD"));
            selected = 0;
        }
        for (const auto& line : result.output.split('\n')) {
            const auto fields = line.split('\t');
            if (fields.size() != 3 || !fields[2].isEmpty())
                continue;
            const auto ref = QString::fromUtf8(fields[0]);
            const bool local = ref.startsWith("refs/heads/");
            if (local)
                localBranches_.insert(ref.mid(11));
            // Branch names as Git writes them: `develop`, `origin/develop`.
            branches->addItem(ref.mid(local ? 11 : 13), ref);
            if (fields[1] == "*")
                selected = branches->count() - 1;
        }
        branches->setCurrentIndex(selected < 0 && branches->count() > 0 ? 0 : selected);
        branchesReady_ = true;
        setProperty("localBranchesReady", true);
        if (conversation)
            updateSections();
        else
            branches->setEnabled(true);
        updateActions();
    });
    watcher->setFuture(QtConcurrent::run(loadBranches, root));
}

bool AgentWorktreeDialog::branchesReady() const { return branchesReady_; }

void AgentWorktreeDialog::updateActions() {
    if (purpose_ == Purpose::Conversation) {
        if (confirm_ == nullptr)
            return;
        confirm_->setText(creatingWorktree() ? tr("Create") : tr("Start"));
        confirm_->setEnabled(creatingWorktree() ? branchesReady_ && !branchName().isEmpty() &&
                                                      !baseBranch().isEmpty()
                                                : !selectedWorktreePath().isEmpty());
        return;
    }
    const bool branchesReady = base_->findData(QStringLiteral("HEAD")) >= 0;
    base_->setEnabled(branchesReady);
    if (confirm_ != nullptr)
        confirm_->setEnabled(branchesReady && !branchName().isEmpty());
}

void AgentWorktreeDialog::tryAccept() {
    error_->hide();
    if (!createWorktree()) {
        if (selectedWorktreePath().isEmpty()) {
            error_->setText(tr("Select a worktree."));
            error_->show();
            return;
        }
        if (card_ != nullptr)
            card_->accept();
        return;
    }
    const QString name = branchName();
    if (name.isEmpty()) {
        error_->setText(tr("Enter a branch name."));
        error_->show();
        return;
    }
    if (localBranches_.contains(name)) {
        error_->setText(
            tr("A branch named \"%1\" already exists. Enter a different name and create again.")
                .arg(name));
        error_->show();
        return;
    }
    const QString path = AgentWorktreeCreator::worktreePath(primaryWorktreePath_, name);
    if (QFileInfo::exists(path)) {
        error_->setText(
            tr("A worktree for \"%1\" already exists. Enter a different name and create again.")
                .arg(name));
        error_->show();
        return;
    }
    if (baseBranch().trimmed().isEmpty()) {
        error_->setText(tr("Select a branch to start from."));
        error_->show();
        return;
    }
    if (card_ != nullptr)
        card_->accept();
}

void AgentWorktreeDialog::useForThisConversation() {
    if (startConversation_ == nullptr)
        return;
    startConversation_->setChecked(false);
    startConversation_->hide();
    conversationNote_->show();
}

bool AgentWorktreeDialog::startConversation() const {
    return startConversation_ != nullptr && startConversation_->isChecked();
}

QString AgentWorktreeDialog::branchName() const { return branch_->text().trimmed(); }

QString AgentWorktreeDialog::baseBranch() const {
    auto* branches = branchCombo();
    // The combo box is editable, so the typed text can differ from the selected item: typing
    // a name without picking from the completer leaves the old index selected.
    const QString text = branches->currentText().trimmed();
    const int selected = branches->currentIndex();
    if (selected >= 0 && branches->itemText(selected) == text)
        return branches->itemData(selected).toString();
    if (text.isEmpty())
        return {};
    for (int i = 0; i < branches->count(); ++i) {
        if (branches->itemText(i).compare(text, Qt::CaseInsensitive) == 0)
            return branches->itemData(i).toString();
    }
    // A bare name: prefer the local branch, then a remote-tracking one.
    for (const QString& prefix : {QStringLiteral("refs/heads/"), QStringLiteral("refs/remotes/")}) {
        for (int i = 0; i < branches->count(); ++i) {
            const QString ref = branches->itemData(i).toString();
            if (ref.startsWith(prefix) &&
                (ref.mid(prefix.size()) == text || ref.endsWith(QLatin1Char('/') + text)))
                return ref;
        }
    }
    return text;
}

QString AgentWorktreeDialog::selectedWorktreePath() const {
    if (purpose_ != Purpose::Conversation)
        return primaryWorktreePath_;
    // The field is typed into, so the text can name a worktree the index has not
    // moved to yet; the typed name wins when it matches one exactly.
    const QString text = base_->currentText().trimmed();
    const int selected = base_->currentIndex();
    if (selected >= 0 && base_->itemText(selected) == text)
        return base_->itemData(selected).toString();
    for (int i = 0; i < base_->count(); ++i) {
        if (base_->itemText(i).compare(text, Qt::CaseInsensitive) == 0)
            return base_->itemData(i).toString();
    }
    return selected >= 0 ? base_->itemData(selected).toString() : QString{};
}

bool AgentWorktreeDialog::createWorktree() const {
    if (purpose_ != Purpose::Conversation)
        return true;
    return creatingWorktree();
}

AgentConversationDeleteDialog::AgentConversationDeleteDialog(const QStringList& linkedWorktreePaths,
                                                             const QString& reference,
                                                             QWidget* parent)
    : QWidget(parent),
      deleteLinked_(new QCheckBox(static_cast<int>(linkedWorktreePaths.size()) > 1
                                      ? tr("Do you want to delete the %n worktrees linked to this "
                                           "conversation?",
                                           "", static_cast<int>(linkedWorktreePaths.size()))
                                      : tr("Do you want to delete worktrees linked to this "
                                           "conversation?"),
                                  this)),
      force_(
          new QCheckBox(tr("Force delete, discarding uncommitted and untracked changes"), this)) {
    const int linkedWorktreeCount = static_cast<int>(linkedWorktreePaths.size());
    setObjectName(QStringLiteral("conversationDeleteDialog"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    // The mock's words; a conversation with its own worktree also offers to remove it.
    const QString subject = reference.isEmpty() ? tr("This conversation") : reference;
    auto* message = new QLabel(
        linkedWorktreeCount > 0
            ? tr("%1 and its transcript are removed from this Mac. Archive keeps a conversation "
                 "you may need again.")
                  .arg(subject)
            : tr("%1 and its transcript are removed from this Mac. Its worktree and files stay. "
                 "Archive keeps a conversation you may need again.")
                  .arg(subject),
        this);
    message->setObjectName(QStringLiteral("conversationDeleteMessage"));
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    layout->addWidget(message);
    // What stays elsewhere, so "removed" is not read as removed everywhere.
    // T-60: the daemon deletes the Codex and Claude threads only this conversation used;
    // another provider's history (Cursor's) stays in that provider's own store.
    auto* retained = new QLabel(tr("Codex and Claude threads only this conversation used are "
                                   "deleted with it. Other providers, such as Cursor, keep "
                                   "their own history. Any encrypted relay copy remains until "
                                   "its retention expires."),
                                this);
    retained->setObjectName(QStringLiteral("conversationDeleteRetained"));
    retained->setWordWrap(true);
    const auto mute = [retained] {
        QPalette palette = retained->palette();
        palette.setColor(
            QPalette::WindowText,
            faifo::Tokens::color(u"text-muted", faifo::Appearance::instance().theme()));
        retained->setPalette(palette);
    };
    mute();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, retained, mute);
    layout->addWidget(retained);
    deleteLinked_->setObjectName(QStringLiteral("deleteLinkedWorktreeCheck"));
    deleteLinked_->setEnabled(linkedWorktreeCount > 0);
    if (linkedWorktreeCount <= 0)
        deleteLinked_->setToolTip(tr("This conversation is not linked to a dedicated worktree."));
    force_->setObjectName(QStringLiteral("forceDeleteWorktreeCheck"));
    force_->setEnabled(false);
    force_->setToolTip(tr("Removes the worktree even with uncommitted or untracked changes, which "
                          "are lost. Required when Git refuses a dirty, untracked, or locked "
                          "worktree."));
    layout->addWidget(deleteLinked_);
    // Nothing to remove: the mock's card, without the worktree choices.
    deleteLinked_->setVisible(linkedWorktreeCount > 0);
    force_->setVisible(linkedWorktreeCount > 0);
    if (linkedWorktreeCount > 0) {
        auto* paths = new QLabel(QStringList(linkedWorktreePaths).join(QLatin1Char('\n')), this);
        paths->setObjectName(QStringLiteral("linkedWorktreePaths"));
        paths->setTextInteractionFlags(Qt::TextSelectableByMouse);
        paths->setWordWrap(true);
        paths->setContentsMargins(22, 0, 0, 0);
        layout->addWidget(paths);
    }
    layout->addWidget(force_);
    // The consequence stays visible next to the choice instead of only in a tooltip.
    auto* forceWarning =
        new QLabel(tr("Uncommitted and untracked files in these worktrees are permanently "
                      "deleted. Commit or stash anything you want to keep first."),
                   this);
    forceWarning->setObjectName(QStringLiteral("forceDeleteWorktreeWarning"));
    forceWarning->setWordWrap(true);
    forceWarning->setContentsMargins(22, 0, 0, 0);
    forceWarning->setVisible(false);
    layout->addWidget(forceWarning);
    // Return confirms, as the dialog's default button did.
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* confirm = new QShortcut(QKeySequence(key), this);
        confirm->setContext(Qt::WidgetWithChildrenShortcut);
        connect(confirm, &QShortcut::activated, this, [this] {
            if (confirm_ != nullptr)
                confirm_->click();
        });
    }
    connect(deleteLinked_, &QCheckBox::toggled, this, [this](const bool checked) {
        force_->setEnabled(checked);
        if (!checked)
            force_->setChecked(false);
    });
    connect(force_, &QCheckBox::toggled, this, [this, forceWarning](const bool checked) {
        forceWarning->setVisible(checked);
        updateConfirm();
    });
}

void AgentConversationDeleteDialog::updateConfirm() {
    if (confirm_ != nullptr)
        confirm_->setText(force_->isChecked() ? tr("Delete and Discard Changes") : tr("Delete"));
}

faifo::Dialog* AgentConversationDeleteDialog::present(QWidget* anchor) {
    auto* card = new faifo::Dialog(tr("Delete conversation?"), anchor);
    card->setObjectName(QStringLiteral("conversationDeleteDialogCard"));
    card->setCardWidth(500); // the mock's deleteDialog, as Rename
    connect(card, &faifo::Dialog::finished, card, &QObject::deleteLater);
    card->setBody(this);
    auto* cancel = card->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    cancel->setObjectName(QStringLiteral("conversationDeleteCancel"));
    auto* archive = card->addButton(tr("Archive instead"), faifo::ButtonVariant::Secondary);
    archive->setObjectName(QStringLiteral("conversationDeleteArchive"));
    connect(archive, &QAbstractButton::clicked, card, [this, card] {
        emit archiveRequested();
        card->reject();
    });
    confirm_ = card->addButton(tr("Delete"), faifo::ButtonVariant::Danger);
    confirm_->setObjectName(QStringLiteral("conversationDeleteConfirm"));
    updateConfirm();
    connect(cancel, &QAbstractButton::clicked, card, &faifo::Dialog::reject);
    connect(confirm_, &QAbstractButton::clicked, card, &faifo::Dialog::accept);
    card->open();
    return card;
}

bool AgentConversationDeleteDialog::deleteLinkedWorktree() const {
    return deleteLinked_->isChecked();
}

bool AgentConversationDeleteDialog::forceDeleteWorktree() const { return force_->isChecked(); }

} // namespace ketplus
