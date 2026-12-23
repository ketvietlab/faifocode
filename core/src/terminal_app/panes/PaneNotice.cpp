#include "terminal_app/panes/PaneNotice.h"

#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"

#include <QHBoxLayout>
#include <QVBoxLayout>

namespace faifocode {

QWidget* showPaneNotice(TerminalTab* pane, const QString& objectName, const QString& title,
                        const QString& text, const QList<PaneNoticeAction>& actions) {
    auto* notice = new QWidget(pane);
    notice->setObjectName(objectName);
    const int margin = qRound(faifo::Appearance::instance().scaled(8));
    auto* rows = new QVBoxLayout(notice);
    rows->setContentsMargins(margin, margin, margin, 0);
    rows->setSpacing(margin);
    auto* banner = new faifo::Banner(faifo::BannerTone::Warning, title, text);
    rows->addWidget(banner);
    const auto close = [notice, pane] {
        notice->hide();
        notice->deleteLater();
        pane->view()->setFocus(Qt::OtherFocusReason);
    };
    if (actions.isEmpty()) {
        QObject::connect(banner->setAction(QStringLiteral("Dismiss")), &QAbstractButton::clicked,
                         pane, close);
    } else {
        auto* buttons = new QHBoxLayout;
        buttons->setSpacing(margin);
        buttons->addStretch(1);
        for (qsizetype index = 0; index < actions.size(); ++index) {
            const PaneNoticeAction& action = actions.at(index);
            auto* button =
                new faifo::Button(action.label,
                                  index + 1 == actions.size() ? faifo::ButtonVariant::Primary
                                                              : faifo::ButtonVariant::Secondary,
                                  notice);
            button->setControlSize(faifo::ControlSize::Small);
            buttons->addWidget(button);
            QObject::connect(button, &QAbstractButton::clicked, pane, [close, run = action.run] {
                close();
                run();
            });
        }
        rows->addLayout(buttons);
    }
    qobject_cast<QVBoxLayout*>(pane->layout())->insertWidget(0, notice);
    return notice;
}

} // namespace faifocode
