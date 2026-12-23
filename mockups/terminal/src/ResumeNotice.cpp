// SPDX-License-Identifier: MPL-2.0
#include "ResumeNotice.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

void showResumeNotice(faifocode::TerminalTab* pane, const QString& reason) {
    const bool crashed = reason == QLatin1String("crashed");
    auto* notice = new QWidget(pane);
    const int margin = qRound(faifo::Appearance::instance().scaled(8));
    auto* rows = new QVBoxLayout(notice);
    rows->setContentsMargins(margin, margin, margin, 0);
    rows->setSpacing(margin);
    auto* banner = new faifo::Banner(
        faifo::BannerTone::Warning,
        crashed ? QStringLiteral("Your windows were not reopened")
                : QStringLiteral("The saved windows could not be read"),
        crashed ? QStringLiteral("FaifoTerm closed while it was opening them the last time. "
                                 "Discarding deletes the saved windows and their text.")
                : QStringLiteral("The file was damaged, so FaifoTerm started with a new window."));
    rows->addWidget(banner);
    const auto dismiss = [notice, pane] {
        notice->hide();
        notice->deleteLater();
        pane->view()->setFocus(Qt::OtherFocusReason);
    };
    if (!crashed) {
        QObject::connect(banner->setAction(QStringLiteral("Dismiss")), &QAbstractButton::clicked,
                         pane, dismiss);
    } else {
        auto* discard =
            new faifo::Button(QStringLiteral("Discard"), faifo::ButtonVariant::Secondary, notice);
        auto* reopen = new faifo::Button(QStringLiteral("Reopen Windows"),
                                         faifo::ButtonVariant::Primary, notice);
        auto* actions = new QHBoxLayout;
        actions->setSpacing(margin);
        actions->addStretch(1);
        for (faifo::Button* button : {discard, reopen}) {
            button->setControlSize(faifo::ControlSize::Small);
            actions->addWidget(button);
            QObject::connect(button, &QAbstractButton::clicked, pane, dismiss);
        }
        rows->addLayout(actions);
    }
    qobject_cast<QVBoxLayout*>(pane->layout())->insertWidget(0, notice);
}
