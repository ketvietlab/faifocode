#include "ui/MessageDialog.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextField.h"
#include <QEventLoop>
#include <QIntValidator>
#include <QLabel>
#include <QPointer>
#include <QShortcut>
#include <QVBoxLayout>

#include <functional>
namespace faifocode::message_dialog {
QMessageBox::StandardButton choose(QWidget* parent, const QString& title, const QString& text,
                                   const QList<Choice>& choices,
                                   QMessageBox::StandardButton defaultButton) {
    Q_ASSERT(parent);
    if (!parent)
        return QMessageBox::Cancel;
    QPointer<faifo::Dialog> dialog = new faifo::Dialog(title, parent);
    dialog->setObjectName(QStringLiteral("messageDialog"));
    auto* body = new QLabel(text, dialog);
    body->setTextFormat(Qt::PlainText);
    body->setWordWrap(true);
    body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dialog->setBody(body);
    QEventLoop loop;
    auto result = QMessageBox::Cancel;
    for (const auto& choice : choices) {
        auto* button = dialog->addButton(
            choice.text, choice.destructive              ? faifo::ButtonVariant::Danger
                         : choice.value == defaultButton ? faifo::ButtonVariant::Primary
                                                         : faifo::ButtonVariant::Secondary);
        button->setProperty("standardButton", int(choice.value));
        QObject::connect(button, &QAbstractButton::clicked, &loop, [&, value = choice.value] {
            result = value;
            if (dialog)
                dialog->accept();
        });
        if (choice.value == defaultButton) {
            auto* enter = new QShortcut(QKeySequence(Qt::Key_Return), dialog);
            enter->setContext(Qt::WidgetWithChildrenShortcut);
            QObject::connect(enter, &QShortcut::activated, button, &QAbstractButton::click);
        }
    }
    QObject::connect(dialog, &faifo::Dialog::finished, &loop, &QEventLoop::quit);
    QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
    dialog->open();
    loop.exec();
    delete dialog.data();
    return result;
}
static QMessageBox::StandardButton message(QWidget* parent, const QString& title,
                                           const QString& text,
                                           QMessageBox::StandardButtons buttons,
                                           QMessageBox::StandardButton defaultButton) {
    const QList<Choice> available = {{QMessageBox::Save, QObject::tr("Save")},
                                     {QMessageBox::Discard, QObject::tr("Discard"), true},
                                     {QMessageBox::Yes, QObject::tr("Yes")},
                                     {QMessageBox::No, QObject::tr("No")},
                                     {QMessageBox::Ok, QObject::tr("OK")},
                                     {QMessageBox::Cancel, QObject::tr("Cancel")}};
    QList<Choice> choices;
    for (const auto& choice : available)
        if (buttons.testFlag(choice.value))
            choices.append(choice);
    if (defaultButton == QMessageBox::NoButton && choices.size() == 1)
        defaultButton = choices.first().value;
    return choose(parent, title, text, choices, defaultButton);
}
namespace {
// A dialog with one text field, named `name` + "Dialog" and `name` + "Field". `prepare` sets the
// field up, and accepting is refused while `valid` is false. Nothing when cancelled.
std::optional<QString> askForText(QWidget* parent, const QString& name, const QString& title,
                                  const QString& label, const QString& value,
                                  const QString& acceptText,
                                  const std::function<void(faifo::TextField*)>& prepare,
                                  const std::function<bool(const QString&)>& valid) {
    Q_ASSERT(parent);
    if (!parent)
        return std::nullopt;
    QPointer<faifo::Dialog> dialog = new faifo::Dialog(title, parent);
    dialog->setObjectName(name + QStringLiteral("Dialog"));
    auto* body = new QWidget(dialog);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* caption = new QLabel(label, body);
    caption->setTextFormat(Qt::PlainText);
    auto* field = new faifo::TextField(body);
    field->setObjectName(name + QStringLiteral("Field"));
    field->setAccessibleName(label);
    prepare(field);
    field->setText(value);
    field->selectAll();
    layout->addWidget(caption);
    layout->addWidget(field);
    dialog->setBody(body);
    QEventLoop loop;
    std::optional<QString> result;
    auto* cancel = dialog->addButton(QObject::tr("Cancel"));
    auto* accept = dialog->addButton(acceptText, faifo::ButtonVariant::Primary);
    const auto submit = [&] {
        if (!valid(field->text()))
            return;
        result = field->text();
        if (dialog)
            dialog->accept();
    };
    QObject::connect(accept, &QAbstractButton::clicked, &loop, submit);
    // Return presses the focused button, as in a QDialog, and submits from the field.
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* enter = new QShortcut(QKeySequence(key), dialog);
        enter->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(enter, &QShortcut::activated, &loop,
                         [cancel, accept] { (cancel->hasFocus() ? cancel : accept)->click(); });
    }
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(dialog, &faifo::Dialog::finished, &loop, &QEventLoop::quit);
    QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
    dialog->open();
    field->setFocus();
    loop.exec();
    delete dialog.data();
    return result;
}
} // namespace

std::optional<int> number(QWidget* parent, const QString& title, const QString& label,
                          const int value, const int minimum, const int maximum,
                          const QString& acceptText) {
    const auto chosen = askForText(
        parent, QStringLiteral("number"), title, label, QString::number(value), acceptText,
        [minimum, maximum](faifo::TextField* field) {
            field->setValidator(new QIntValidator(minimum, maximum, field));
        },
        [minimum, maximum](const QString& entered) {
            bool ok = false;
            const int number = entered.toInt(&ok);
            return ok && number >= minimum && number <= maximum;
        });
    return chosen ? std::optional(chosen->toInt()) : std::nullopt;
}

std::optional<QString> text(QWidget* parent, const QString& title, const QString& label,
                            const QString& value, const int maximumLength,
                            const QString& acceptText) {
    return askForText(
        parent, QStringLiteral("text"), title, label, value, acceptText,
        [maximumLength](faifo::TextField* field) { field->setMaxLength(maximumLength); },
        [](const QString&) { return true; });
}

#define KET_MESSAGE(name)                                                                          \
    QMessageBox::StandardButton name(QWidget* p, const QString& title, const QString& text,        \
                                     QMessageBox::StandardButtons b,                               \
                                     QMessageBox::StandardButton d) {                              \
        return message(p, title, text, b, d);                                                      \
    }
KET_MESSAGE(warning)
KET_MESSAGE(critical)
KET_MESSAGE(information)
KET_MESSAGE(question)
#undef KET_MESSAGE
} // namespace faifocode::message_dialog
