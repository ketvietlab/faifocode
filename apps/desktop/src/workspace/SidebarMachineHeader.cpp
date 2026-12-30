#include "workspace/SidebarMachineHeader.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"

#include <QAbstractButton>
#include <QAction>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QTimer>
#include <QToolTip>

namespace faifocode {
namespace {

// Design pixels, as in the mock.
constexpr qreal kLead = 8;
constexpr qreal kLine = 34;
constexpr qreal kRepairTop = 32;
constexpr qreal kRepairHeight = 30;
constexpr qreal kIconLeft = 6;
constexpr qreal kIconSide = 14;
constexpr qreal kNameLeft = 26;
constexpr qreal kGap = 6;
constexpr qreal kEnd = 4;
constexpr qreal kDetailMost = 100;
// Below this a cut status word says nothing.
constexpr qreal kDetailLeast = 36;

int px(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

QColor color(const QStringView token) {
    return faifo::Tokens::color(token, faifo::Appearance::instance().theme());
}

QIcon icon(const QStringView lucide) {
    return faifo::Icons::icon(faifo::Icons::codeForLucide(lucide));
}

QFont sized(QFont font, const qreal pixels, const QFont::Weight weight = QFont::Normal) {
    font.setPixelSize(px(pixels));
    font.setWeight(weight);
    return font;
}

} // namespace

// The name line: the whole of it folds the machine.
class SidebarMachineHeader::Fold final : public QAbstractButton {
  public:
    explicit Fold(SidebarMachineHeader* header) : QAbstractButton(header), header_(header) {
        setFocusPolicy(Qt::StrongFocus);
    }

    // The name takes its room first; the status word has what is left.
    [[nodiscard]] QRect nameRect() const {
        const QFontMetrics metrics(sized(font(), 13, QFont::DemiBold));
        const int left = px(kNameLeft);
        const int wanted = metrics.horizontalAdvance(header_->section_.name) + 1;
        return {left, 0, qMax(0, qMin(wanted, end_ - px(8) - left)), height()};
    }
    // Empty where the status word has no room worth reading.
    [[nodiscard]] QRect detailRect() const {
        const QString detail = header_->detailText();
        if (detail.isEmpty())
            return {};
        const QRect name = nameRect();
        const int left = name.x() + name.width() + px(kGap);
        const int wanted = QFontMetrics(sized(font(), 12)).horizontalAdvance(detail) + 2;
        const int width = qMin(wanted, qMin(end_ - px(8) - left, px(kDetailMost)));
        if (width < qMin(wanted, px(kDetailLeast)))
            return {};
        return {left, 0, width, height()};
    }
    // Where the trailing buttons start.
    void setEnd(const int end) {
        end_ = end;
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool alone = header_->alone_;
        const bool away = header_->section_.state != SidebarSection::State::Connected;
        painter.setPen(Qt::NoPen);
        painter.setBrush(underMouse() && !alone ? color(u"surface-hover")
                                                : QColor(Qt::transparent));
        painter.drawRoundedRect(rect(), px(6), px(6));
        if (hasFocus()) {
            painter.setPen(QPen(color(u"focus-border"), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), px(6), px(6));
        }
        // The fold arrow takes the icon's place under the pointer and while folded.
        const bool machine = alone || (header_->expanded_ && !header_->hot());
        const QStringView glyph = machine ? (header_->section_.route == SidebarSection::Route::None
                                                 ? QStringView(u"monitor")
                                                 : QStringView(u"terminal"))
                                          : (header_->expanded_ ? QStringView(u"chevron-down")
                                                                : QStringView(u"chevron-right"));
        const int side = px(kIconSide);
        painter.drawPixmap(
            QPoint(px(kIconLeft), (height() - side) / 2),
            faifo::Icons::pixmap(faifo::Icons::codeForLucide(glyph), side, devicePixelRatioF(),
                                 color(away && machine ? u"text-muted" : u"text-secondary")));
        const QRect name = nameRect();
        const QFont strong = sized(font(), 13, QFont::DemiBold);
        painter.setFont(strong);
        painter.setPen(color(away ? u"text-secondary" : u"text-main"));
        painter.drawText(name, Qt::AlignLeft | Qt::AlignVCenter, header_->shownName());
        const QRect detail = detailRect();
        if (detail.isEmpty())
            return;
        const QFont small = sized(font(), 12);
        painter.setFont(small);
        painter.setPen(color(away ? u"text-secondary" : u"text-muted"));
        painter.drawText(
            detail, Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(small).elidedText(header_->detailText(), Qt::ElideRight, detail.width()));
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            click();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }

