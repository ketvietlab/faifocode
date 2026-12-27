#include "app/AgentInstallPanel.h"

#include "FaifoActivityIndicator.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "FaifoTokens.h"
#include "app/CommandBlock.h"
#include "teams/TeamPageParts.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QStringList>
#include <QVBoxLayout>

namespace faifocode {

AgentInstallPanel::AgentInstallPanel(const QVariantMap& card, QWidget* parent)
    : QFrame(parent), card_(card) {
    setObjectName(QStringLiteral("agentInstallPanel"));
    const auto text = [&card](const char* key) {
        return card.value(QLatin1String(key)).toString();
    };
    const QString provider = text("provider");
    const QString phase = text("phase");
    const QString command = text("command");
    const bool remote = card.value(QStringLiteral("remote")).toBool();
    setAccessibleName(text("title"));
    auto* layout = new QVBoxLayout(this);
    chrome_geometry::margins(layout, 16, 14, 16, 14);
    chrome_geometry::spacing(layout, 10);

    const auto label = [this, layout](const QString& words, const char* name) {
        auto* value = new QLabel(words, this);
        value->setObjectName(QLatin1String(name));
        value->setTextFormat(Qt::PlainText);
        value->setWordWrap(true);
        layout->addWidget(value);
        return value;
    };
    // A line that continues on the next one where Settings is narrow.
    const auto flow = [layout](const int gap) {
        auto* host = new QWidget;
        auto* line = new team_page::Flow(
            host, InterfaceZoomMetrics::geometry(gap, InterfaceZoomMetrics::current()),
            InterfaceZoomMetrics::geometry(6, InterfaceZoomMetrics::current()));
        layout->addWidget(host);
        return line;
    };
    const auto button = [this](const QString& words, const char* name,
                               const faifo::ButtonVariant variant) {
        auto* value = new faifo::Button(words, variant, this);
        value->setObjectName(QLatin1String(name));
        return value;
    };

    label(text("title"), "agentInstallTitle");
    const int stage = card.value(QStringLiteral("stage")).toInt();
    if (stage >= 0 && stage < 3) {
        const QStringList names{tr("Type command"), tr("Press Return"), tr("Sign in")};
        // The same rail as in the conversation: a tick behind, the current step marked.
        auto* rail = flow(14);
        for (int index = 0; index < names.size(); ++index) {
            auto* item = new QWidget(this);
            auto* pair = new QHBoxLayout(item);
            chrome_geometry::margins(pair, 0, 0, 0, 0);
            chrome_geometry::spacing(pair, 6);
            auto* mark =
                new faifo::Badge(index < stage ? QStringLiteral("✓") : QString::number(index + 1),
                                 index < stage    ? faifo::BadgeTone::Success
                                 : index == stage ? faifo::BadgeTone::Accent
                                                  : faifo::BadgeTone::Neutral,
                                 item);
            auto* step = new QLabel(names.at(index), item);
            step->setObjectName(index == stage ? QStringLiteral("agentInstallStep")
                                               : QStringLiteral("agentInstallOtherStep"));
            pair->addWidget(mark);
            pair->addWidget(step);
            rail->addWidget(item);
        }
    }
    label(text("body"), "agentInstallBody");

    // Whose software this is and their terms, before any command.
    static const QStringList withTerms{QStringLiteral("install"),    QStringLiteral("outdated"),
                                       QStringLiteral("newer"),      QStringLiteral("node"),
                                       QStringLiteral("notfound"),   QStringLiteral("damaged"),
                                       QStringLiteral("unstartable")};
    if (withTerms.contains(phase)) {
        auto* row = flow(4);
        auto* from = new QLabel(tr("From %1 · terms:").arg(text("vendor")), this);
        from->setObjectName(QStringLiteral("agentInstallVendor"));
        row->addWidget(from);
        for (const QVariant& entry : card.value(QStringLiteral("terms")).toList()) {
            const QVariantMap term = entry.toMap();
            const QString url = term.value(QStringLiteral("url")).toString();
            auto* link = button(term.value(QStringLiteral("label")).toString(), "agentInstallTerm",
                                faifo::ButtonVariant::Ghost);
            link->setControlSize(faifo::ControlSize::Small);
            link->setIcon(faifo::Icons::icon(u"arrow-up-right"));
            link->setAccessibleDescription(tr("Opens %1 in your browser").arg(url));
            link->setToolTip(url);
            connect(link, &QAbstractButton::clicked, this,
                    [this, url] { emit linkRequested(url); });
            row->addWidget(link);
        }
    }

    static const QStringList withCommand{QStringLiteral("install"),    QStringLiteral("outdated"),
                                         QStringLiteral("newer"),      QStringLiteral("notfound"),
                                         QStringLiteral("detected"),   QStringLiteral("damaged"),
                                         QStringLiteral("unstartable")};
    if (withCommand.contains(phase) && !command.isEmpty())
        layout->addWidget(commandBlock(command, this, {}));
    if (remote && !command.isEmpty())
        label(tr("Run it in a terminal on the Linux machine."), "agentInstallRemote");

    if (phase == QStringLiteral("waiting")) {
        // What the Terminal shows now, and the one key that runs it.
        const auto box = [this, layout](const char* name) {
            auto* frame = new QFrame(this);
            frame->setObjectName(QLatin1String(name));
            auto* inside = new QVBoxLayout(frame);
            chrome_geometry::margins(inside, 10, 10, 10, 10);
            layout->addWidget(frame);
            return frame;
        };
        auto* typed = box("agentInstallTypedBox");
        auto* line = new QLabel(QStringLiteral("$ ") + command + QStringLiteral("▏"), typed);
        line->setObjectName(QStringLiteral("agentInstallTyped"));
        line->setTextFormat(Qt::PlainText);
        line->setWordWrap(true);
        line->setFont(commandFont(font()));
        typed->layout()->addWidget(line);

        auto* pressBox = box("agentInstallPressBox");
        auto* press = new team_page::Flow(
            nullptr, InterfaceZoomMetrics::geometry(10, InterfaceZoomMetrics::current()),
            InterfaceZoomMetrics::geometry(6, InterfaceZoomMetrics::current()));
        static_cast<QVBoxLayout*>(pressBox->layout())->addLayout(press);
        auto* key = new QLabel(tr("Return ⏎"), pressBox);
        key->setObjectName(QStringLiteral("agentInstallKey"));
        press->addWidget(key);
        auto* hint = new QLabel(tr("Click in the Terminal, then press this key"), pressBox);
        hint->setObjectName(QStringLiteral("agentInstallPress"));
        hint->setWordWrap(true);
        // A wrapping label asks for a narrow column; give it its one line where there is room.
        hint->setMinimumWidth(InterfaceZoomMetrics::geometry(320, InterfaceZoomMetrics::current()));
        press->addWidget(hint);

        auto* notices = new QHBoxLayout;
        chrome_geometry::spacing(notices, 8);
        notices->addWidget(new faifo::ActivityIndicator(this));
        auto* words =
            new QLabel(tr("FaifoCode notices when it's installed and moves to sign in."), this);
        words->setObjectName(QStringLiteral("agentInstallNotices"));
        words->setWordWrap(true);
        notices->addWidget(words, 1);
        layout->addLayout(notices);
    }
    note_ = label(text("note"), "agentInstallNote");
    note_->setVisible(!note_->text().isEmpty());

    auto* actions = flow(8);
    const auto type = [this, provider](const QString& typed) {
        emit typeRequested(provider, typed);
    };
    static const QStringList typable{QStringLiteral("install"),  QStringLiteral("outdated"),
                                     QStringLiteral("notfound"), QStringLiteral("detected"),
                                     QStringLiteral("damaged"),  QStringLiteral("unstartable")};
    // A CLI that only failed to start this time: Check again comes before installing over it.
    const bool checkFirst =
        phase == QStringLiteral("unstartable") &&
        (!card.value(QStringLiteral("reinstall")).toBool() || command.isEmpty());
    if (typable.contains(phase) && !remote && !command.isEmpty()) {
        auto* primary =
            button(tr("Type in Terminal"), "agentInstallType",
                   checkFirst ? faifo::ButtonVariant::Secondary : faifo::ButtonVariant::Primary);
        primary->setIcon(faifo::Icons::icon(u"terminal"));
        primary->setAccessibleDescription(
            tr("Opens a terminal with the command typed; press Return to run it. FaifoCode "
               "never presses Return."));
        connect(primary, &QAbstractButton::clicked, this, [type, command] { type(command); });
        actions->addWidget(primary);
        auto* promise =
            new QLabel(tr("FaifoCode types it. <b>You press Return</b> to run it."), this);
        promise->setObjectName(QStringLiteral("agentInstallPromise"));
        promise->setWordWrap(true);
        // A wrapping label asks for a narrow column; give it its one line where there is room.
        promise->setMinimumWidth(
            InterfaceZoomMetrics::geometry(320, InterfaceZoomMetrics::current()));
        promise->setMinimumHeight(primary->sizeHint().height());
        actions->addWidget(promise);
    }
    if (phase == QStringLiteral("node")) {
        auto* node =
            button(tr("Get Node.js"), "agentInstallGetNode", faifo::ButtonVariant::Primary);
        node->setIcon(faifo::Icons::icon(u"arrow-up-right"));
        connect(node, &QAbstractButton::clicked, this,
                [this] { emit linkRequested(QStringLiteral("https://nodejs.org/en/download")); });
        actions->addWidget(node);
    }
    if (phase == QStringLiteral("newer")) {
        auto* keep = button(tr("Keep using %1").arg(text("version")), "agentInstallKeep",
                            faifo::ButtonVariant::Primary);
        connect(keep, &QAbstractButton::clicked, this,
                [this, provider] { emit dismissRequested(provider); });
        actions->addWidget(keep);
        const QString install = text("installCommand");
        if (!card.value(QStringLiteral("latestOnly")).toBool() && !remote && !install.isEmpty()) {
            auto* tested = button(tr("Type %1 install in Terminal").arg(text("tested")),
                                  "agentInstallTested", faifo::ButtonVariant::Secondary);
            connect(tested, &QAbstractButton::clicked, this, [type, install] { type(install); });
            actions->addWidget(tested);
        }
    }
    if (phase == QStringLiteral("waiting")) {
        auto* again =
            button(tr("Type it again"), "agentInstallTypeAgain", faifo::ButtonVariant::Secondary);
        again->setIcon(faifo::Icons::icon(u"terminal"));
        connect(again, &QAbstractButton::clicked, this, [type, command] { type(command); });
        actions->addWidget(again);
    }
    static const QStringList checkable{QStringLiteral("waiting"), QStringLiteral("notfound"),
                                       QStringLiteral("node"), QStringLiteral("outdated"),
                                       QStringLiteral("unstartable")};
    if (checkable.contains(phase) || remote) {
        check_ = button(tr("Check again"), "agentInstallCheck",
                        checkFirst ? faifo::ButtonVariant::Primary : faifo::ButtonVariant::Ghost);
        connect(check_, &QAbstractButton::clicked, this,
                [this, provider] { emit checkRequested(provider); });
        actions->addWidget(check_);
    }
    applyColors();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            [this] { applyColors(); });
}

