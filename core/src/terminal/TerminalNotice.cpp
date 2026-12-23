#include "terminal/TerminalNotice.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoTokens.h"
#include "terminal/TerminalSession.h"

#include <QEvent>
#include <QPainter>
#include <QVBoxLayout>

namespace faifocode {
namespace {

constexpr int waitingDelayMs = 600;

} // namespace

TerminalNotice::TerminalNotice(TerminalSession& session, QWidget& over)
    : QWidget(&over), session_(session),
      banner_(new faifo::Banner(faifo::BannerTone::Info, {}, {}, this)),
      machine_(session.machineName()) {
    setObjectName(QStringLiteral("terminalNotice"));
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(banner_);
    const auto follow = [this, layout] {
        const int margin =
            qRound(faifo::Appearance::instance().scaled(faifo::Tokens::px(u"space-2")));
        layout->setContentsMargins(margin, margin, margin, margin);
        place();
        update();
    };
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this, follow);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, follow);
    follow();
    hide();
    over.installEventFilter(this);

    delay_.setSingleShot(true);
    delay_.setInterval(waitingDelayMs);
    connect(&delay_, &QTimer::timeout, this, [this] {
        show();
        raise();
        place();
    });
    connect(&session, &TerminalSession::opening, this,
            [this] { showWaiting(tr("Opening a terminal on %1").arg(machine_), {}); });
    connect(&session, &TerminalSession::connectionLost, this, [this] {
        showWaiting(tr("Reconnecting to %1").arg(machine_),
                    tr("What runs in this terminal goes on there. You can type again once it is "
                       "connected."));
    });
    connect(&session, &TerminalSession::started, this, &TerminalNotice::dismiss);
    connect(&session, &TerminalSession::connectionRestored, this, &TerminalNotice::dismiss);
    connect(&session, &TerminalSession::exited, this, &TerminalNotice::dismiss);
    connect(&session, &TerminalSession::failed, this, &TerminalNotice::showEnded);
}

void TerminalNotice::showWaiting(const QString& title, const QString& message) {
    dismiss();
    banner_->setTone(faifo::BannerTone::Info);
    present(title, message);
    delay_.start();
}

void TerminalNotice::showEnded(const QString& message) {
    dismiss();
    banner_->setTone(faifo::BannerTone::Danger);
    present(tr("No terminal on %1").arg(machine_), message);
    if (banner_->action() == nullptr) {
        auto* restart = banner_->setAction(tr("New terminal"));
        restart->setObjectName(QStringLiteral("terminalNoticeRestart"));
        connect(restart, &QAbstractButton::clicked, this, &TerminalNotice::restartRequested);
    }
    banner_->action()->show();
    show();
    raise();
    place();
}

void TerminalNotice::present(const QString& title, const QString& message) {
    banner_->setTitle(title);
    banner_->setMessage(message);
    // The kit's banner has no name of its own: a screen reader would announce an empty group.
    banner_->setAccessibleName(title);
    banner_->setAccessibleDescription(message);
    if (banner_->action() != nullptr)
        banner_->action()->hide();
}

void TerminalNotice::dismiss() {
    delay_.stop();
    hide();
}

void TerminalNotice::place() {
    const int width = parentWidget()->width();
    const int height = hasHeightForWidth() ? heightForWidth(width) : sizeHint().height();
    // An untouched screen has nothing to keep free.
    const VTermPos cursor = session_.cursorPosition();
    const bool textAbove = (cursor.row > 0 || cursor.col > 0) && cursor.row < session_.rows() / 2;
    setGeometry(0, textAbove ? parentWidget()->height() - height : 0, width, height);
}

bool TerminalNotice::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize && isVisible())
        place();
    return QWidget::eventFilter(watched, event);
}

void TerminalNotice::paintEvent(QPaintEvent*) {
    // The banner's own colours let what is behind them through.
    QPainter(this).fillRect(
        rect(), faifo::Tokens::color(u"page-bg", faifo::Appearance::instance().theme()));
}

} // namespace faifocode
