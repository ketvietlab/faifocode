#include "terminal_app/settings/ProfileForm.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/settings/ProfileColors.h"
#include "terminal_app/settings/ProfilePreview.h"
#include "ui/theme/ColorSchemeCatalog.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoFieldRow.h"
#include "FaifoIcons.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "FaifoTokens.h"

#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QVBoxLayout>

namespace faifocode {
namespace {

faifo::Select* select(std::initializer_list<std::pair<QString, QVariant>> options,
                      QWidget* parent) {
    auto* box = new faifo::Select(parent);
    for (const auto& [label, value] : options)
        box->addItem(label, value);
    return box;
}

faifo::Select* pixels(const int minimum, const int maximum, QWidget* parent) {
    auto* box = new faifo::Select(parent);
    for (int size = minimum; size <= maximum; ++size)
        box->addItem(QStringLiteral("%1 px").arg(size), size);
    return box;
}

void selectValue(QComboBox* box, const QVariant& value, const QString& label) {
    int index = box->findData(value);
    if (index < 0) {
        box->addItem(label, value);
        index = box->count() - 1;
    }
    box->setCurrentIndex(index);
}

// Two controls side by side in one field row.
QWidget* pair(QWidget* first, QWidget* second, const int secondStretch) {
    auto* holder = new QWidget;
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(qRound(faifo::Appearance::instance().scaled(8)));
    row->addWidget(first, 1);
    row->addWidget(second, secondStretch);
    return holder;
}

} // namespace

ProfileForm::ProfileForm(QWidget* parent)
    : QWidget(parent), rows_(new QVBoxLayout(this)), preview_(new ProfilePreview(this)),
      name_(new faifo::TextField(this)),
      isDefault_(
          new faifo::Checkbox(QStringLiteral("Open new windows and tabs with this profile"), this)),
      family_(new faifo::Select(this)), size_(pixels(TerminalProfile::minimumFontSizePixels,
                                                     TerminalProfile::maximumFontSizePixels, this)),
      lineHeight_(pixels(TerminalProfile::minimumLineHeightPixels,
                         TerminalProfile::maximumLineHeightPixels, this)),
      scheme_(select({{QStringLiteral("Follow the app (light or dark)"), QString()}}, this)),
      colors_(new ProfileColors(this)),
      cursor_(new faifo::SegmentedControl(
          {QStringLiteral("Block"), QStringLiteral("Bar"), QStringLiteral("Underline")}, this)),
      blink_(new faifo::Checkbox(QStringLiteral("Blink"), this)),
      scrollback_(new faifo::Select(this)),
      restoreScrollback_(
          new faifo::Checkbox(QStringLiteral("Bring the text back with the window"), this)),
      command_(new faifo::TextField(this)),
      folder_(
          select({{QStringLiteral("Same as the current tab"), int(TerminalStartFolder::CurrentTab)},
                  {QStringLiteral("Home"), int(TerminalStartFolder::Home)},
                  {QStringLiteral("Another folder"), int(TerminalStartFolder::Custom)}},
                 this)),
      customFolder_(new faifo::TextField(this)), environment_(new faifo::TextArea(this)),
      onExit_(select({{QStringLiteral("Close the tab"), int(TerminalExitBehavior::Close)},
                      {QStringLiteral("Keep the tab open"), int(TerminalExitBehavior::Keep)},
                      {QStringLiteral("Keep the tab open if it failed"),
                       int(TerminalExitBehavior::KeepOnFailure)}},
                     this)) {
    const auto& appearance = faifo::Appearance::instance();
    const int inset = qRound(appearance.scaled(24));
    rows_->setContentsMargins(inset, inset, inset, inset);
    rows_->setSpacing(qRound(appearance.scaled(14)));
    rows_->addWidget(preview_);

    addRow(QStringLiteral("Name"), name_);
    addRow(QStringLiteral("Default"), isDefault_);

    addHeading(QStringLiteral("Text"));
    family_->addItem(QStringLiteral("App default (Porto Faifo Mono)"), QString());
    for (const QString& family : QFontDatabase::families())
        if (QFontDatabase::isFixedPitch(family) && !QFontDatabase::isPrivateFamily(family))
            family_->addItem(family, family);
    addRow(QStringLiteral("Font"), family_);
    size_->setAccessibleName(QStringLiteral("Font size"));
    lineHeight_->setAccessibleName(QStringLiteral("Line height"));
    addRow(QStringLiteral("Size and line height"), pair(size_, lineHeight_, 1));

    addHeading(QStringLiteral("Colors and cursor"));
    for (const ColorScheme& scheme : ColorSchemeCatalog().list())
        scheme_->addItem(scheme.name, scheme.id);
    addRow(QStringLiteral("Color scheme"), scheme_);
    addRow(QStringLiteral("Colors"), colors_);
    auto* cursorRow = new QWidget(this);
    auto* cursorLayout = new QHBoxLayout(cursorRow);
    cursorLayout->setContentsMargins(0, 0, 0, 0);
    cursorLayout->setSpacing(qRound(appearance.scaled(16)));
    cursorLayout->addWidget(cursor_);
    cursorLayout->addWidget(blink_);
    cursorLayout->addStretch(1);
    addRow(QStringLiteral("Cursor"), cursorRow);

    addHeading(QStringLiteral("Session"));
    for (const int lines : {1000, 5000, 10000, 20000, 50000})
        scrollback_->addItem(QStringLiteral("%1 lines").arg(QLocale().toString(lines)), lines);
    addRow(QStringLiteral("Scrollback"), scrollback_);
    restoreScrollback_->setObjectName(QStringLiteral("restoreScrollbackCheckbox"));
    addRow(QStringLiteral("Restore scrollback"), restoreScrollback_,
           QStringLiteral("When FaifoTerm reopens its windows. Turning it off deletes the text "
                          "saved for this profile."));
    command_->setPlaceholderText(QStringLiteral("Login shell"));
    addRow(QStringLiteral("Shell or command"), command_,
           QStringLiteral("Runs when a tab opens. A running tab uses it from the next restart."));
    addRow(QStringLiteral("Starting folder"), folder_);
    auto* browse = new faifo::IconButton(faifo::Icons::icon(QStringLiteral("folder-open")),
                                         QStringLiteral("Choose a folder"));
    customFolderRow_ = new faifo::FieldRow({}, pair(customFolder_, browse, 0), {}, this);
    customFolder_->setAccessibleName(QStringLiteral("Starting folder path"));
    rows_->addWidget(customFolderRow_);
    environment_->setMinimumLines(2);
    environment_->setMaximumLines(6);
    environment_->setPlaceholderText(QStringLiteral("NAME=value"));
    environmentRow_ =
        addRow(QStringLiteral("Environment"), environment_,
               QStringLiteral("One variable per line, added to the shell's environment."));
    addRow(QStringLiteral("When the shell exits"), onExit_);
    rows_->addStretch(1);

    for (QLineEdit* field : {static_cast<QLineEdit*>(name_), static_cast<QLineEdit*>(command_),
                             static_cast<QLineEdit*>(customFolder_)})
        connect(field, &QLineEdit::editingFinished, this, &ProfileForm::save);
    for (QComboBox* box : {family_, size_, lineHeight_, scheme_, scrollback_, folder_, onExit_})
        connect(box, &QComboBox::currentIndexChanged, this, &ProfileForm::save);
    connect(cursor_, &faifo::SegmentedControl::currentChanged, this, &ProfileForm::save);
    connect(blink_, &QAbstractButton::toggled, this, &ProfileForm::save);
    connect(restoreScrollback_, &QAbstractButton::toggled, this, &ProfileForm::save);
    connect(environment_, &faifo::TextArea::textChanged, this, &ProfileForm::save);
    connect(isDefault_, &QAbstractButton::toggled, this, [this](const bool on) {
        if (on && !showing_)
            TerminalProfileStore::shared().setDefault(id_);
    });
    connect(colors_, &ProfileColors::colorsChanged, this,
            [this](const QMap<QString, QString>& colors) {
                auto profile = TerminalProfileStore::shared().profile(id_);
                profile.colors = colors;
                TerminalProfileStore::shared().update(profile);
            });
    connect(browse, &QAbstractButton::clicked, this, [this] {
        const QString path =
            QFileDialog::getExistingDirectory(this, QStringLiteral("Starting folder"));
        if (path.isEmpty())
            return;
        customFolder_->setText(path);
        save();
    });
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            [this] { display(TerminalProfileStore::shared().profile(id_)); });
    connect(terminalSchemes(), &ThemeSchemeController::applied, this,
            [this] { colors_->setProfile(TerminalProfileStore::shared().profile(id_)); });
}

