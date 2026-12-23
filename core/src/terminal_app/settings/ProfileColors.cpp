#include "terminal_app/settings/ProfileColors.h"

#include "terminal_app/TerminalAppearance.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoTokens.h"

#include <QAbstractButton>
#include <QColorDialog>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

namespace faifocode {
namespace {

class Swatch final : public QAbstractButton {
  public:
    explicit Swatch(const QString& label, QWidget* parent) : QAbstractButton(parent) {
        setAccessibleName(label);
        setToolTip(label);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
    }
    void setColor(const QColor& color, const bool own) {
        color_ = color;
        own_ = own;
        update();
    }
    QSize sizeHint() const override {
        const auto& appearance = faifo::Appearance::instance();
        return {qRound(appearance.scaled(28)), qRound(appearance.scaled(24))};
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto theme = faifo::Appearance::instance().theme();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal radius = faifo::Tokens::px(u"radius-sm");
        painter.setPen(faifo::Tokens::color(u"border-default", theme));
        painter.setBrush(color_);
        painter.drawRoundedRect(QRectF(rect()).adjusted(2.5, 2.5, -2.5, -2.5), radius, radius);
        if (own_ || hasFocus()) {
            painter.setPen(
                QPen(faifo::Tokens::color(hasFocus() ? u"focus-border" : u"accent", theme), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), radius + 2,
                                    radius + 2);
        }
    }

  private:
    QColor color_;
    bool own_ = false;
};

} // namespace

ProfileColors::ProfileColors(QWidget* parent) : QWidget(parent) {
    const auto& appearance = faifo::Appearance::instance();
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(qRound(appearance.scaled(10)));

    auto* roles = new QHBoxLayout;
    roles->setSpacing(qRound(appearance.scaled(6)));
    for (const auto& [role, label] :
         {std::pair{QStringLiteral("fg"), QStringLiteral("Text")},
          std::pair{QStringLiteral("bg"), QStringLiteral("Background")},
          std::pair{QStringLiteral("cursor"), QStringLiteral("Cursor")},
          std::pair{QStringLiteral("selection"), QStringLiteral("Selection")}}) {
        roles->addWidget(addSwatch(role, label));
        auto* text = new QLabel(label, this);
        QFont font = text->font();
        font.setPixelSize(qRound(appearance.scaled(faifo::Tokens::px(u"text-sm"))));
        text->setFont(font);
        roles->addWidget(text);
        roles->addSpacing(qRound(appearance.scaled(8)));
    }
    roles->addStretch(1);
    column->addLayout(roles);

    auto* ansi = new QGridLayout;
    ansi->setSpacing(qRound(appearance.scaled(4)));
    const QStringList names{QStringLiteral("Black"), QStringLiteral("Red"),
                            QStringLiteral("Green"), QStringLiteral("Yellow"),
                            QStringLiteral("Blue"),  QStringLiteral("Magenta"),
                            QStringLiteral("Cyan"),  QStringLiteral("White")};
    for (int index = 0; index < 16; ++index) {
        const QString& name = names.at(index % 8);
        ansi->addWidget(
            addSwatch(QStringLiteral("ansi%1").arg(index),
                      index < 8 ? name : QStringLiteral("Bright %1").arg(name.toLower())),
            index / 8, index % 8);
    }
    ansi->setColumnStretch(8, 1);
    column->addLayout(ansi);

    auto* reset = new faifo::Button(QStringLiteral("Use the scheme's colors"),
                                    faifo::ButtonVariant::Secondary, this);
    reset->setControlSize(faifo::ControlSize::Small);
    reset_ = reset;
    column->addWidget(reset, 0, Qt::AlignLeft);
    connect(reset, &QAbstractButton::clicked, this, [this] { emit colorsChanged({}); });
}

QAbstractButton* ProfileColors::addSwatch(const QString& role, const QString& label) {
    auto* swatch = new Swatch(label, this);
    swatches_.insert(role, swatch);
    connect(swatch, &QAbstractButton::clicked, this, [this, role, label] { pick(role, label); });
    return swatch;
}

void ProfileColors::setProfile(const TerminalProfile& profile) {
    profile_ = profile;
    const auto scheme = terminalProfileScheme(profile);
    for (const auto& [role, button] : swatches_.asKeyValueRange())
        static_cast<Swatch*>(button)->setColor(scheme.terminal.value(role),
                                               profile.colors.contains(role));
    reset_->setEnabled(!profile.colors.isEmpty());
}

void ProfileColors::pick(const QString& role, const QString& label) {
    const QColor picked =
        QColorDialog::getColor(terminalProfileScheme(profile_).terminal.value(role), this, label);
    if (!picked.isValid())
        return;
    auto colors = profile_.colors;
    colors.insert(role, picked.name());
    emit colorsChanged(colors);
}

} // namespace faifocode
