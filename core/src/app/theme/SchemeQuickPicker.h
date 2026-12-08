#pragma once
#include "ui/theme/ColorSchemeCatalog.h"
#include "ui/theme/ThemeSelection.h"
#include <QObject>
#include <QPointer>
class QWidget;
namespace faifo {
class CommandPalette;
}
namespace faifocode {
class ThemeManager;
class SchemeQuickPicker final : public QObject {
    Q_OBJECT
  public:
    SchemeQuickPicker(ThemeManager& theme, QWidget* anchor, QString directory = {});
    ~SchemeQuickPicker() override;
    void open();
    [[nodiscard]] faifo::CommandPalette* palette() const;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void filter(const QString& query);
    void previewHighlighted();
    void activate(const QString& id);
    QPointer<ThemeManager> theme_;
    // A frameless popup window over the anchor's window that holds the palette (see the .cpp).
    QPointer<QWidget> host_;
    QPointer<faifo::CommandPalette> palette_;
    QList<ColorScheme> schemes_;
    QStringList filteredIds_;
    ThemeSelection initial_;
    bool committed_{false};
};
// Shared menu/command entry point for Lite and Pro.
void showColorSchemePicker(ThemeManager& theme, QWidget* anchor);
} // namespace faifocode
