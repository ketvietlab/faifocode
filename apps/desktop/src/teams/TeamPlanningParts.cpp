// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningParts.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

namespace faifocode::team_planning {
namespace {

using team_page::px;
using team_page::Text;
using Tr = TeamPage;

QColor tone(const char* name) {
    return faifo::Tokens::color(QString::fromLatin1(name), faifo::Appearance::instance().theme());
}

QFont fontOf(QFont font, const qreal pixels, const int weight = QFont::Normal) {
    font.setPixelSize(px(pixels));
    font.setWeight(static_cast<QFont::Weight>(weight));
    return font;
}

// The mock's 16x16 drawings: ok, warning, wait, none (dashed) and dash.
class Glyph final : public QWidget {
  public:
    Glyph(QString code, QString colour, QWidget* parent)
        : QWidget(parent), code_(std::move(code)), colour_(std::move(colour)) {
        setFixedSize(px(18), px(18));
        setFocusPolicy(Qt::NoFocus);
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(width() / 16.0, height() / 16.0);
        const auto ink = faifo::Tokens::color(colour_, faifo::Appearance::instance().theme());
        QPen pen(ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        if (code_ == QStringLiteral("warning")) {
            painter.drawPolygon(QPolygonF{{8, 2.6}, {14, 13}, {2, 13}});
            painter.drawLine(QPointF(8, 6.6), QPointF(8, 9.4));
            painter.drawPoint(QPointF(8, 11.2));
            return;
        }
        if (code_ == QStringLiteral("none")) {
            pen.setDashPattern({1.4, 1.8});
            painter.setPen(pen);
        }
        painter.drawEllipse(QPointF(8, 8), 6, 6);
        if (code_ == QStringLiteral("ok"))
            painter.drawPolyline(QPolygonF{{5.5, 8.2}, {7.3, 10}, {10.5, 6.4}});
        else if (code_ == QStringLiteral("wait"))
            painter.drawPolyline(QPolygonF{{8, 4.8}, {8, 8}, {10, 9.4}});
        else if (code_ == QStringLiteral("dash"))
            painter.drawLine(QPointF(5.6, 8), QPointF(10.4, 8));
    }

  private:
    QString code_;
    QString colour_;
};

// Paths shorten to what differs between the documents of one feature.
QString shortPath(const QString& path, const QString& feature) {
    const auto prefix = QStringLiteral("specs/%1/").arg(feature);
    return !feature.isEmpty() && path.startsWith(prefix) ? path.mid(prefix.size()) : path;
}

QString placeLabel(const QJsonObject& place, const QString& feature) {
    const auto id = place.value(QStringLiteral("id")).toString();
    const int line = place.value(QStringLiteral("line")).toInt();
    QStringList parts;
    if (!id.isEmpty())
        parts.append(id);
    else if (const auto path = place.value(QStringLiteral("path")).toString(); !path.isEmpty())
        parts.append(shortPath(path, feature));
    if (line > 0)
        parts.append(Tr::tr("line %1").arg(line));
    return parts.join(QStringLiteral(" · "));
}

// The sentences whose places lie in one document (or, with an empty path, in none shown).
QWidget* issueBlock(const QJsonArray& groups, const QString& feature, QWidget* parent) {
    auto* block = new Callout(QStringLiteral("warning"), parent);
    block->setObjectName(QStringLiteral("teamPlanningIssue"));
    auto* lines = new QVBoxLayout(block);
    lines->setContentsMargins(px(12), px(10), px(12), px(10));
    lines->setSpacing(px(6));
    for (const auto& value : groups) {
        const auto group = value.toObject();
        auto* message = new Text(group.value(QStringLiteral("message")).toString(), block);
        message->setObjectName(QStringLiteral("teamPlanningIssueMessage"));
        message->setType(13, QFont::DemiBold);
        lines->addWidget(message);
        auto* chips = new QWidget(block);
        auto* flow = new team_page::Flow(chips, px(6), px(6));
        for (const auto& place : group.value(QStringLiteral("places")).toArray()) {
            const auto text = placeLabel(place.toObject(), feature);
            if (text.isEmpty())
                continue;
            auto* chip = new Text(text, chips);
            chip->setObjectName(QStringLiteral("teamPlanningIssuePlace"));
            chip->setType(12, QFont::Normal, true);
            chip->setTone(QStringLiteral("text-secondary"));
            chips->setMinimumWidth(0);
            flow->addWidget(chip);
        }
        if (flow->count() > 0)
            lines->addWidget(chips);
        else
            delete chips;
    }
    return block;
}

// The groups cut down to the places the filter keeps.
QJsonArray placesWhere(const QJsonArray& groups, const std::function<bool(const QString&)>& keep) {
    QJsonArray result;
    for (const auto& value : groups) {
        auto group = value.toObject();
        QJsonArray places;
        for (const auto& place : group.value(QStringLiteral("places")).toArray())
            if (keep(place.toObject().value(QStringLiteral("path")).toString()))
                places.append(place);
        if (places.isEmpty())
            continue;
        group.insert(QStringLiteral("places"), places);
        result.append(group);
    }
    return result;
}

int placeCount(const QJsonArray& groups) {
    int number = 0;
    for (const auto& value : groups)
        number += value.toObject().value(QStringLiteral("places")).toArray().size();
    return number;
}

} // namespace

Steps::Steps(const QList<Step>& steps, QWidget* parent) : QWidget(parent), steps_(steps) {
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    QStringList spoken;
    for (int index = 0; index < steps_.size(); ++index) {
        const auto& step = steps_.at(index);
        spoken.append(Tr::tr("Step %1 of %2, %3: %4")
                          .arg(index + 1)
                          .arg(steps_.size())
                          .arg(step.title, step.caption));
    }
    setAccessibleName(spoken.join(QStringLiteral(". ")));
}

bool Steps::stacked(const int width) { return width < px(480); }

QSize Steps::sizeHint() const { return {px(480), heightForWidth(px(480))}; }

QSize Steps::minimumSizeHint() const { return {px(200), heightForWidth(px(480))}; }

int Steps::heightForWidth(const int width) const {
    const int rows = static_cast<int>(steps_.size());
    return stacked(width) ? rows * px(36) - px(12) : px(72);
}

void Steps::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    setFixedHeight(heightForWidth(width()));
}

void Steps::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool down = stacked(width());
    const int count = static_cast<int>(steps_.size());
    if (count == 0)
        return;
    const qreal column = static_cast<qreal>(width()) / count;
    const qreal diameter = px(24);
    for (int index = 0; index < count; ++index) {
        const auto& step = steps_.at(index);
        const bool done = step.state == QStringLiteral("done");
        const bool now = step.state == QStringLiteral("now");
        const bool problem = step.state == QStringLiteral("problem");
        const QPointF corner = down ? QPointF(0, index * px(36)) : QPointF(index * column, 0);
        const QRectF dot(corner + QPointF(1, 1), QSizeF(diameter - 2, diameter - 2));
        if (index + 1 < count) {
            painter.setPen(QPen(tone(done ? "positive" : "border-strong"), px(2), Qt::SolidLine,
                                Qt::RoundCap));
            if (down)
                painter.drawLine(corner + QPointF(diameter / 2, diameter + px(3)),
                                 corner + QPointF(diameter / 2, px(33)));
            else
                painter.drawLine(corner + QPointF(diameter + px(6), diameter / 2),
                                 corner + QPointF(column - px(6), diameter / 2));
        }
        const auto ink = tone(done      ? "positive"
                              : now     ? "accent-text"
                              : problem ? "warning"
                                        : "border-strong");
        painter.setPen(QPen(ink, px(2)));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(dot);
        painter.setFont(fontOf(font(), 12, QFont::DemiBold));
        if (done) {
            const qreal unit = diameter / 24;
            painter.drawPolyline(QPolygonF{corner + QPointF(7, 12) * unit,
                                           corner + QPointF(10.5, 15.5) * unit,
                                           corner + QPointF(17, 8.5) * unit});
        } else {
            painter.setPen(step.state == QStringLiteral("waiting") ? tone("text-muted") : ink);
            painter.drawText(dot, Qt::AlignCenter,
                             problem ? QStringLiteral("!") : QString::number(index + 1));
        }
        const bool waiting = step.state == QStringLiteral("waiting");
        const QColor captionInk = tone(now       ? "accent-text"
                                       : problem ? "warning"
                                                 : "text-secondary");
        const QFont title = fontOf(font(), 14, waiting ? QFont::Medium : QFont::DemiBold);
        const QFont caption = fontOf(font(), 12.5);
        painter.setPen(tone(waiting ? "text-secondary" : "text-main"));
        painter.setFont(title);
        if (down) {
            const qreal left = diameter + px(10);
            const QRectF row(left, corner.y(), width() - left, diameter);
            painter.drawText(row, Qt::AlignLeft | Qt::AlignVCenter, step.title);
            const qreal used = QFontMetricsF(title).horizontalAdvance(step.title) + px(10);
            painter.setFont(caption);
            painter.setPen(captionInk);
            painter.drawText(row.adjusted(used, 0, 0, 0), Qt::AlignRight | Qt::AlignVCenter,
                             QFontMetrics(caption).elidedText(step.caption, Qt::ElideRight,
                                                              qRound(row.width() - used)));
            continue;
        }
        const qreal room = column - px(8);
        painter.drawText(QRectF(corner.x(), px(32), room, px(20)), Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(title).elidedText(step.title, Qt::ElideRight, qRound(room)));
        painter.setFont(caption);
        painter.setPen(captionInk);
        painter.drawText(
            QRectF(corner.x(), px(52), room, px(18)), Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(caption).elidedText(step.caption, Qt::ElideRight, qRound(room)));
    }
}

