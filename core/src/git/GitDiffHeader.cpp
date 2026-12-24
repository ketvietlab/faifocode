#include "git/GitDiffHeader.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"

#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace faifocode {
namespace {

// Room the file name keeps before the actions give up their names.
constexpr qreal comfortableTextWidth = 200;
constexpr qreal minimumTextWidth = 96;

int px(const qreal logical) { return qRound(faifo::Appearance::instance().scaled(logical)); }

QColor ink(const QStringView token) {
    return faifo::Tokens::color(token, faifo::Appearance::instance().theme());
}

// One line that ends in an ellipsis instead of being cut, with the whole text in its tooltip.
// It can be selected while it is whole, so a copy never holds an ellipsis.
class ElidedLabel final : public QLabel {
  public:
    ElidedLabel(const Qt::TextElideMode mode, QWidget* parent) : QLabel(parent), mode_(mode) {
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    void setFullText(const QString& text) {
        full_ = text;
        setAccessibleName(text);
        updateGeometry();
        elide();
    }

    [[nodiscard]] QSize sizeHint() const override {
        return {fontMetrics().horizontalAdvance(full_) + 2, fontMetrics().height()};
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return {0, fontMetrics().height()}; }

  protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        elide();
    }
    void changeEvent(QEvent* event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange)
            elide();
    }

  private:
    void elide() {
        const QString shown = fontMetrics().elidedText(full_, mode_, width());
        if (shown != text())
            setText(shown);
        const bool whole = shown == full_;
        setToolTip(whole ? QString() : full_);
        const auto flags = whole ? Qt::TextSelectableByMouse : Qt::NoTextInteraction;
        if (textInteractionFlags() != flags)
            setTextInteractionFlags(flags);
    }

    QString full_;
    Qt::TextElideMode mode_;
};

QString scopeText(const GitDiffMode mode) {
    switch (mode) {
    case GitDiffMode::Staged:
        return QStringLiteral("Staged");
    case GitDiffMode::Unstaged:
        return QStringLiteral("Working tree");
    case GitDiffMode::Combined:
        return QStringLiteral("All changes");
    }
    return {};
}

faifo::BadgeTone scopeTone(const GitDiffMode mode) {
    switch (mode) {
    case GitDiffMode::Staged:
        return faifo::BadgeTone::Success;
    case GitDiffMode::Unstaged:
        return faifo::BadgeTone::Accent;
    case GitDiffMode::Combined:
        break;
    }
    return faifo::BadgeTone::Neutral;
}

faifo::Button* action(const char* objectName, const QStringView icon, const QString& name,
                      const QString& toolTip, QWidget* parent) {
    auto* button = new faifo::Button(name, faifo::ButtonVariant::Ghost, parent);
    button->setObjectName(QString::fromLatin1(objectName));
    button->setControlSize(faifo::ControlSize::Small);
    button->setAccessibleName(name);
    button->setToolTip(toolTip);
    button->setProperty("actionIcon", faifo::Icons::codeForLucide(icon));
    return button;
}

void setInk(QLabel* label, const QStringView token) {
    auto palette = label->palette();
    palette.setColor(QPalette::WindowText, ink(token));
    label->setPalette(palette);
}

void setTextSize(QLabel* label, const QStringView token, const QFont::Weight weight) {
    QFont font = label->font();
    font.setPixelSize(px(faifo::Tokens::px(token)));
    font.setWeight(weight);
    label->setFont(font);
}

} // namespace

GitDiffHeader::GitDiffHeader(QWidget* parent)
    : QWidget(parent), layout_(new QHBoxLayout(this)),
      file_(new ElidedLabel(Qt::ElideMiddle, this)), stats_(new QLabel(this)),
      path_(new ElidedLabel(Qt::ElideMiddle, this)), scope_(new faifo::Badge({}, {}, this)),
      open_(action("diffOpen", u"file", QStringLiteral("Open File"),
                   QStringLiteral("Open the working file"), this)),
      context_(action("diffContext", u"list-filter", {}, {}, this)),
      copy_(action("diffCopy", u"copy", QStringLiteral("Copy Diff"),
                   QStringLiteral("Copy this diff"), this)),
      refresh_(action("diffRefresh", u"refresh-cw", QStringLiteral("Refresh this diff"),
                      QStringLiteral("Refresh this diff"), this)) {
    setObjectName(QStringLiteral("diffHeader"));
    file_->setObjectName(QStringLiteral("diffFile"));
    stats_->setObjectName(QStringLiteral("diffStats"));
    path_->setObjectName(QStringLiteral("diffPath"));
    scope_->setObjectName(QStringLiteral("diffScope"));
    context_->setCheckable(true);
    // Always an icon.
    refresh_->setText({});
    refresh_->setIcon(faifo::Icons::icon(refresh_->property("actionIcon").toString()));

    auto* title = new QHBoxLayout;
    title->addWidget(file_);
    title->addWidget(stats_);
    title->addStretch();
    auto* place = new QHBoxLayout;
    place->addWidget(scope_);
    place->addWidget(path_);
    place->addStretch();
    auto* text = new QVBoxLayout;
    text->addLayout(title);
    text->addLayout(place);
    layout_->addLayout(text, 1);
    for (auto* button : {open_, context_, copy_, refresh_})
        layout_->addWidget(button, 0, Qt::AlignVCenter);

    setUnchangedRowsHidden(true);
    connect(open_, &QAbstractButton::clicked, this, &GitDiffHeader::openRequested);
    connect(copy_, &QAbstractButton::clicked, this, &GitDiffHeader::copyRequested);
    connect(refresh_, &QAbstractButton::clicked, this, &GitDiffHeader::refreshRequested);
    connect(context_, &QAbstractButton::toggled, this, [this](const bool hidden) {
        showContextName();
        arrange();
        emit unchangedRowsHiddenChanged(hidden);
    });
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::themeChanged, this, &GitDiffHeader::applyInk);
    connect(&appearance, &faifo::Appearance::zoomChanged, this, &GitDiffHeader::applyMetrics);
    applyInk();
    applyMetrics();
}