  private:
    SidebarMachineHeader* header_;
    int end_{0};
};

SidebarMachineHeader::SidebarMachineHeader(QWidget* parent)
    : QWidget(parent), fold_(new Fold(this)),
      waitingBadge_(new faifo::Badge({}, faifo::BadgeTone::Accent, this)),
      more_(new faifo::IconButton(icon(u"ellipsis"), tr("Machine actions"), this)),
      add_(new faifo::IconButton(icon(u"plus"), tr("Add repository"), this)),
      repairLabel_(new QLabel(this)),
      repairButton_(new faifo::Button({}, faifo::ButtonVariant::Secondary, this)) {
    fold_->setObjectName(QStringLiteral("productMachineFold"));
    waitingBadge_->setObjectName(QStringLiteral("productMachineWaiting"));
    more_->setObjectName(QStringLiteral("productMachineActions"));
    add_->setObjectName(QStringLiteral("productMachineAddRepository"));
    repairLabel_->setObjectName(QStringLiteral("productMachineRepairText"));
    repairButton_->setObjectName(QStringLiteral("productMachineRepair"));
    for (faifo::IconButton* button : {more_, add_})
        button->setControlSize(faifo::ControlSize::Small);
    repairButton_->setControlSize(faifo::ControlSize::Small);
    for (QWidget* part : tabStops())
        part->installEventFilter(this);
    connect(fold_, &QAbstractButton::clicked, this, [this] {
        if (!alone_)
            emit toggled(section_.id, !expanded_);
    });
    connect(add_, &QAbstractButton::clicked, this,
            [this] { emit addRepositoryRequested(section_.id); });
    connect(more_, &QAbstractButton::clicked, this, [this] {
        QMenu* menu = createMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(more_->mapToGlobal(QPoint(0, more_->height())));
    });
    connect(repairButton_, &QAbstractButton::clicked, this, &SidebarMachineHeader::repair);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (section_.route == SidebarSection::Route::None)
            return;
        QMenu* menu = createMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(mapToGlobal(at));
    });
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] { refresh(); });
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { refresh(); });
}

void SidebarMachineHeader::present(const SidebarSection& section, const bool expanded,
                                   const bool alone, const bool divided) {
    section_ = section;
    expanded_ = expanded || alone;
    alone_ = alone;
    divided_ = divided;
    refresh();
}

void SidebarMachineHeader::setWaiting(const int count) {
    if (waiting_ == count)
        return;
    waiting_ = count;
    refresh();
}

QString SidebarMachineHeader::shownName() const {
    return QFontMetrics(sized(fold_->font(), 13, QFont::DemiBold))
        .elidedText(section_.name, Qt::ElideMiddle, fold_->nameRect().width());
}

QString SidebarMachineHeader::stateText() const {
    switch (section_.state) {
    case SidebarSection::State::Connecting:
        return tr("Connecting…");
    case SidebarSection::State::Reconnecting:
        return tr("Reconnecting…");
    case SidebarSection::State::Offline:
        return tr("Offline");
    case SidebarSection::State::Update:
        return tr("Update needed");
    case SidebarSection::State::Elsewhere:
        return tr("In another window");
    case SidebarSection::State::Connected:
        break;
    }
    return {};
}

QString SidebarMachineHeader::buttonText() const {
    switch (section_.state) {
    case SidebarSection::State::Offline:
        return tr("Connect");
    case SidebarSection::State::Update:
        return tr("Update");
    case SidebarSection::State::Elsewhere:
        return tr("Show");
    default:
        return {};
    }
}

QString SidebarMachineHeader::repairText() const {
    if (buttonText().isEmpty() || !expanded_)
        return {};
    if (section_.state != SidebarSection::State::Offline || !section_.since.isValid())
        return stateText();
    const QDateTime since = section_.since.toLocalTime();
    const QString when = since.date() == QDate::currentDate()
                             ? QLocale().toString(since.time(), QLocale::ShortFormat)
                             : QLocale().toString(since.date(), QLocale::ShortFormat);
    return tr("Offline since %1").arg(when);
}

QString SidebarMachineHeader::routeText() const {
    return section_.route == SidebarSection::Route::Ssh     ? QStringLiteral("SSH")
           : section_.route == SidebarSection::Route::Relay ? tr("Relay")
                                                            : QString();
}

