#include "terminal/PasteQuestion.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoTextArea.h"

#include <QCoreApplication>
#include <QLabel>
#include <QShortcut>
#include <QTextEdit>
#include <QVBoxLayout>

#include <memory>
#include <utility>

namespace faifocode {
namespace {

struct PasteQuestionText final {
    Q_DECLARE_TR_FUNCTIONS(PasteQuestion)

  public:
    static QString title(const PasteReview& review) {
        return review.lines == 1 ? tr("Paste 1 line?") : tr("Paste %1 lines?").arg(review.lines);
    }

    static QString reasons(const PasteReview& review) {
        QStringList reasons;
        if (review.runsLines)
            reasons.append(tr("The running program treats each line break as Return, so pasted "
                              "commands can run right away."));
        if (review.controlCharacters == 1)
            reasons.append(tr("The text contains 1 control character. It will be removed."));
        else if (review.controlCharacters > 1)
            reasons.append(tr("The text contains %1 control characters. They will be removed.")
                               .arg(review.controlCharacters));
        if (review.exceededLimit == 1)
            reasons.append(tr("You asked to confirm a paste longer than 1 line."));
        else if (review.exceededLimit > 1)
            reasons.append(
                tr("You asked to confirm a paste longer than %1 lines.").arg(review.exceededLimit));
        return reasons.join(QLatin1Char('\n'));
    }

    static QString previewName() { return tr("Text to paste"); }
    static QString cancel() { return tr("Cancel"); }
    static QString oneLine() { return tr("Paste as One Line"); }
    static QString paste() { return tr("Paste"); }
};

} // namespace

faifo::Dialog* askBeforePaste(QWidget* anchor, const QString& text, const PasteReview& review,
                              std::function<void(PasteChoice)> answer) {
    auto* dialog = new faifo::Dialog(PasteQuestionText::title(review), anchor);
    dialog->setObjectName(QStringLiteral("pasteQuestion"));

    auto* body = new QWidget(dialog);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    auto* reasons = new QLabel(PasteQuestionText::reasons(review), body);
    reasons->setObjectName(QStringLiteral("pasteReasons"));
    reasons->setTextFormat(Qt::PlainText);
    reasons->setWordWrap(true);
    layout->addWidget(reasons);
    auto* preview = new faifo::TextArea(body);
    preview->setObjectName(QStringLiteral("pastePreview"));
    preview->setAccessibleName(PasteQuestionText::previewName());
    if (const QString family = faifo::Profile::current().monoFamily(); !family.isEmpty()) {
        QFont mono = preview->editor()->font();
        mono.setFamily(family);
        preview->editor()->setFont(mono);
    }
    preview->setMinimumLines(1);
    preview->setMaximumLines(8);
    preview->setText(paste_guard::preview(text));
    preview->editor()->setReadOnly(true);
    layout->addWidget(preview);
    dialog->setBody(body);

    auto* cancel = dialog->addButton(PasteQuestionText::cancel());
    cancel->setObjectName(QStringLiteral("pasteCancel"));
    auto* oneLine = dialog->addButton(PasteQuestionText::oneLine());
    oneLine->setObjectName(QStringLiteral("pasteAsOneLine"));
    oneLine->setEnabled(paste_guard::hasLineBreak(text));
    auto* paste = dialog->addButton(PasteQuestionText::paste(), faifo::ButtonVariant::Primary);
    paste->setObjectName(QStringLiteral("pasteAccept"));

    auto choice = std::make_shared<PasteChoice>(PasteChoice::Cancel);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(oneLine, &QAbstractButton::clicked, dialog, [dialog, choice] {
        *choice = PasteChoice::PasteAsOneLine;
        dialog->accept();
    });
    QObject::connect(paste, &QAbstractButton::clicked, dialog, [dialog, choice] {
        *choice = PasteChoice::Paste;
        dialog->accept();
    });
    // Return presses the focused button, as in a QDialog.
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* enter = new QShortcut(QKeySequence(key), dialog);
        enter->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(enter, &QShortcut::activated, dialog, [cancel, oneLine, paste] {
            for (faifo::Button* button : {cancel, oneLine, paste})
                if (button->hasFocus())
                    button->click();
        });
    }
    QObject::connect(dialog, &faifo::Dialog::finished, dialog,
                     [dialog, choice, answer = std::move(answer)] {
                         dialog->deleteLater();
                         answer(*choice);
                     });
    dialog->open();
    // Return typed out of habit after a paste must not confirm it.
    cancel->setFocus(Qt::PopupFocusReason);
    return dialog;
}

} // namespace faifocode
