#pragma once

#include "editor/EditorSettings.h"
#include "git/GitTypes.h"
#include "ui/Theme.h"

#include <QWidget>
#include <memory>

class QLabel;
class QTableView;
class QScrollBar;
class QAbstractButton;

namespace faifocode {

class EditorWidget;
class GitDiffModel;
class MarkdownModeController;
class GitRevisionContent;

class GitDiffView final : public QWidget {
    Q_OBJECT

  public:
    explicit GitDiffView(QWidget* parent = nullptr);

    [[nodiscard]] QString filePath() const;
    [[nodiscard]] GitDiffMode mode() const noexcept;
    void setRemoteFile(bool remote);
    void setDiff(const QString& filePath, GitDiffMode mode, const QString& diff,
                 const ThemePalette& palette);
    void applyEditorSettings(const EditorSettings& settings);
    void applyTheme(const ThemePalette& palette);
    void applyColorScheme(const ColorScheme& scheme);

  signals:
    void openFileRequested(const QString& path);
    void refreshRequested(const QString& path, faifocode::GitDiffMode mode);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void updateHeader();
    void updateCodeColumnWidth();
    MarkdownModeController* markdownModes_{nullptr};
    GitRevisionContent* revisionContent_{nullptr};
    QString revisionText_;

    void updateSpans();
    void updateContextButton();
    void updateLineNumberColumns();

    GitDiffModel* model_{nullptr};
    QTableView* table_{nullptr};
    EditorWidget* syntaxEngine_{nullptr};
    QLabel* fileLabel_{nullptr};
    QLabel* pathLabel_{nullptr};
    QLabel* scopeLabel_{nullptr};
    QLabel* statsLabel_{nullptr};
    QAbstractButton* openButton_{nullptr};
    QAbstractButton* contextButton_{nullptr};
    // Scrolls the code column sideways; the line numbers stay put.
    QScrollBar* codeScroll_{nullptr};
    QString filePath_;
    QString rawDiff_;
    ThemePalette palette_;
    std::shared_ptr<const ColorScheme> scheme_;
    GitDiffMode mode_{GitDiffMode::Combined};
    bool hideUnchangedRows_{true};
    bool remoteFile_{false};
};

} // namespace faifocode
