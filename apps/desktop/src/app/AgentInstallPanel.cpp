#include "app/AgentInstallPanel.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "app/CommandBlock.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"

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
        QStringList marks;
        for (int index = 0; index < names.size(); ++index) {
            const QString mark = index < stage ? QStringLiteral("✓") : QString::number(index + 1);
            const QString step = mark + QLatin1Char(' ') + names.at(index).toHtmlEscaped();
            marks.append(index == stage ? QStringLiteral("<b>%1</b>").arg(step) : step);
        }
        auto* steps = label(marks.join(QStringLiteral("&nbsp;&nbsp;&nbsp;")), "agentInstallSteps");
        steps->setTextFormat(Qt::RichText);
    }
    label(text("body"), "agentInstallBody");

    // Whose software this is and their terms, before any command.
    static const QStringList withTerms{QStringLiteral("install"),  QStringLiteral("outdated"),
                                       QStringLiteral("newer"),    QStringLiteral("node"),
                                       QStringLiteral("notfound"), QStringLiteral("damaged")};
    if (withTerms.contains(phase)) {
        auto* row = new QHBoxLayout;
        chrome_geometry::spacing(row, 4);
        auto* from = new QLabel(tr("From %1 · terms:").arg(text("vendor")), this);
        from->setObjectName(QStringLiteral("agentInstallVendor"));
        row->addWidget(from);
        for (const QVariant& entry : card.value(QStringLiteral("terms")).toList()) {
            const QVariantMap term = entry.toMap();
            const QString url = term.value(QStringLiteral("url")).toString();
            auto* link = button(term.value(QStringLiteral("label")).toString(), "agentInstallTerm",
                                faifo::ButtonVariant::Ghost);
            link->setControlSize(faifo::ControlSize::Small);
            link->setAccessibleDescription(tr("Opens %1 in your browser").arg(url));
            link->setToolTip(url);
            connect(link, &QAbstractButton::clicked, this,
                    [this, url] { emit linkRequested(url); });
            row->addWidget(link);
        }
        row->addStretch(1);
        layout->addLayout(row);
    }

    static const QStringList withCommand{QStringLiteral("install"),  QStringLiteral("outdated"),
                                         QStringLiteral("newer"),    QStringLiteral("notfound"),
                                         QStringLiteral("detected"), QStringLiteral("damaged")};
    if (withCommand.contains(phase) && !command.isEmpty())
        layout->addWidget(commandBlock(command, this, {}));
    if (remote && !command.isEmpty())
        label(tr("Run it in a terminal on the Linux machine."), "agentInstallRemote");

    if (phase == QStringLiteral("waiting")) {
        label(QStringLiteral("$ ") + command, "agentInstallTyped");
        label(tr("Return ⏎  Click in the Terminal, then press this key"), "agentInstallPress");
        label(tr("FaifoCode notices when it's installed and moves to sign in."),
              "agentInstallNotices");
    }
    note_ = label(text("note"), "agentInstallNote");
    note_->setVisible(!note_->text().isEmpty());

    auto* actions = new QHBoxLayout;
    chrome_geometry::spacing(actions, 8);
    const auto type = [this, provider](const QString& typed) {
        emit typeRequested(provider, typed);
    };
    static const QStringList typable{QStringLiteral("install"), QStringLiteral("outdated"),
                                     QStringLiteral("notfound"), QStringLiteral("detected"),
                                     QStringLiteral("damaged")};
    if (typable.contains(phase) && !remote && !command.isEmpty()) {
        auto* primary =
            button(tr("Type in Terminal"), "agentInstallType", faifo::ButtonVariant::Primary);
        primary->setIcon(faifo::Icons::icon(u"terminal"));
        primary->setAccessibleDescription(
            tr("Opens a terminal with the command typed; press Return to run it. FaifoCode "
               "never presses Return."));
        connect(primary, &QAbstractButton::clicked, this, [type, command] { type(command); });
        actions->addWidget(primary);
        auto* promise =
            new QLabel(tr("FaifoCode types it. <b>You press Return</b> to run it."), this);
        promise->setObjectName(QStringLiteral("agentInstallPromise"));
        actions->addWidget(promise);
    }
    if (phase == QStringLiteral("node")) {
        auto* node =
            button(tr("Get Node.js"), "agentInstallGetNode", faifo::ButtonVariant::Primary);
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
        connect(again, &QAbstractButton::clicked, this, [type, command] { type(command); });
        actions->addWidget(again);
    }
    static const QStringList checkable{QStringLiteral("waiting"), QStringLiteral("notfound"),
                                       QStringLiteral("node"), QStringLiteral("outdated")};
    if (checkable.contains(phase) || remote) {
        check_ = button(tr("Check again"), "agentInstallCheck", faifo::ButtonVariant::Ghost);
        connect(check_, &QAbstractButton::clicked, this,
                [this, provider] { emit checkRequested(provider); });
        actions->addWidget(check_);
    }
    actions->addStretch(1);
    layout->addLayout(actions);

    applyColors();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            [this] { applyColors(); });
}

void AgentInstallPanel::setChecking(const bool checking) {
    if (check_ != nullptr)
        check_->setEnabled(!checking);
    if (checking) {
        note_->setText(tr("Checking…"));
        note_->show();
    }
}

void AgentInstallPanel::applyColors() {
    const auto theme = faifo::Appearance::instance().theme();
    const auto color = [theme](QStringView name) {
        return faifo::Tokens::color(name, theme).name(QColor::HexArgb);
    };
    setStyleSheet(QStringLiteral("QLabel#agentInstallTitle { color:%1; font-weight:500; }"
                                 "QLabel#agentInstallSteps, QLabel#agentInstallVendor, "
                                 "QLabel#agentInstallPromise, QLabel#agentInstallTyped "
                                 "{ color:%1; }"
                                 "QLabel#agentInstallBody, QLabel#agentInstallRemote, "
                                 "QLabel#agentInstallNotices { color:%2; }"
                                 "QLabel#agentInstallPress { color:%3; font-weight:500; }"
                                 "QLabel#agentInstallNote { color:%4; }")
                      .arg(color(u"text-main"), color(u"text-secondary"), color(u"accent-text"),
                           color(u"danger")) +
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