void AgentInstallPanel::setChecking(const bool checking) {
    if (check_ != nullptr)
        check_->setEnabled(!checking);
    if (checking) {
        note_->setText(tr("Checking…"));
        note_->setProperty("checking", true);
        applyColors();
        note_->show();
    }
}

void AgentInstallPanel::applyColors() {
    const auto theme = faifo::Appearance::instance().theme();
    const auto color = [theme](QStringView name) {
        return faifo::Tokens::color(name, theme).name(QColor::HexArgb);
    };
    const int boxRadius = InterfaceZoomMetrics::geometry(6, InterfaceZoomMetrics::current());
    const QString onAccent =
        faifo::buttonRecipe(faifo::ButtonVariant::Primary, faifo::ControlSize::Small, {}, theme)
            .text.name(QColor::HexArgb);
    setStyleSheet(QStringLiteral("QLabel#agentInstallTitle { color:%1; font-weight:500; }"
                                 "QLabel#agentInstallStep { color:%1; font-weight:500; }"
                                 "QLabel#agentInstallVendor, "
                                 "QLabel#agentInstallPromise, QLabel#agentInstallTyped "
                                 "{ color:%1; }"
                                 "QLabel#agentInstallBody, QLabel#agentInstallRemote, "
                                 "QLabel#agentInstallNotices, "
                                 "QLabel#agentInstallOtherStep { color:%2; }"
                                 "QLabel#agentInstallPress { color:%3; font-weight:500; }"
                                 "QLabel#agentInstallNote { color:%4; }"
                                 "QLabel#agentInstallNote[checking=\"true\"] { color:%2; }")
                      .arg(color(u"text-main"), color(u"text-secondary"), color(u"accent-text"),
                           color(u"danger")) +
                  QStringLiteral("QFrame#agentInstallTypedBox, QFrame#agentInstallPressBox "
                                 "{ border:1px solid %1; border-radius:%5px; background:%2; }"
                                 "QFrame#agentInstallPressBox { border-color:%3; background:%4; }")
                      .arg(color(u"panel-border"), color(u"panel-bg-subtle"), color(u"accent"),
                           color(u"accent-subtle"))
                      .arg(boxRadius) +
                  QStringLiteral("QLabel#agentInstallKey { background:%1; color:%2; "
                                 "border-radius:%3px; padding:%4px %5px; font-weight:600; }")
                      .arg(color(u"accent"), onAccent)
                      .arg(boxRadius)
                      .arg(InterfaceZoomMetrics::geometry(6, InterfaceZoomMetrics::current()))
                      .arg(InterfaceZoomMetrics::geometry(12, InterfaceZoomMetrics::current())) +
                  commandBlockStyle());
    update();
}

void AgentInstallPanel::paintEvent(QPaintEvent* event) {
    QFrame::paintEvent(event);
    const auto theme = faifo::Appearance::instance().theme();
    const bool active =
        phase() == QStringLiteral("waiting") || phase() == QStringLiteral("detected");
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = InterfaceZoomMetrics::geometry(8, InterfaceZoomMetrics::current());
    painter.setPen(QPen(faifo::Tokens::color(active ? u"accent" : u"panel-border", theme), 1));
    painter.setBrush(faifo::Tokens::color(u"panel-bg", theme));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

} // namespace faifocode