QString SidebarMachineHeader::detailText() const {
    const QString route = routeText();
    if (!repairText().isEmpty())
        return route;
    if (section_.state != SidebarSection::State::Connected)
        return stateText();
    return alone_ ? QString() : route;
}

QList<QWidget*> SidebarMachineHeader::tabStops() const {
    return {fold_, more_, add_, repairButton_};
}

QMenu* SidebarMachineHeader::createMenu(QWidget* parent) {
    auto* menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("productMachineMenu"));
    QAction* add = menu->addAction(icon(u"plus"), tr("Add repository…"));
    add->setObjectName(QStringLiteral("productMachineAddAction"));
    add->setEnabled(section_.state == SidebarSection::State::Connected &&
                    section_.canAddRepository);
    connect(add, &QAction::triggered, this, [this] { emit addRepositoryRequested(section_.id); });
    QAction* details = menu->addAction(icon(u"network"), tr("Connection details"));
    details->setObjectName(QStringLiteral("productMachineDetailsAction"));
    connect(details, &QAction::triggered, this,
            [this] { emit connectionDetailsRequested(section_.id); });
    menu->addSeparator();
    QAction* disconnect = menu->addAction(icon(u"log-out"), tr("Disconnect"));
    disconnect->setObjectName(QStringLiteral("productMachineDisconnectAction"));
    connect(disconnect, &QAction::triggered, this,
            [this] { emit disconnectRequested(section_.id); });
    return menu;
}

void SidebarMachineHeader::repair() {
    if (section_.state == SidebarSection::State::Offline)
        emit connectRequested(section_.id);
    else if (section_.state == SidebarSection::State::Update)
        emit updateRequested(section_.id);
    else if (section_.state == SidebarSection::State::Elsewhere)
        emit showWindowRequested(section_.id);
}

bool SidebarMachineHeader::hot() const {
    if (underMouse())
        return true;
    for (const QWidget* part :
         {static_cast<const QWidget*>(fold_), static_cast<const QWidget*>(more_),
          static_cast<const QWidget*>(add_)})
        if (part->hasFocus())
            return true;
    return false;
}

void SidebarMachineHeader::refresh() {
    fold_->setEnabled(true);
    fold_->setFocusPolicy(alone_ ? Qt::NoFocus : Qt::StrongFocus);
    // The line may cut or drop these words, so the name and tooltip say all of them.
    QStringList status{routeText(), stateText()};
    status.removeAll(QString());
    fold_->setAccessibleName((QStringList{section_.name} + status).join(QStringLiteral(", ")));
    QStringList said{section_.state == SidebarSection::State::Connected ? tr("Connected")
                                                                        : stateText()};
    if (!alone_)
        said << (expanded_ ? tr("Expanded") : tr("Collapsed"));
    if (!expanded_ && waiting_ > 0)
        said << tr("%n waiting for you", nullptr, waiting_);
    fold_->setAccessibleDescription(said.join(QStringLiteral(", ")));
    QStringList tip{section_.name};
    if (!status.isEmpty())
        tip << status.join(QStringLiteral(", "));
    if (!section_.reason.isEmpty() && section_.reason != stateText())
        tip << section_.reason;
    fold_->setToolTip(tip.join(QLatin1Char('\n')));
    const QString addText = tr("Add repository on %1").arg(section_.name);
    add_->setAccessibleName(addText);
    // Shown but off: the machine is here, and repositories are not added from this window.
    const QString addHelp =
        section_.canAddRepository
            ? QString()
            : tr("To add a repository on %1, open FaifoCode on that computer or connect to it "
                 "over SSH.")
                  .arg(section_.name);
    add_->setToolTip(addHelp.isEmpty() ? addText : addHelp);
    add_->setAccessibleDescription(addHelp);
    more_->setAccessibleName(tr("Actions for %1").arg(section_.name));
    add_->setEnabled(section_.canAddRepository);
    waitingBadge_->setText(QString::number(waiting_));
    QFont small = sized(font(), 12);
    repairLabel_->setFont(small);
    QPalette palette = repairLabel_->palette();
    palette.setColor(QPalette::WindowText, color(u"text-secondary"));
    repairLabel_->setPalette(palette);
    repairButton_->setText(buttonText());
    repairButton_->setAccessibleName(buttonText() + QLatin1Char(' ') + section_.name);
    setFixedHeight(sizeHint().height());
    place();
    updateGeometry();
    update();
}