void GitDiffHeader::setFile(const QString& filePath, const GitDiffMode mode) {
    static_cast<ElidedLabel*>(file_)->setFullText(QFileInfo(filePath).fileName());
    static_cast<ElidedLabel*>(path_)->setFullText(filePath);
    scope_->setText(scopeText(mode));
    scope_->setTone(scopeTone(mode));
    arrange();
}

void GitDiffHeader::setStats(const int additions, const int deletions) {
    stats_->setText(QStringLiteral("+%1  −%2").arg(additions).arg(deletions));
    arrange();
}

void GitDiffHeader::setOpenEnabled(const bool enabled) { open_->setEnabled(enabled); }

void GitDiffHeader::setUnchangedRowsHidden(const bool hidden) {
    const QSignalBlocker quiet(context_);
    context_->setChecked(hidden);
    showContextName();
    arrange();
}

void GitDiffHeader::showContextName() {
    const auto name =
        context_->isChecked() ? QStringLiteral("Show Context") : QStringLiteral("Hide Context");
    context_->setAccessibleName(name);
    context_->setToolTip(name + QStringLiteral(": the unchanged rows around each change"));
}

void GitDiffHeader::applyMetrics() {
    const int gap = px(faifo::Tokens::px(u"space-2"));
    layout_->setContentsMargins(px(14), px(8), px(10), px(9));
    layout_->setSpacing(px(4));
    for (int row = 0; row < layout_->itemAt(0)->layout()->count(); ++row)
        layout_->itemAt(0)->layout()->itemAt(row)->layout()->setSpacing(gap);
    layout_->itemAt(0)->layout()->setSpacing(px(4));
    setTextSize(file_, u"text-sm", QFont::DemiBold);
    setTextSize(stats_, u"text-xs", QFont::Normal);
    setTextSize(path_, u"text-xs", QFont::Normal);
    arrange();
}

void GitDiffHeader::applyInk() {
    setInk(file_, u"text-main");
    setInk(stats_, u"text-muted");
    setInk(path_, u"text-muted");
    update();
}

int GitDiffHeader::widthWith(const bool names) const {
    const auto margins = layout_->contentsMargins();
    int width =
        margins.left() + margins.right() + px(names ? comfortableTextWidth : minimumTextWidth);
    for (const auto* button : {open_, context_, copy_, refresh_}) {
        faifo::Button probe(names && button != refresh_ ? button->accessibleName() : QString());
        probe.setControlSize(button->controlSize());
        if (probe.text().isEmpty())
            probe.setIcon(refresh_->icon());
        probe.setFont(button->font());
        width += layout_->spacing() + probe.sizeHint().width();
    }
    return width;
}

void GitDiffHeader::arrange() {
    const bool names = width() >= widthWith(true);
    for (auto* button : {open_, context_, copy_}) {
        button->setText(names ? button->accessibleName() : QString());
        button->setIcon(names ? QIcon()
                              : faifo::Icons::icon(button->property("actionIcon").toString()));
        button->updateGeometry();
    }
    updateGeometry();
}

QSize GitDiffHeader::sizeHint() const { return {widthWith(true), QWidget::sizeHint().height()}; }

QSize GitDiffHeader::minimumSizeHint() const {
    return {widthWith(false), QWidget::minimumSizeHint().height()};
}

void GitDiffHeader::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), ink(u"panel-bg-subtle"));
    painter.fillRect(0, height() - 1, width(), 1, ink(u"panel-border"));
}

void GitDiffHeader::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    arrange();
}

} // namespace faifocode
