// SPDX-License-Identifier: MPL-2.0
#include "app/PullRequestsPane.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoSegmentedControl.h"
#include "FaifoTokens.h"
#include "teams/TeamPageParts.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QStyle>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;
using State = WorkspacePullRequest::State;
using Ci = WorkspacePullRequest::Ci;
constexpr int paneInset = 16;
constexpr int rowSpacing = 12;
constexpr int minimumSummaryWidth = 120;

class PullRequestsDot final : public QWidget {
  public:
    explicit PullRequestsDot(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("teamPullRequestsDot"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        parent->installEventFilter(this);
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget() &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Show))
            setGeometry(parentWidget()->rect());
        return false;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(faifo::Tokens::color(QStringLiteral("accent-text"),
                                              faifo::Appearance::instance().theme()));
        const int side = px(6);
        painter.drawEllipse(QRect(width() - side - px(3), px(3), side, side));
    }
};

QUrl destination(const WorkspacePullRequest& request) {
    static const QRegularExpression repository(
        QStringLiteral(R"(\A[A-Za-z0-9-]+/[A-Za-z0-9_.-]+\z)"));
    if (request.number <= 0 || !repository.match(request.repository).hasMatch())
        return {};
    return QUrl(QStringLiteral("https://github.com/%1/pull/%2")
                    .arg(request.repository)
                    .arg(request.number));
}

faifo::Badge* stateBadge(const WorkspacePullRequest& request, QWidget* parent) {
    if (request.state == State::Merged)
        return new faifo::Badge(PullRequestsPane::tr("Merged"), faifo::BadgeTone::Accent, parent);
    if (request.state == State::Closed)
        return new faifo::Badge(PullRequestsPane::tr("Closed"), faifo::BadgeTone::Neutral, parent);
    if (request.draft)
        return new faifo::Badge(PullRequestsPane::tr("Draft"), faifo::BadgeTone::Neutral, parent);
    return new faifo::Badge(PullRequestsPane::tr("Open"), faifo::BadgeTone::Success, parent);
}

faifo::Badge* ciBadge(const Ci state, QWidget* parent) {
    switch (state) {
    case Ci::Unknown:
        return new faifo::Badge(PullRequestsPane::tr("CI: Unknown"), faifo::BadgeTone::Neutral,
                                parent);
    case Ci::Running:
        return new faifo::Badge(PullRequestsPane::tr("CI: Running"), faifo::BadgeTone::Info,
                                parent);
    case Ci::Failed:
        return new faifo::Badge(PullRequestsPane::tr("CI: Failed"), faifo::BadgeTone::Danger,
                                parent);
    case Ci::Passed:
        return new faifo::Badge(PullRequestsPane::tr("CI: Passed"), faifo::BadgeTone::Success,
                                parent);
    }
    Q_UNREACHABLE_RETURN(nullptr);
}

} // namespace

bool WorkspacePullRequests::hasOpen() const {
    return std::any_of(rows.cbegin(), rows.cend(),
                       [](const auto& row) { return row.state == State::Open; });
}

faifo::IconButton* makePullRequestsButton(QWidget* parent) {
    auto* button = new faifo::IconButton(faifo::Icons::icon(u"pull-request"),
                                         PullRequestsPane::tr("Pull requests"), parent);
    button->setObjectName(QStringLiteral("teamPullRequestsButton"));
    button->setAccessibleName(PullRequestsPane::tr("Pull requests"));
    auto* dot = new PullRequestsDot(button);
    dot->hide();
    QObject::connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, dot,
                     [dot] { dot->update(); });
    return button;
}

void setPullRequestButtonDot(faifo::IconButton* button, bool visible) {
    button->findChild<QWidget*>(QStringLiteral("teamPullRequestsDot"))->setVisible(visible);
    button->setAccessibleName(visible
                                  ? PullRequestsPane::tr("Pull requests, has open pull requests")
                                  : PullRequestsPane::tr("Pull requests"));
}

PullRequestsPane::PullRequestsPane(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pullRequestsPane"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll_);
    rows_ = new QVBoxLayout(content);
    scroll_->setWidget(content);
    outer->addWidget(scroll_);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &PullRequestsPane::rebuild);
    rebuild();
}

void PullRequestsPane::setSnapshot(const WorkspacePullRequests& snapshot) {
    if (snapshot_ == snapshot)
        return;
    if (snapshot_.scope != snapshot.scope)
        showAll_ = false;
    snapshot_ = snapshot;
    rebuild();
}

bool PullRequestsPane::reveal(const QString& scope, const QString& repository,
                              const qint64 number) {
    if (!isVisible() || snapshot_.scope != scope)
        return false;
    const auto matches = [&](const WorkspacePullRequest& request) {
        return request.number == number &&
               request.repository.compare(repository, Qt::CaseInsensitive) == 0;
    };
    const auto request = std::find_if(snapshot_.rows.cbegin(), snapshot_.rows.cend(), matches);
    if (request == snapshot_.rows.cend())
        return false;
    if (!showAll_ && request->state != State::Open) {
        showAll_ = true;
        rebuild();
    }
    const QUrl url = destination(*request);
    for (int index = 0; index < rows_->count(); ++index) {
        auto* row = rows_->itemAt(index)->widget();
        if (row == nullptr || url.isEmpty() || row->property("pullRequestUrl").toUrl() != url)
            continue;
        // A new row has its place, and the list its height, once the layout ran.
        QTimer::singleShot(0, row, [this, row] {
            rows_->activate();
            QEvent resized(QEvent::LayoutRequest);
            QCoreApplication::sendEvent(scroll_, &resized);
            scroll_->ensureWidgetVisible(row);
        });
        return true;
    }
    return false;
}