void ProfileForm::addHeading(const QString& text) {
    auto* heading = new QLabel(text, this);
    QFont font = heading->font();
    font.setPixelSize(qRound(faifo::Appearance::instance().scaled(faifo::Tokens::px(u"text-md"))));
    font.setWeight(QFont::Medium);
    heading->setFont(font);
    heading->setContentsMargins(0, qRound(faifo::Appearance::instance().scaled(10)), 0, 0);
    rows_->addWidget(heading);
}

faifo::FieldRow* ProfileForm::addRow(const QString& label, QWidget* control, const QString& help) {
    if (control->accessibleName().isEmpty())
        control->setAccessibleName(label);
    auto* row = new faifo::FieldRow(label, control, help, this);
    rows_->addWidget(row);
    return row;
}

void ProfileForm::fitWidth(const int width) { setStacked(width < sideBySideWidth_); }

int ProfileForm::measure() {
    setStacked(false);
    sideBySideWidth_ = rows_->totalMinimumSize().width();
    setStacked(true);
    return rows_->totalMinimumSize().width();
}

void ProfileForm::setStacked(const bool stacked) {
    for (auto* row : findChildren<faifo::FieldRow*>(Qt::FindDirectChildrenOnly)) {
        row->setStacked(stacked);
        // The layouts keep the sizes they measured before; measure() needs the new ones now.
        row->layout()->activate();
        row->updateGeometry();
    }
    rows_->invalidate();
}

