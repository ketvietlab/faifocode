#include "teams/TeamDeleteWorktrees.h"

#include "FaifoBanner.h"
#include "FaifoToggle.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamWorktreeDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

using team_page::Text;

// The indicator and its spacing: the lines under a row start where its label does.
constexpr int indent = 28;

QString tr(const char* text) { return QCoreApplication::translate("TeamDeleteWorktrees", text); }

int number(const QJsonObject& row, const char* key) {
    return row.value(QLatin1String(key)).toInt();
}

QString pathOf(const QJsonObject& row) { return row.value(QStringLiteral("path")).toString(); }

QString homeShortened(const QString& path) {
    const QString home = QDir::homePath();
    return path.startsWith(home + QLatin1Char('/')) ? QLatin1Char('~') + path.mid(home.size())
                                                    : path;
}

QString files(const int count) {
    return count == 1 ? tr("1 uncommitted file") : tr("%1 uncommitted files").arg(count);
}

QString commits(const int count) {
    return count == 1 ? tr("1 commit not pushed") : tr("%1 commits not pushed").arg(count);
}

Text* line(const QString& text, QWidget* parent, const char* tone,
           const Text::Fit fit = Text::Fit::Wrap) {
    auto* label = new Text(text, parent, fit);
    label->setTone(QLatin1String(tone));
    label->setType(12);
    return label;
}

} // namespace