void PullRequestsPane::rebuild() {
    const QWidget* focused = focusWidget();
    const auto focusedRequest =
        focused && isAncestorOf(focused) ? focused->property("pullRequestNumber") : QVariant{};
    const bool restoreFilter = focused && isAncestorOf(focused) &&
                               focused->objectName() == QStringLiteral("pullRequestsFilter");
    while (auto* item = rows_->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->setObjectName({});
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    const int inset = px(paneInset);
    rows_->setContentsMargins(inset, inset, inset, inset);
    rows_->setSpacing(px(12));
    auto* content = rows_->parentWidget();
    auto* scope = new Text(snapshot_.label, content);
    scope->setType(14, QFont::DemiBold);
    rows_->addWidget(scope);
    auto* filters = new faifo::SegmentedControl({tr("Open"), tr("All")}, content);
    filters->setAccessibleName(tr("Filter pull requests"));
    filters->setCurrentIndex(showAll_ ? 1 : 0);
    connect(filters, &faifo::SegmentedControl::currentChanged, this, [this](int index) {
        showAll_ = index == 1;
        rebuild();
    });
    filters->setObjectName(QStringLiteral("pullRequestsFilter"));
    rows_->addWidget(filters, 0, Qt::AlignLeft);

    using Freshness = WorkspacePullRequests::Freshness;
    if (snapshot_.freshness != Freshness::Current) {
        const auto paused = tr("Updates paused. Showing the last known status.");
        const auto status = !snapshot_.notice.isEmpty() ? snapshot_.freshness == Freshness::Stale
                                                              ? snapshot_.notice + u' ' + paused
                                                              : snapshot_.notice
                            : snapshot_.freshness == Freshness::Stale ? paused
                            : snapshot_.freshness == Freshness::Unavailable
                                ? tr("Pull request status is unavailable.")
                                : tr("Loading pull requests…");
        auto* notice = new Text(status, content);
        notice->setTone(QStringLiteral("text-secondary"));
        notice->setObjectName(QStringLiteral("pullRequestsNotice"));
        rows_->addWidget(notice);
    }

    QSet<QString> seen;
    for (const auto& request : snapshot_.rows) {
        const QUrl url = destination(request);
        const QString key = url.toString().toCaseFolded();
        if (url.isEmpty() || seen.contains(key))
            continue;
        seen.insert(key);
        if (!showAll_ && request.state != State::Open)
            continue;
        auto* row = new team_page::Row(content, true);
        row->setProperty("pullRequestUrl", url);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, px(8), 0, 0);
        line->setSpacing(px(rowSpacing));
        auto* summary = new QVBoxLayout();
        summary->setSpacing(px(4));
        auto* title = new Text(request.title, row);
        title->setType(14, QFont::DemiBold);
        summary->addWidget(title);
        QString reference = QStringLiteral("%1 #%2").arg(request.repository).arg(request.number);
        if (!request.tasks.isEmpty())
            reference.prepend(request.tasks.join(QStringLiteral(", ")) + QStringLiteral(" · "));
        auto* detail = new Text(reference, row);
        detail->setTone(QStringLiteral("text-secondary"));
        detail->setType(12);
        summary->addWidget(detail);
        auto* states = new QWidget(row);
        auto* badges = new team_page::Flow(states, px(6), px(4));
        badges->addWidget(stateBadge(request, states));
        badges->addWidget(ciBadge(request.ci, states));
        summary->addWidget(states);
        line->addLayout(summary, 1);

        auto* action = new faifo::Button(tr("Open on GitHub"), faifo::ButtonVariant::Ghost, row);
        action->setObjectName(QStringLiteral("pullRequestGitHub"));
        action->setProperty("pullRequestNumber", request.number);
        action->setIcon(faifo::Icons::icon(u"arrow-up-right"));
        action->setProperty("fullWidth", action->sizeHint().width());
        action->setAccessibleName(tr("Open on GitHub · #%1").arg(request.number));
        action->setToolTip(tr("Open on GitHub"));
        connect(action, &QAbstractButton::clicked, row, [url] { QDesktopServices::openUrl(url); });
        line->addWidget(action, 0, Qt::AlignVCenter);
        rows_->addWidget(row);
        if (focusedRequest.isValid() && focusedRequest.toLongLong() == request.number)
            action->setFocus();
    }
    if (snapshot_.freshness == Freshness::Current && rows_->count() == 2)
        rows_->addWidget(
            new Text(showAll_ ? tr("No pull requests") : tr("No open pull requests"), content));
    rows_->addStretch();
    if (restoreFilter)
        filters->setFocus();
    updateActionLabels();
}

void PullRequestsPane::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateActionLabels();
}

void PullRequestsPane::updateActionLabels() {
    const auto actions = findChildren<faifo::Button*>(QStringLiteral("pullRequestGitHub"));
    for (auto* action : actions) {
        const int fullWidth = action->property("fullWidth").toInt();
        const int room =
            width() - 2 * px(paneInset) - style()->pixelMetric(QStyle::PM_ScrollBarExtent);
        action->setText(room < fullWidth + px(minimumSummaryWidth + rowSpacing)
                            ? QString{}
                            : tr("Open on GitHub"));
    }
}

} // namespace faifocode
