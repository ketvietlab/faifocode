#pragma once
#include "app/theme/SchemeLibrary.h"
#include <QWidget>

class QVBoxLayout;
namespace faifo {
class Banner;
class Button;
class TextField;
} // namespace faifo
namespace faifocode {
class ThemeManager;
// Catalog management is independent of the host's committed/preview theme state.
class SchemeLibraryPanel final : public QWidget {
    Q_OBJECT
  public:
    explicit SchemeLibraryPanel(QString directory = {}, QWidget* parent = nullptr,
                                ThemeManager* theme = nullptr);
    [[nodiscard]] QString selectedId() const { return selectedId_; }
    void reload();
    // Parses and opens review; useful for drag/drop and the native file chooser alike.
    void inspectFile(const QString& path);
  signals:
    void schemeActivated(const QString& id);
    void previewRequested(const faifocode::ColorScheme& scheme);
    void previewFinished();
    void schemeRemoved(const QString& id);
    void catalogChanged();

  private:
    void rebuildRows();
    void syncSelection();
    void rebuildPreferences();
    bool selectScheme(const QString& id);
    bool prepareRemoval(const ColorScheme& scheme);
    void chooseImport();
    void reviewCandidates(const QList<SchemeImportCandidate>& candidates);
    void chooseVariants(const SchemeImportBatch& batch);
    void duplicateSelected();
    void exportSelected();
    void deleteSelected();
    void showError(const QString& message);
    SchemeLibrary library_;
    ThemeManager* theme_;
    QWidget* preferences_{nullptr};
    QList<ColorScheme> schemes_;
    QString selectedId_;
    faifo::TextField* search_;
    QWidget* rows_;
    QVBoxLayout* rowLayout_;
    faifo::Banner* notice_;
    faifo::Button* export_;
    faifo::Button* duplicate_;
    faifo::Button* remove_;
    quint64 inspectionGeneration_{0};
};
} // namespace faifocode
