#include "teams/TeamPage.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoMarkdownView.h"
#include "FaifoTextArea.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextEdit>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

faifo::Dialog* planDialog(QWidget* parent, const QString& title, const QString& name) {
    auto* dialog = new faifo::Dialog(title, parent);
    dialog->setObjectName(name);
    dialog->setCardWidth(690);
    auto* close = dialog->addButton(TeamPage::tr("Close"), faifo::ButtonVariant::Secondary);
    QObject::connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    return dialog;
}

class ArtifactView final : public QWidget {
  public:
    ArtifactView(TeamDirectory* teams, QString teamId, QJsonObject round)
        : teams_(teams), teamId_(std::move(teamId)), round_(std::move(round)),
          status_(new Text({}, this)), pages_(new QStackedWidget(this)),
          source_(new faifo::TextArea), scroll_(new QScrollArea), preview_(new faifo::MarkdownView),
          retry_(new faifo::Button(TeamPage::tr("Retry"), faifo::ButtonVariant::Secondary, this)) {
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(0, 0, 0, 0);
        column->addWidget(status_);
        auto* modes = new QWidget(this);
        auto* flow = new team_page::Flow(modes, px(8), px(6));
        auto* preview =
            new faifo::Button(TeamPage::tr("Preview"), faifo::ButtonVariant::Secondary, modes);
        auto* source = new faifo::Button(TeamPage::tr("Markdown source"),
                                         faifo::ButtonVariant::Secondary, modes);
        flow->addWidget(preview);
        flow->addWidget(source);
        flow->addWidget(retry_);
        column->addWidget(modes);
        column->addWidget(pages_);
        pages_->setMinimumHeight(px(240));
        source_->setObjectName(QStringLiteral("teamPlanningMarkdown"));
        source_->editor()->setReadOnly(true);
        source_->editor()->setAcceptRichText(false);
        scroll_->setWidgetResizable(true);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll_->setWidget(preview_);
        connect(preview_, &faifo::MarkdownView::linkActivated, this, [this](const QUrl& url) {
            if (url.scheme() == "https" && !url.host().isEmpty() && url.userInfo().isEmpty() &&
                QDesktopServices::openUrl(url))
                return;
            status_->setText(TeamPage::tr(
                "This link could not be opened. See Markdown source for its destination."));
        });
        pages_->addWidget(scroll_);
        pages_->addWidget(source_);
        connect(preview, &QAbstractButton::clicked, this, [this] { pages_->setCurrentIndex(0); });
        connect(source, &QAbstractButton::clicked, this, [this] { pages_->setCurrentIndex(1); });
        connect(retry_, &QAbstractButton::clicked, this, [this] { load(); });
        connect(teams_, &TeamDirectory::changed, this, [this] { follow(); });
        load();
    }

  private:
    void follow() {
        const auto team = teams_->team(teamId_).value_or(QJsonObject{});
        for (const QByteArray key : {"planning_round", "last_merged_plan"}) {
            const auto current = team.value(QLatin1StringView(key)).toObject();
            if (current.value("id") != round_.value("id") ||
                (current.value("revision") == round_.value("revision") &&
                 current.value("commit") == round_.value("commit")))
                continue;
            round_ = current;
            load();
            break;
        }
    }

    void load() {
        const int request = ++request_;
        const auto commit = round_.value("commit").toString();
        const auto path = round_.value("path").toString();
        const auto revision = round_.value("revision").toInteger(-1);
        const auto savedPosition = scroll_->verticalScrollBar()->value();
        pages_->hide();
        retry_->hide();
        status_->setText(TeamPage::tr("Loading revision %1…").arg(revision));
        const QPointer<ArtifactView> alive(this);
        teams_->request(
            "team.planning.artifact.get",
            {{"team_id", teamId_},
             {"round_id", round_.value("id")},
             {"expected_revision", revision}},
            [alive, request, commit, path, revision, savedPosition](const QJsonObject& response,
                                                                    const QString& error) {
                if (!alive || request != alive->request_)
                    return;
                if (!error.isEmpty() || response.value("commit") != commit ||
                    response.value("path") != path || !response.value("read_only").toBool() ||
                    !response.value("markdown").isString()) {
                    alive->status_->setText(
                        error.isEmpty() ? TeamPage::tr("The verified revision is unavailable.")
                                        : error);
                    alive->retry_->show();
                    return;
                }
                const auto markdown = response.value("markdown").toString();
                alive->source_->editor()->setPlainText(markdown);
                alive->preview_->setMarkdown(markdown);
                alive->status_->setText(TeamPage::tr("%1 · Revision %2 · %3 · Read only")
                                            .arg(path)
                                            .arg(revision)
                                            .arg(commit));
                alive->pages_->show();
                alive->scroll_->verticalScrollBar()->setValue(savedPosition);
            });
    }

