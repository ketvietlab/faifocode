// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningHistory.h"
#include "teams/TeamPlanningRecovery.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoRecipes.h"
#include "FaifoSelect.h"
#include "FaifoTokens.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningParts.h"

#include <QFocusEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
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

// One round of the list: its number, stage and feature as a single target. The kit's NavItem
// holds one line only, so this row paints both with NavItem's own recipe.
class RoundRow final : public QAbstractButton {
  public:
    RoundRow(const QString& title, QString stage, QString feature, QWidget* parent)
        : QAbstractButton(parent), stage_(std::move(stage)), feature_(std::move(feature)) {
        setText(title);
        setCheckable(true);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto& appearance = faifo::Appearance::instance();
        connect(&appearance, &faifo::Appearance::themeChanged, this, qOverload<>(&QWidget::update));
        connect(&appearance, &faifo::Appearance::zoomChanged, this, &QWidget::updateGeometry);
    }

    [[nodiscard]] QSize sizeHint() const override {
        const int single = qRound(faifo::Appearance::instance().scaled(recipe().height));
        return {px(200), feature_.isEmpty() ? single : single + px(18)};
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto r = recipe();
        const auto& appearance = faifo::Appearance::instance();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(r.opacity);
        const qreal radius = appearance.scaled(r.radius);
        painter.setPen(Qt::NoPen);
        painter.setBrush(r.background);
        painter.drawRoundedRect(QRectF(rect()), radius, radius);
        if (r.focusRing.alpha()) {
            painter.setPen(QPen(r.focusRing, 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius - 1, radius - 1);
        }
        const qreal inset = appearance.scaled(r.paddingInline);
        const qreal single = appearance.scaled(r.height);
        const QRectF first(inset, 0, width() - 2 * inset, single);
        QFont small = font();
        small.setPixelSize(qRound(appearance.scaled(r.kbdFontPixels)));
        painter.setFont(small);
        painter.setPen(r.kbdText);
        painter.drawText(first, Qt::AlignRight | Qt::AlignVCenter, stage_);
        const qreal taken =
            QFontMetricsF(small).horizontalAdvance(stage_) + appearance.scaled(r.spacing);
        QFont label = font();
        label.setPixelSize(qRound(appearance.scaled(r.fontPixels)));
        label.setWeight(QFont::Weight(r.fontWeight));
        painter.setFont(label);
        painter.setPen(r.text);
        painter.drawText(first, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetricsF(label).elidedText(text(), Qt::ElideRight,
                                                         qMax<qreal>(0, first.width() - taken)));
        if (feature_.isEmpty())
            return;
        painter.setFont(small);
        painter.setPen(r.kbdText);
        painter.drawText(QRectF(inset, single - px(6), first.width(), px(20)),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetricsF(small).elidedText(feature_, Qt::ElideRight, first.width()));
    }

    // Like NavItem: the ring follows keyboard focus, not a click.
    void focusInEvent(QFocusEvent* event) override {
        if (event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason ||
            event->reason() == Qt::ShortcutFocusReason)
            visualFocus_ = true;
        else if (event->reason() != Qt::ActiveWindowFocusReason &&
                 event->reason() != Qt::PopupFocusReason)
            visualFocus_ = false;
        QAbstractButton::focusInEvent(event);
    }

  private:
    [[nodiscard]] faifo::NavItemRecipe recipe() const {
        return faifo::navItemRecipe(
            isChecked(), {underMouse(), isDown(), isEnabled(), visualFocus_ && hasFocus()},
            faifo::Appearance::instance().theme());
    }

    QString stage_;
    QString feature_;
    bool visualFocus_{false};
};

// The line between the list of rounds and the chosen one.
class ColumnRule final : public QWidget {
  public:
    explicit ColumnRule(QWidget* parent) : QWidget(parent) {
        setFixedWidth(1);
        connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
                qOverload<>(&QWidget::update));
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter(this).fillRect(rect(),
                                faifo::Tokens::color(QStringLiteral("panel-border"),
                                                     faifo::Appearance::instance().theme()));
    }
};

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
        if (!stacked)
            columns->addWidget(new ColumnRule(this));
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
        auto* item =
            new RoundRow(Tr::tr("Round %1").arg(number), stageLabel(stage), feature, nullptr);
        item->setObjectName(QStringLiteral("teamPlanningHistoryRound_%1").arg(number));
        item->setAccessibleName(
            Tr::tr("Round %1, %2 %3").arg(number).arg(stageLabel(stage), feature));
        const int index = static_cast<int>(list_.size());
        connect(item, &QAbstractButton::clicked, this, [this, index] { choose(index, false); });
        rounds_->addWidget(item);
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
        auto* line = new QHBoxLayout(head);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(px(12));
        auto* title = new Text(feature.isEmpty() ? Tr::tr("Round %1").arg(number) : feature, head,
                               Text::Fit::Elide);
        title->setObjectName(QStringLiteral("teamPlanningHistoryTitle"));
        title->setType(16, QFont::DemiBold);
        line->addWidget(title);
        line->addWidget(new faifo::Badge(stageLabel(stage), stageTone(stage), head));
        // The revision choice sits at the right edge.
        line->addStretch(1);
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
            line->addWidget(select);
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
        if (revision_ == 0 && view.value("recovery_candidate") == true &&
            !list_.at(chosen_).value("feature").toString().isEmpty() && teams_->isAvailable() &&
            !teams_->isReadOnly() &&
            teams_->team(teamId_).value_or(QJsonObject{}).value("planning_recovery_available") ==
                true) {
            const auto number = list_.at(chosen_).value("round").toInteger();
            auto* recover = new faifo::Button(Tr::tr("Recover merged pull request"));
            recover->setObjectName(QStringLiteral("teamPlanningRecover"));
            body_->layout()->addWidget(recover);
            connect(recover, &QAbstractButton::clicked, this,
                    [this, number] { openRecovery(window(), teams_, teamId_, number); });
        }
    }

    QPointer<TeamDirectory> teams_;
    QString teamId_;
    QList<QJsonObject> list_;
    QList<RoundRow*> items_;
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