Callout::Callout(const QString& kind, QWidget* parent) : QFrame(parent) {
    setProperty("kind", kind);
}

void Callout::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto kind = property("kind").toString();
    const bool owner = kind == QStringLiteral("owner");
    const bool warning = kind == QStringLiteral("warning");
    painter.setBrush(tone(owner ? "accent-subtle" : warning ? "warning-bg" : "surface-hover"));
    if (owner || warning)
        painter.setPen(tone(owner ? "accent-border" : "warning-border"));
    else
        painter.setPen(Qt::NoPen);
    const qreal radius = px(9);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

Skeleton::Skeleton(QWidget* parent) : QWidget(parent) {
    setAccessibleName(Tr::tr("Loading Planning"));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

QSize Skeleton::sizeHint() const { return {px(240), px(66)}; }

void Skeleton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(tone("border-strong"));
    int top = 0;
    for (const int share : {80, 55, 68}) {
        painter.drawRoundedRect(QRectF(0, top, width() * share / 100.0, px(10)), px(5), px(5));
        top += px(26);
    }
}

QWidget* statusIcon(const QString& code, const QString& colour, QWidget* parent) {
    return new Glyph(code, colour, parent);
}

QWidget* documentList(const QJsonObject& view, QWidget* parent) {
    auto* list = new QWidget(parent);
    list->setObjectName(QStringLiteral("teamPlanningDocuments"));
    auto* rows = new QVBoxLayout(list);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    const auto feature = view.value(QStringLiteral("feature")).toString();
    const auto groups = view.value(QStringLiteral("document_issues")).toArray();
    const auto documents = view.value(QStringLiteral("documents")).toArray();
    QStringList paths;
    QString blocker;
    for (const auto& value : documents) {
        const auto document = value.toObject();
        const auto path = document.value(QStringLiteral("path")).toString();
        if (!path.isEmpty())
            paths.append(path);
        if (blocker.isEmpty() &&
            document.value(QStringLiteral("state")) == QStringLiteral("issues"))
            blocker = documentName(document.value(QStringLiteral("id")).toString());
    }
    for (const auto& value : documents) {
        const auto document = value.toObject();
        const auto id = document.value(QStringLiteral("id")).toString();
        const auto state = document.value(QStringLiteral("state")).toString();
        const auto path = document.value(QStringLiteral("path")).toString();
        const auto own =
            path.isEmpty() ? QJsonArray{}
                           : placesWhere(groups, [&path](const QString& at) { return at == path; });
        auto status = documentStateLabel(state);
        const int places = placeCount(own);
        if (state == QStringLiteral("issues") && places > 0)
            status = places == 1 ? Tr::tr("1 issue") : Tr::tr("%1 issues").arg(places);
        else if (state == QStringLiteral("waiting") && !blocker.isEmpty())
            status = Tr::tr("Waits for %1").arg(blocker);
        const bool ready = state == QStringLiteral("ready");
        const bool warns = state == QStringLiteral("issues") ||
                           state == QStringLiteral("missing") ||
                           state == QStringLiteral("unreadable");
        const QString glyph = ready                                    ? QStringLiteral("ok")
                              : warns                                  ? QStringLiteral("warning")
                              : state == QStringLiteral("waiting")     ? QStringLiteral("wait")
                              : state == QStringLiteral("not_checked") ? QStringLiteral("none")
                                                                       : QStringLiteral("dash");
        const QString colour = ready   ? QStringLiteral("positive")
                               : warns ? QStringLiteral("warning")
                                       : QStringLiteral("text-muted");
        auto* row = new team_page::Row(list, true);
        row->setObjectName(QStringLiteral("teamPlanningDocument_") + id);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, px(9), 0, px(9));
        line->setSpacing(px(10));
        line->addWidget(statusIcon(glyph, colour, row), 0, Qt::AlignTop);
        auto* names = new QWidget(row);
        auto* flow = new team_page::Flow(names, px(8), px(2));
        auto* name = new Text(documentName(id), names, Text::Fit::Elide);
        name->setType(14, QFont::Medium);
        flow->addWidget(name);
        const auto where = id == QStringLiteral("analyze") ? Tr::tr("links between all documents")
                                                           : shortPath(path, feature);
        if (!where.isEmpty()) {
            auto* file = new Text(where, names, Text::Fit::ElideMiddle);
            file->setType(12.5);
            file->setTone(QStringLiteral("text-muted"));
            flow->addWidget(file);
        }
        line->addWidget(names, 1);
        auto* label = new Text(status, row, Text::Fit::Elide);
        label->setObjectName(QStringLiteral("teamPlanningDocumentState"));
        label->setType(13);
        label->setTone(warns ? QStringLiteral("warning") : QStringLiteral("text-secondary"));
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        label->setMinimumWidth(label->sizeHint().width() > px(220) ? px(220)
                                                                   : label->sizeHint().width());
        line->addWidget(label, 0, Qt::AlignTop);
        rows->addWidget(row);
        row->setAccessibleName(Tr::tr("%1: %2").arg(documentName(id), status));
        if (!own.isEmpty())
            rows->addWidget(issueBlock(own, feature, list));
    }
    // Places in no document shown here still have to be said.
    const auto rest =
        placesWhere(groups, [&paths](const QString& at) { return !paths.contains(at); });
    if (!rest.isEmpty())
        rows->addWidget(issueBlock(rest, feature, list));
    return list;
}

} // namespace faifocode::team_planning