// The button takes a line of its own where the text beside it would be cut.
bool SidebarMachineHeader::stacked() const {
    const QString text = repairText();
    return !text.isEmpty() && px(kNameLeft) +
                                      QFontMetrics(repairLabel_->font()).horizontalAdvance(text) +
                                      px(kGap) + repairButton_->sizeHint().width() + px(kEnd) >
                                  width();
}

QSize SidebarMachineHeader::sizeHint() const {
    const int repair = repairText().isEmpty() ? 0 : px(kLine) + (stacked() ? px(kRepairHeight) : 0);
    return {px(180), px((divided_ ? kLead : 0) + kLine) + repair};
}

void SidebarMachineHeader::place() {
    const int lead = px(divided_ ? kLead : 0);
    const int line = px(kLine);
    fold_->setGeometry(0, lead, width(), line);
    const bool away = section_.state != SidebarSection::State::Connected;
    add_->setVisible(!away);
    more_->setVisible(section_.route != SidebarSection::Route::None && hot());
    waitingBadge_->setVisible(!expanded_ && waiting_ > 0);
    int right = width() - px(kEnd);
    for (QWidget* part : {static_cast<QWidget*>(add_), static_cast<QWidget*>(more_),
                          static_cast<QWidget*>(waitingBadge_)}) {
        if (part->isHidden())
            continue;
        const QSize size = part->sizeHint();
        right -= size.width();
        part->setGeometry(right, lead + (line - size.height()) / 2, size.width(), size.height());
        part->raise();
        right -= px(2);
    }
    fold_->setEnd(right);
    const QString text = repairText();
    repairLabel_->setVisible(!text.isEmpty());
    repairButton_->setVisible(!text.isEmpty());
    if (text.isEmpty())
        return;
    const QSize button = repairButton_->sizeHint();
    const int top = lead + px(kRepairTop);
    const int height = px(kRepairHeight);
    const bool below = stacked();
    repairButton_->setGeometry(width() - px(kEnd) - button.width(),
                               top + (below ? height : 0) + (height - button.height()) / 2,
                               button.width(), button.height());
    const int left = px(kNameLeft);
    const int room = qMax(0, (below ? width() - px(kEnd) : repairButton_->x() - px(kGap)) - left);
    repairLabel_->setGeometry(left, top, room, height);
    repairLabel_->setText(
        QFontMetrics(repairLabel_->font()).elidedText(text, Qt::ElideRight, room));
    repairLabel_->setAccessibleName(text);
}

bool SidebarMachineHeader::eventFilter(QObject* watched, QEvent* event) {
    // The actions show while something of the heading has the focus, so that Tab reaches them.
    if (watched == fold_ && event->type() == QEvent::FocusOut)
        QToolTip::hideText();
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
        // The tooltip comes after the focus change: Qt takes one away that is shown during it.
        const bool named = watched == fold_ && event->type() == QEvent::FocusIn;
        const Qt::FocusReason reason = static_cast<QFocusEvent*>(event)->reason();
        QTimer::singleShot(0, this, [this, named, reason] {
            place();
            fold_->update();
            if (named && fold_->hasFocus())
                sayFullName(reason);
        });
    }
    if (event->type() == QEvent::KeyPress && watched != fold_) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            static_cast<QAbstractButton*>(watched)->click();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// A keyboard user reads what the pointer's tooltip says: a name cut short, or why it is away.
void SidebarMachineHeader::sayFullName(const Qt::FocusReason reason) {
    if (reason != Qt::TabFocusReason && reason != Qt::BacktabFocusReason &&
        reason != Qt::ShortcutFocusReason)
        return;
    const QFontMetrics metrics(sized(fold_->font(), 13, QFont::DemiBold));
    if (section_.reason.isEmpty() && stateText().isEmpty() &&
        metrics.horizontalAdvance(section_.name) <= fold_->nameRect().width())
        return;
    QToolTip::showText(fold_->mapToGlobal(QPoint(px(kNameLeft), fold_->height())), fold_->toolTip(),
                       fold_);
}

void SidebarMachineHeader::paintEvent(QPaintEvent*) {
    if (!divided_)
        return;
    QPainter(this).fillRect(QRect(0, px(3), width(), 1), color(u"panel-border"));
}

void SidebarMachineHeader::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (const int wanted = sizeHint().height(); wanted != height())
        setFixedHeight(wanted);
    place();
}

void SidebarMachineHeader::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    place();
    fold_->update();
}

void SidebarMachineHeader::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    place();
    fold_->update();
}

} // namespace faifocode
