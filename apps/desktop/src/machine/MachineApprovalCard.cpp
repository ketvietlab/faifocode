#include "machine/MachineApprovalCard.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoProfile.h"
#include "FaifoQuestionCard.h"
#include "FaifoRichRecipes.h"
#include "FaifoTokens.h"
#include "agent/ApprovalDetails.h"
#include "agent/DaemonTranscriptProjection.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextOption>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

namespace faifocode {
namespace {

qreal scaled(const qreal length) { return faifo::Appearance::instance().scaled(length); }

// A label breaks lines only between words, so a long word would run out of the card unseen.
QString breakable(const QString& text) {
    constexpr int longestWord = 40;
    QString result;
    int run = 0;
    for (const QChar character : text) {
        if (run >= longestWord && !character.isLowSurrogate()) {
            result += QChar(0x200B);
            run = 0;
        }
        result += character;
        run = character.isSpace() ? 0 : run + 1;
    }
    return result;
}

// Text at its full height: every line of it, however long, wraps inside the width.
class CodeText final : public QTextEdit {
  public:
    CodeText(const QString& code, QWidget* parent) : QTextEdit(parent) {
        setReadOnly(true);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setWordWrapMode(QTextOption::WrapAnywhere);
        setTabChangesFocus(true);
        document()->setDocumentMargin(0);
        viewport()->setAutoFillBackground(false);
        setPlainText(code);
    }

    void applyRecipe(const faifo::CodeBlockRecipe& recipe) {
        QFont font = this->font();
        const QString family = faifo::Profile::current().monoFamily();
        if (!family.isEmpty())
            font.setFamily(family);
        font.setStyleHint(QFont::Monospace);
        font.setPixelSize(qRound(scaled(recipe.fontPixels)));
        setFont(font);
        QTextBlockFormat lines;
        lines.setLineHeight(qFloor(font.pixelSize() * recipe.lineHeight),
                            QTextBlockFormat::FixedHeight);
        QTextCursor all(document());
        all.select(QTextCursor::Document);
        all.mergeBlockFormat(lines);
        QPalette colors = palette();
        colors.setColor(QPalette::Text, recipe.text);
        colors.setColor(QPalette::Base, Qt::transparent);
        setPalette(colors);
        fitHeight();
    }

  protected:
    void resizeEvent(QResizeEvent* event) override {
        QTextEdit::resizeEvent(event);
        fitHeight();
    }
    // The card's own scroll area moves the text.
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }

  private:
    void fitHeight() { setFixedHeight(qCeil(document()->size().height())); }
};

// The kit's code block (FaifoCodeBlock.qml) for widgets: its recipe, and Copy in the corner.
class CodeBlock final : public QWidget {
  public:
    CodeBlock(const QString& code, const QString& name, QWidget* parent)
        : QWidget(parent), text_(new CodeText(code, this)),
          copy_(new faifo::IconButton(faifo::Icons::icon(u"copy"), QObject::tr("Copy code"), this)),
          row_(new QHBoxLayout(this)) {
        setObjectName(name);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
        text_->setObjectName(name + QStringLiteral("Text"));
        text_->setAccessibleName(QObject::tr("Code"));
        copy_->setVariant(faifo::ButtonVariant::Ghost);
        copy_->setControlSize(faifo::ControlSize::Small);
        connect(copy_, &QAbstractButton::clicked, this,
                [code] { QApplication::clipboard()->setText(code); });
        row_->addWidget(text_, 1);
        row_->addWidget(copy_, 0, Qt::AlignTop);
        auto* appearance = &faifo::Appearance::instance();
        connect(appearance, &faifo::Appearance::themeChanged, this, &CodeBlock::applyRecipe);
        connect(appearance, &faifo::Appearance::zoomChanged, this, &CodeBlock::applyRecipe);
        applyRecipe();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto recipe = faifo::codeBlockRecipe(faifo::Appearance::instance().theme());
        const qreal radius = scaled(recipe.radius);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(recipe.border, 1));
        painter.setBrush(recipe.background);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }

  private:
    void applyRecipe() {
        const auto recipe = faifo::codeBlockRecipe(faifo::Appearance::instance().theme());
        const int padding = qRound(scaled(recipe.padding));
        row_->setContentsMargins(padding, padding, padding / 2, padding);
        row_->setSpacing(padding / 2);
        text_->applyRecipe(recipe);
        update();
    }

    CodeText* text_;
    faifo::IconButton* copy_;
    QHBoxLayout* row_;
};

class DetailLabel final : public QLabel {
  public:
    DetailLabel(const QString& text, const QString& name, QWidget* parent)
        : QLabel(breakable(text), parent) {
        setObjectName(name);
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        auto* appearance = &faifo::Appearance::instance();
        connect(appearance, &faifo::Appearance::themeChanged, this, &DetailLabel::applyTokens);
        connect(appearance, &faifo::Appearance::zoomChanged, this, &DetailLabel::applyTokens);
        applyTokens();
    }

  private:
    void applyTokens() {
        QFont scaledFont = font();
        scaledFont.setPixelSize(qRound(scaled(13)));
        setFont(scaledFont);
        QPalette colors = palette();
        colors.setColor(
            QPalette::WindowText,
            faifo::Tokens::color(u"text-secondary", faifo::Appearance::instance().theme()));
        setPalette(colors);
    }
};

} // namespace

faifo::QuestionCard* createMachineApprovalCard(const QJsonObject& request, QWidget* parent) {
    const auto details = agent_message::approvalCardData(request);
    const auto detail = [&details](const char* key) {
        return details.value(QLatin1String(key)).toString();
    };
    QString question = request.value(QLatin1String("reason")).toString();
    if (question.isEmpty())
        question = QObject::tr("Allow the agent to continue?");
    auto* card = new faifo::QuestionCard(breakable(question), parent);
    card->setLabel(
        QObject::tr("Approval needed · %1").arg(agent_message::approvalToolLabel(request)));
    // The label names a tool in its server's own words, which are not markup.
    for (auto* label : card->findChildren<QLabel*>())
        label->setTextFormat(Qt::PlainText);
    auto* body = card->body();
    const auto addText = [&](const QString& text, const char* name) {
        if (!text.isEmpty())
            body->addWidget(new DetailLabel(text, QLatin1String(name), card));
    };
    const auto addCode = [&](const QString& code, const char* name) {
        if (!code.isEmpty())
            body->addWidget(new CodeBlock(code, QLatin1String(name), card));
    };
    if (!detail("directory").isEmpty())
        addText(QObject::tr("Runs in %1").arg(detail("directory")), "machineApprovalDirectory");
    addCode(detail("command"), "machineApprovalCommand");
    addText(detail("commandNote"), "machineApprovalCommandNote");
    if (!detail("environment").isEmpty())
        addText(QObject::tr("Environment variables it changes"), "machineApprovalEnvironmentLabel");
    addCode(detail("environment"), "machineApprovalEnvironment");
    addText(detail("environmentNote"), "machineApprovalEnvironmentNote");
    if (!detail("notice").isEmpty()) {
        auto* notice = new faifo::Banner(faifo::BannerTone::Warning, detail("noticeTitle"),
                                         detail("notice"), card);
        notice->setObjectName(QStringLiteral("machineApprovalNotice"));
        body->addWidget(notice);
    }
    return card;
}

} // namespace faifocode