void ProfileForm::setProfile(const QString& id) {
    id_ = id;
    const TerminalProfile& profile = TerminalProfileStore::shared().profile(id);
    showing_ = true;
    environment_->setText(profile.launch.environment.join(QLatin1Char('\n')));
    showing_ = false;
    display(profile);
}

void ProfileForm::display(const TerminalProfile& profile) {
    showing_ = true;
    preview_->setProfile(profile);
    if (name_->text() != profile.name)
        name_->setText(profile.name);
    const bool isDefault = TerminalProfileStore::shared().defaultId() == profile.id;
    isDefault_->setChecked(isDefault);
    isDefault_->setEnabled(!isDefault); // Another profile takes over; none is not a choice.
    selectValue(family_, profile.fontFamily, profile.fontFamily);
    selectValue(size_, profile.fontSizePixels, {});
    selectValue(lineHeight_, profile.lineHeightPixels, {});
    selectValue(scheme_, profile.colorSchemeId, profile.colorSchemeId);
    colors_->setProfile(profile);
    cursor_->setCurrentIndex(int(profile.cursorShape));
    blink_->setChecked(profile.cursorBlink);
    selectValue(scrollback_, profile.scrollbackLines,
                QStringLiteral("%1 lines").arg(QLocale().toString(profile.scrollbackLines)));
    restoreScrollback_->setChecked(profile.restoreScrollback);
    if (command_->text() != profile.launch.command)
        command_->setText(profile.launch.command);
    selectValue(folder_, int(profile.startFolder), {});
    if (customFolder_->text() != profile.customFolder)
        customFolder_->setText(profile.customFolder);
    customFolderRow_->setVisible(profile.startFolder == TerminalStartFolder::Custom);
    showProblems(profile);
    selectValue(onExit_, int(profile.exitBehavior), {});
    showing_ = false;
}

// The environment is not written back while it is edited: a line is saved once it is NAME=value,
// and the text stays as it was typed.
void ProfileForm::showProblems(const TerminalProfile& profile) {
    QString environment;
    const QStringList lines = environmentLines();
    for (const QString& line : lines) {
        if (!line.isEmpty() && !TerminalProfile::isEnvironmentEntry(line)) {
            environment =
                QStringLiteral("“%1” is not NAME=value, so it is not used.").arg(line.left(40));
            break;
        }
    }
    environmentRow_->setError(environment);
    customFolderRow_->setError(
        profile.startFolder == TerminalStartFolder::Custom && !profile.customFolder.isEmpty() &&
                profile.customFolderPath().isEmpty()
            ? QStringLiteral("This folder does not exist. Tabs start in the home folder.")
            : QString());
}

QStringList ProfileForm::environmentLines() const {
    QStringList lines = environment_->text().split(QLatin1Char('\n'));
    for (QString& line : lines)
        line = line.trimmed();
    return lines;
}

void ProfileForm::save() {
    // A removed profile's fields must not land in the default profile, which takes its place.
    if (showing_ || TerminalProfileStore::shared().indexOf(id_) < 0)
        return;
    auto profile = TerminalProfileStore::shared().profile(id_);
    if (const QString name = name_->text().simplified(); !name.isEmpty())
        profile.name = name;
    profile.fontFamily = family_->currentData().toString();
    profile.fontSizePixels = size_->currentData().toInt();
    profile.lineHeightPixels = qMax(profile.fontSizePixels, lineHeight_->currentData().toInt());
    profile.colorSchemeId = scheme_->currentData().toString();
    profile.cursorShape = TerminalCursorShape(cursor_->currentIndex());
    profile.cursorBlink = blink_->isChecked();
    profile.scrollbackLines = scrollback_->currentData().toInt();
    profile.restoreScrollback = restoreScrollback_->isChecked();
    profile.launch.command = command_->text().trimmed();
    profile.startFolder = TerminalStartFolder(folder_->currentData().toInt());
    profile.customFolder = customFolder_->text().trimmed();
    profile.launch.environment = environmentLines(); // The store keeps the valid ones.
    profile.exitBehavior = TerminalExitBehavior(onExit_->currentData().toInt());
    TerminalProfileStore::shared().update(profile);
    // Shows what was kept even when nothing changed, such as after clearing the name.
    display(TerminalProfileStore::shared().profile(id_));
}

} // namespace faifocode