    TeamDirectory* teams_;
    QString teamId_;
    QJsonObject round_;
    Text* status_;
    QStackedWidget* pages_;
    faifo::TextArea* source_;
    QScrollArea* scroll_;
    faifo::MarkdownView* preview_;
    faifo::Button* retry_;
    int request_{0};
};

class HistoryView final : public QWidget {
  public:
    HistoryView(TeamDirectory* teams, QString teamId, std::function<void(QJsonObject)> open)
        : teams_(teams), teamId_(std::move(teamId)), open_(std::move(open)),
          rows_(new QVBoxLayout(this)), status_(new Text({}, this)),
          more_(new faifo::Button(TeamPage::tr("Load older rounds"),
                                  faifo::ButtonVariant::Secondary, this)) {
        rows_->setContentsMargins(0, 0, 0, 0);
        rows_->addWidget(status_);
        rows_->addWidget(more_, 0, Qt::AlignLeft);
        connect(more_, &QAbstractButton::clicked, this, [this] { load(); });
        load();
    }

  private:
    void load() {
        more_->setEnabled(false);
        status_->setText(TeamPage::tr("Loading Planning history…"));
        const QPointer<HistoryView> alive(this);
        teams_->request(
            "team.planning.list", {{"team_id", teamId_}, {"before_number", before_}},
            [alive](const QJsonObject& result, const QString& error) {
                if (!alive)
                    return;
                alive->more_->setEnabled(true);
                if (!error.isEmpty()) {
                    alive->status_->setText(error);
                    alive->more_->setText(TeamPage::tr("Retry"));
                    return;
                }
                alive->status_->clear();
                alive->more_->setText(TeamPage::tr("Load older rounds"));
                for (const auto& entry : result.value("rounds").toArray()) {
                    const auto round = entry.toObject();
                    alive->before_ = round.value("number").toInteger();
                    const auto commit = round.value("commit").toString();
                    auto* row = new Text(
                        TeamPage::tr("Round %1 · Revision %2\n%3")
                            .arg(alive->before_)
                            .arg(round.value("revision").toInteger())
                            .arg(commit.isEmpty() ? TeamPage::tr("No committed plan") : commit),
                        alive);
                    alive->rows_->insertWidget(alive->rows_->count() - 1, row);
                    if (commit.isEmpty())
                        continue;
                    auto* button =
                        new faifo::Button(TeamPage::tr("Open round %1").arg(alive->before_),
                                          faifo::ButtonVariant::Secondary, alive);
                    connect(button, &QAbstractButton::clicked, alive,
                            [alive, round] { alive->open_(round); });
                    alive->rows_->insertWidget(alive->rows_->count() - 1, button, 0, Qt::AlignLeft);
                }
                if (!alive->before_)
                    alive->status_->setText(TeamPage::tr("No Planning rounds yet."));
                alive->more_->setVisible(result.value("has_more").toBool() && alive->before_ > 0);
            });
    }

    TeamDirectory* teams_;
    QString teamId_;
    std::function<void(QJsonObject)> open_;
    QVBoxLayout* rows_;
    Text* status_;
    faifo::Button* more_;
    qint64 before_{0};
};

} // namespace

void TeamPage::openPlanningArtifact(const QJsonObject& round) {
    auto* dialog = planDialog(this, tr("Repository plan"), "teamPlanningArtifactDialog");
    dialog->setBody(new ArtifactView(teams_, teamId_, round));
    dialog->open();
}

void TeamPage::openPlanningHistory() {
    auto* dialog = planDialog(this, tr("Planning history"), "teamPlanningHistoryDialog");
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(px(240));
    scroll->setWidget(new HistoryView(teams_, teamId_, [this, dialog](const QJsonObject& round) {
        dialog->accept();
        openPlanningArtifact(round);
    }));
    dialog->setBody(scroll);
    dialog->open();
}

} // namespace faifocode
