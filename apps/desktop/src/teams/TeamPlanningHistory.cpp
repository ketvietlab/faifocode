// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningHistory.h"

#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoNavItem.h"
#include "FaifoSelect.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningParts.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

namespace faifocode::team_planning {
namespace {

using team_page::px;
using team_page::Text;
using Tr = TeamPage;

void clear(QLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

QString revisionLabel(const QJsonObject& revision) {
    const auto number = revision.value(QStringLiteral("revision")).toInteger();
    const int issues = revision.value(QStringLiteral("issues")).toInt();
    const auto state = revision.value(QStringLiteral("document_state")).toString();
    const auto what = issues == 1  ? Tr::tr("1 issue")
                      : issues > 1 ? Tr::tr("%1 issues").arg(issues)
                                   : documentStateLabel(state);
    return Tr::tr("Revision %1 · %2").arg(number).arg(what);
}

class History final : public QWidget {
  public:
    History(TeamDirectory* teams, QString teamId, const bool stacked, QWidget* parent = nullptr)
        : QWidget(parent), teams_(teams), teamId_(std::move(teamId)) {
        auto* columns =
            new QBoxLayout(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, this);
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(px(16));
        auto* side = new QWidget(this);
        side->setObjectName(QStringLiteral("teamPlanningHistoryRounds"));
        side->setAccessibleName(Tr::tr("Planning rounds"));
        if (!stacked)
            side->setFixedWidth(px(230));
        auto* sideBox = new QVBoxLayout(side);
        sideBox->setContentsMargins(0, 0, 0, 0);
        sideBox->setSpacing(px(2));
        rounds_ = new QVBoxLayout;
        rounds_->setSpacing(px(2));
        sideBox->addLayout(rounds_);
        more_ = new faifo::Button(Tr::tr("Show older rounds"), faifo::ButtonVariant::Ghost, side);
        more_->setObjectName(QStringLiteral("teamPlanningHistoryMore"));
        more_->setControlSize(faifo::ControlSize::Small);
        more_->hide();
        connect(more_, &QAbstractButton::clicked, this, [this] { readPage(); });
        sideBox->addWidget(more_, 0, Qt::AlignLeft);
        sideBox->addStretch(1);
        columns->addWidget(side, 0);
        auto* detail = new QWidget(this);
        detail->setObjectName(QStringLiteral("teamPlanningHistoryDetail"));
        detail_ = new QVBoxLayout(detail);
        detail_->setContentsMargins(0, 0, 0, 0);
        detail_->setSpacing(px(8));
        detail_->setAlignment(Qt::AlignTop);
        columns->addWidget(detail, 1);
        status_ = new Text({}, side);
        status_->setObjectName(QStringLiteral("teamPlanningHistoryStatus"));
        status_->setTone(QStringLiteral("text-secondary"));
        sideBox->insertWidget(0, status_);
        readPage();
    }

  private:
    void readPage() {
        if (pending_)
            return;
        if (!teams_ || !teams_->isAvailable()) {
            say(Tr::tr("Planning history needs a connection to FaifoEngine."), true);
            return;
        }
        pending_ = true;
        more_->setEnabled(false);
        if (list_.isEmpty())
            say(Tr::tr("Loading rounds…"), false);
        QJsonObject request{{"team_id", teamId_}};
        if (before_ > 0)
            request.insert(QStringLiteral("before"), before_);
        teams_->request(
            QStringLiteral("team.planning.history"), request,
            [self = QPointer<History>(this)](const QJsonObject& result, const QString& error) {
                if (self)
                    self->takePage(result, error);
            });
    }

    void takePage(const QJsonObject& result, const QString& error) {
        pending_ = false;
        more_->setEnabled(true);
        if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool()) {
            say(Tr::tr("Planning history is not available. Try again."), true);
            more_->setText(Tr::tr("Try again"));
            more_->show();
            return;
        }
        status_->hide();
        const bool first = list_.isEmpty();
        for (const auto& value : result.value(QStringLiteral("rounds")).toArray())
            addRound(value.toObject());
        const auto next = result.value(QStringLiteral("next_before")).toInteger();
        const bool hasMore = result.value(QStringLiteral("has_more")).toBool() && next > 0;
        before_ = hasMore ? next : before_;
        more_->setText(Tr::tr("Show older rounds"));
        more_->setVisible(hasMore);
        if (list_.isEmpty())
            say(Tr::tr("No planning round is recorded yet."), false);
        else if (first)
            choose(0, true);
    }

    void say(const QString& text, const bool warns) {
        status_->setText(text);
        status_->setTone(warns ? QStringLiteral("warning") : QStringLiteral("text-secondary"));
        status_->show();
    }

    void addRound(const QJsonObject& round) {
        const auto number = round.value(QStringLiteral("round")).toInteger();
        const auto stage = round.value(QStringLiteral("stage")).toString();
        const auto feature = round.value(QStringLiteral("feature")).toString();
        auto* row = new QWidget;
        auto* lines = new QVBoxLayout(row);
        lines->setContentsMargins(0, 0, 0, 0);
        lines->setSpacing(0);
        auto* item = new faifo::NavItem(Tr::tr("Round %1").arg(number), {}, row);
        item->setObjectName(QStringLiteral("teamPlanningHistoryRound_%1").arg(number));
        item->setCheckable(true);
        item->setFocusPolicy(Qt::StrongFocus);
        item->setShortcutText(stageLabel(stage));
        item->setAccessibleName(
            Tr::tr("Round %1, %2 %3").arg(number).arg(stageLabel(stage), feature));
        const int index = static_cast<int>(list_.size());
        connect(item, &QAbstractButton::clicked, this, [this, index] { choose(index, false); });
        lines->addWidget(item);
        if (!feature.isEmpty()) {
            auto* name = new Text(feature, row, Text::Fit::Elide);
            name->setType(12.5);
            name->setTone(QStringLiteral("text-secondary"));
            name->setContentsMargins(px(10), 0, px(10), px(4));
            lines->addWidget(name);
        }
        rounds_->addWidget(row);
        list_.append(round);
        items_.append(item);
    }

    void choose(const int index, const bool focus) {
        for (int at = 0; at < items_.size(); ++at)
            items_.at(at)->setChecked(at == index);
        if (focus)
            items_.at(index)->setFocus(Qt::OtherFocusReason);
        chosen_ = index;
        revision_ = 0;
        buildHead();
        readRound();
    }

    void buildHead() {
        clear(detail_);
        const auto round = list_.at(chosen_);
        const auto number = round.value(QStringLiteral("round")).toInteger();
        const auto stage = round.value(QStringLiteral("stage")).toString();
        const auto feature = round.value(QStringLiteral("feature")).toString();
        auto* head = new QWidget;
        auto* flow = new team_page::Flow(head, px(12), px(8));
        auto* title = new Text(feature.isEmpty() ? Tr::tr("Round %1").arg(number) : feature, head,
                               Text::Fit::Elide);
        title->setObjectName(QStringLiteral("teamPlanningHistoryTitle"));
        title->setType(16, QFont::DemiBold);
        flow->addWidget(title);
        flow->addWidget(new faifo::Badge(stageLabel(stage), stageTone(stage), head));
        const auto revisions = round.value(QStringLiteral("revisions")).toArray();
        if (!revisions.isEmpty()) {
            auto* select = new faifo::Select(head);
            select->setObjectName(QStringLiteral("teamPlanningHistoryRevision"));
            select->setAccessibleName(Tr::tr("Revision"));
            for (const auto& value : revisions)
                select->addItem(revisionLabel(value.toObject()),
                                value.toObject().value(QStringLiteral("revision")).toInteger());
            connect(select, &QComboBox::activated, this, [this, select](const int row) {
                // The first one is the current check; the engine gives it whole.
                revision_ = row == 0 ? 0 : select->itemData(row).toLongLong();
                readRound();
            });
            flow->addWidget(select);
        }
        detail_->addWidget(head);
        sentence_ = new Text({}, this);
        sentence_->setObjectName(QStringLiteral("teamPlanningHistorySentence"));
        sentence_->setType(13);
        sentence_->setTone(QStringLiteral("text-secondary"));
        detail_->addWidget(sentence_);
        body_ = new QWidget;
        body_->setObjectName(QStringLiteral("teamPlanningHistoryBody"));
        auto* bodyBox = new QVBoxLayout(body_);
        bodyBox->setContentsMargins(0, 0, 0, 0);
        detail_->addWidget(body_);
    }

    void readRound() {
        const auto number = list_.at(chosen_).value(QStringLiteral("round")).toInteger();
        const int generation = ++generation_;
        clear(body_->layout());
        sentence_->setText(Tr::tr("Loading…"));
        QJsonObject request{{"team_id", teamId_}, {"round", number}};
        if (revision_ > 0)
            request.insert(QStringLiteral("revision"), revision_);
        teams_->request(QStringLiteral("team.planning.round.get"), request,
                        [self = QPointer<History>(this), generation](const QJsonObject& result,
                                                                     const QString& error) {
                            if (self && generation == self->generation_)
                                self->takeRound(result, error);
                        });
    }

    void takeRound(const QJsonObject& result, const QString& error) {
        const auto view = result.value(QStringLiteral("planning")).toObject();
        if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool() || view.isEmpty()) {
            sentence_->setText(Tr::tr("This round is not available. Choose it again to retry."));
            return;
        }
        sentence_->setText(revision_ > 0 ? Tr::tr("An earlier check. Later checks replaced it.")
                                         : historySentence(view));
        if (!view.value(QStringLiteral("documents")).toArray().isEmpty())
            body_->layout()->addWidget(documentList(view, body_));
        else if (!view.value(QStringLiteral("steps")).toArray().isEmpty() &&
                 !closed(view.value(QStringLiteral("stage")).toString()))
            body_->layout()->addWidget(new Steps(steps(view), body_));
    }

    QPointer<TeamDirectory> teams_;
    QString teamId_;
    QList<QJsonObject> list_;
    QList<faifo::NavItem*> items_;
    QVBoxLayout* rounds_{nullptr};
    QVBoxLayout* detail_{nullptr};
    faifo::Button* more_{nullptr};
    Text* status_{nullptr};
    Text* sentence_{nullptr};
    QWidget* body_{nullptr};
    qint64 before_{0};
    qint64 revision_{0};
    int chosen_{0};
    int generation_{0};
    bool pending_{false};
};

} // namespace

void openHistory(QWidget* anchor, TeamDirectory* teams, const QString& teamId) {
    auto* dialog = new faifo::Dialog(Tr::tr("Planning history"), anchor);
    dialog->setObjectName(QStringLiteral("teamPlanningHistoryDialog"));
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* close = dialog->addButton(Tr::tr("Close"), faifo::ButtonVariant::Ghost);
    QObject::connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    const bool stacked = anchor->window()->width() < px(720);
    auto* history = new History(teams, teamId, stacked);
    dialog->setBody(team_dialogs::scrolling(history, anchor));
    dialog->setCardWidth(860);
    dialog->setCardHeight(600);
    dialog->open();
}

} // namespace faifocode::team_planning