TeamDeleteWorktrees::TeamDeleteWorktrees(const QJsonObject& team, QWidget* parent)
    : QWidget(parent), team_(team), summary_(line({}, this, "text-secondary")),
      status_(line(tr("Checking worktrees…"), this, "text-muted")), scroll_(new QScrollArea(this)),
      failed_(new faifo::Banner(faifo::BannerTone::Warning, tr("The worktrees could not be listed"),
                                {}, this)),
      loses_(new faifo::Banner(faifo::BannerTone::Danger, {}, {}, this)),
      branches_(line(tr("Branches stay in the repository. The repository folder itself is never "
                        "deleted."),
                     this, "text-muted")) {
    setObjectName(QStringLiteral("teamDeleteWorktreeList"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(8));
    auto* head = new QHBoxLayout;
    auto* title = new Text(tr("Worktrees"), this);
    title->setType(13, QFont::DemiBold);
    head->addWidget(title, 1);
    head->addWidget(summary_);
    layout->addLayout(head);
    status_->setObjectName(QStringLiteral("teamDeleteWorktreeStatus"));
    summary_->setObjectName(QStringLiteral("teamDeleteWorktreeSummary"));
    layout->addWidget(status_);
    scroll_->setObjectName(QStringLiteral("teamDeleteWorktreeScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->viewport()->setAutoFillBackground(false);
    scroll_->hide();
    layout->addWidget(scroll_);
    failed_->setObjectName(QStringLiteral("teamDeleteWorktreeError"));
    failed_->hide();
    layout->addWidget(failed_);
    loses_->setObjectName(QStringLiteral("teamDeleteWorktreeLoses"));
    loses_->hide();
    layout->addWidget(loses_);
    branches_->hide();
    layout->addWidget(branches_);
}

void TeamDeleteWorktrees::setRows(const QJsonArray& rows) {
    rows_ = rows;
    loading_ = false;
    status_->hide();
    if (rows_.isEmpty()) {
        hide();
        emit changed();
        return;
    }
    failed_->hide();
    show();
    scroll_->show();
    branches_->show();
    rebuild();
}

void TeamDeleteWorktrees::setError(const QString& error) {
    loading_ = false;
    status_->hide();
    // Nothing of an earlier list is shown or sent any more.
    rows_ = {};
    entries_.clear();
    all_ = nullptr;
    delete scroll_->takeWidget();
    scroll_->hide();
    loses_->hide();
    branches_->hide();
    summary_->clear();
    show();
    failed_->setMessage(tr("%1 Every worktree stays.").arg(error));
    failed_->show();
    emit changed();
}

void TeamDeleteWorktrees::setDeletesConversations(const bool deletes) {
    if (deletesConversations_ == deletes)
        return;
    deletesConversations_ = deletes;
    if (!rows_.isEmpty())
        rebuild();
}

TeamDeleteWorktrees::Group TeamDeleteWorktrees::group(const QJsonObject& row) const {
    if (!row.value(QStringLiteral("blocked")).toString().isEmpty() ||
        (!deletesConversations_ && !row.value(QStringLiteral("session_ids")).toArray().isEmpty()))
        return Group::Locked;
    return number(row, "uncommitted") > 0 || number(row, "unpushed") > 0 ? Group::Work
                                                                         : Group::Safe;
}

bool TeamDeleteWorktrees::ticked(const QJsonObject& row) const {
    const Group which = group(row);
    if (which == Group::Locked)
        return false;
    const auto found = chosen_.constFind(pathOf(row));
    // Keeping never loses anything, so an untick holds whatever changed.
    if (found != chosen_.constEnd() &&
        (!found->on || found->mark == row.value(QStringLiteral("mark"))))
        return found->on;
    return which == Group::Safe;
}

QStringList TeamDeleteWorktrees::kept() const {
    QStringList paths;
    for (auto it = chosen_.constBegin(); it != chosen_.constEnd(); ++it)
        if (!it->on)
            paths.append(it.key());
    return paths;
}

void TeamDeleteWorktrees::keep(const QStringList& paths) {
    for (const QString& path : paths)
        chosen_.insert(path, {});
}

QJsonArray TeamDeleteWorktrees::chosen() const {
    QJsonArray result;
    for (const QJsonValue& value : chosenRows())
        result.append(
            QJsonObject{{QStringLiteral("path"), pathOf(value.toObject())},
                        {QStringLiteral("mark"), value.toObject().value(QStringLiteral("mark"))}});
    return result;
}

QJsonArray TeamDeleteWorktrees::chosenRows() const {
    QJsonArray result;
    for (const QJsonValue& value : rows_)
        if (ticked(value.toObject()))
            result.append(value);
    return result;
}

// "T-4 · done", or the member's name for a worktree of its own.
QString TeamDeleteWorktrees::owner(const QJsonObject& row) const {
    const QString task = row.value(QStringLiteral("task_id")).toString();
    if (!task.isEmpty()) {
        QString state = row.value(QStringLiteral("task_state")).toString();
        state.replace(QLatin1Char('_'), QLatin1Char(' '));
        return task + QStringLiteral(" · ") + state;
    }
    const QJsonArray sessions = row.value(QStringLiteral("session_ids")).toArray();
    for (const QJsonValue& value : team_.value(QStringLiteral("members")).toArray()) {
        const QJsonObject member = value.toObject();
        if (sessions.contains(member.value(QStringLiteral("session_id"))) &&
            !member.value(QStringLiteral("name")).toString().isEmpty())
            return member.value(QStringLiteral("name")).toString();
    }
    return row.value(QStringLiteral("title")).toString();
}

void TeamDeleteWorktrees::rebuild() {
    const int scrolled = scroll_->widget() ? scroll_->verticalScrollBar()->value() : 0;
    entries_.clear();
    all_ = nullptr;
    auto* content = new QWidget;
    content->setAutoFillBackground(false);
    auto* list = new QVBoxLayout(content);
    list->setContentsMargins(0, 0, team_page::px(6), 0);
    list->setSpacing(team_page::px(8));
    for (const Group which : {Group::Safe, Group::Work, Group::Locked})
        addGroup(list, which);
    list->addStretch(1);
    scroll_->setWidget(content);
    content->setAutoFillBackground(false);
    scroll_->verticalScrollBar()->setValue(scrolled);
    refresh();
}

void TeamDeleteWorktrees::addGroup(QVBoxLayout* list, const Group which) {
    QJsonArray rows;
    for (const QJsonValue& value : std::as_const(rows_))
        if (group(value.toObject()) == which)
            rows.append(value);
    if (rows.isEmpty())
        return;
    QWidget* content = list->parentWidget();
    if (which == Group::Safe) {
        // Ticked only when every row of the group is: one click ticks or unticks them all.
        all_ = new faifo::Checkbox(tr("Nothing to lose"), content);
        all_->setObjectName(QStringLiteral("teamDeleteWorktreesAll"));
        connect(all_, &QAbstractButton::clicked, this, [this](const bool checked) {
            for (const Entry& entry : std::as_const(entries_))
                if (group(entry.row) == Group::Safe)
                    entry.box->setChecked(checked);
        });
        list->addWidget(all_);
        list->addWidget(
            line(tr("Clean, and every commit is on a remote branch."), content, "text-muted"));
    } else {
        auto* title = new Text(which == Group::Work ? tr("Has work only on this Mac")
                                                    : tr("Cannot be deleted now"),
                               content);
        title->setType(13, QFont::DemiBold);
        list->addWidget(title);
        if (which == Group::Work)
            list->addWidget(line(tr("Kept unless you tick it."), content, "text-muted"));
    }
    for (const QJsonValue& value : std::as_const(rows)) {
        const QJsonObject row = value.toObject();
        auto* item = new QWidget(content);
        auto* column = new QVBoxLayout(item);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(team_page::px(2));
        auto* top = new QHBoxLayout;
        const QString branch = row.value(QStringLiteral("branch")).toString();
        auto* box = new faifo::Checkbox(branch.isEmpty() ? tr("No branch") : branch, item);
        box->setObjectName(QStringLiteral("teamDeleteWorktree"));
        box->setProperty("path", pathOf(row));
        box->setWordWrap(true);
        box->setChecked(ticked(row));
        box->setEnabled(which != Group::Locked);
        top->addWidget(box, 1);
        top->addWidget(line(team_storage::size(row.value(QStringLiteral("size_bytes")).toInteger()),
                            item, "text-secondary"));
        auto* state = line({}, item, "text-muted");
        top->addWidget(state);
        column->addLayout(top);

        const auto under = [&](Text* text) {
            text->setContentsMargins(team_page::px(indent), 0, 0, 0);
            column->addWidget(text);
        };
        under(line(owner(row) + QStringLiteral(" · ") + homeShortened(pathOf(row)), item,
                   "text-muted", Text::Fit::ElideMiddle));
        QStringList reasons;
        const QString blocked = row.value(QStringLiteral("blocked")).toString();
        if (!blocked.isEmpty()) {
            reasons.append(blocked);
        } else if (which == Group::Locked) {
            reasons.append(tr("Its conversation stays and works here."));
        } else {
            if (const int count = number(row, "uncommitted"); count > 0)
                reasons.append(files(count));
            if (const int count = number(row, "unpushed"); count > 0)
                reasons.append(commits(count));
        }
        if (!reasons.isEmpty())
            under(line(reasons.join(QStringLiteral(" · ")), item,
                       which == Group::Locked ? "text-secondary" : "warning"));
        list->addWidget(item);
        entries_.append({row, box, state});
        connect(box, &QAbstractButton::toggled, this, [this, row](const bool on) {
            chosen_.insert(pathOf(row), {on, row.value(QStringLiteral("mark"))});
            refresh();
        });
    }
}

void TeamDeleteWorktrees::refresh() {
    int removed = 0;
    int safe = 0;
    int safeTicked = 0;
    int uncommitted = 0;
    int unpushed = 0;
    qint64 freed = 0;
    QStringList branches;
    for (const Entry& entry : std::as_const(entries_)) {
        const bool on = ticked(entry.row);
        entry.state->setText(on ? tr("Delete") : tr("Keep"));
        entry.state->setTone(on ? QStringLiteral("danger") : QStringLiteral("text-muted"));
        if (group(entry.row) == Group::Safe) {
            ++safe;
            safeTicked += on;
        }
        if (!on)
            continue;
        ++removed;
        freed += entry.row.value(QStringLiteral("size_bytes")).toInteger();
        if (const int count = number(entry.row, "uncommitted"); count > 0) {
            uncommitted += count;
            unpushed += number(entry.row, "unpushed");
            branches.append(entry.row.value(QStringLiteral("branch")).toString());
        }
    }
    if (all_)
        all_->setChecked(safe > 0 && safeTicked == safe);
    summary_->setText(tr("Delete %1, keep %2 · frees %3")
                          .arg(removed)
                          .arg(entries_.size() - removed)
                          .arg(team_storage::size(freed)));
    loses_->setVisible(uncommitted > 0);
    if (uncommitted > 0) {
        loses_->setTitle(uncommitted == 1
                             ? tr("1 uncommitted file will be gone for good")
                             : tr("%1 uncommitted files will be gone for good").arg(uncommitted));
        QString message = branches.join(QStringLiteral(", ")) + QLatin1Char('.');
        if (unpushed > 0)
            message +=
                QLatin1Char(' ') +
                (unpushed == 1
                     ? tr("The 1 commit that is not pushed stays on the branch.")
                     : tr("The %1 commits that are not pushed stay on the branch.").arg(unpushed));
        loses_->setMessage(message);
    }
    // As tall as its rows up to what the window leaves; past that it scrolls.
    const int room = qMax(160, window()->height() - team_page::px(420));
    scroll_->setFixedHeight(qMin(scroll_->widget()->sizeHint().height(), room));
    emit changed();
}

} // namespace faifocode
