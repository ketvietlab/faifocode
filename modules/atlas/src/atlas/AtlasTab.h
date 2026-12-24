#pragma once
#include "atlas/AtlasProcess.h"
#include "atlas/AtlasThumbnailCache.h"
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <memory>

class QListWidget;
class QLineEdit;
class QLabel;
class QPalette;
class QProcess;
class QAbstractButton;
class QStackedWidget;
class QWebView;

namespace faifo {
class Banner;
}

namespace faifocode {
class MachineAtlasCopy;

class AtlasTab final : public QWidget {
    Q_OBJECT
  public:
    explicit AtlasTab(AtlasIndex* index, QWidget* parent = nullptr);
    ~AtlasTab() override;
    QString atlasPath() const { return atlas_.path; }
    QString atlasId() const { return atlas_.path.isEmpty() ? QString{} : atlas_.atlasId(); }
    // The folder the preview shows: the bundle's, or that of its copy for one on a machine.
    QString servedDirectory() const;
    // Off when the owner reloads the preview itself; otherwise a machine's Atlas reloads here.
    void setReloadsCopy(bool reloads) { reloadsCopy_ = reloads; }
    QString preferredFlowId() const { return preferredFlowId_; }
    bool isDeferred() const { return deferred_; }
    void openAtlas(const AtlasDescriptor& atlas);
    void refreshPreview();
    void applyPalette(const QPalette& palette, int zoomPercent = 100);
    void setActive(bool active);
    void defer();
    void setDeferInterval(int milliseconds) { idle_.setInterval(milliseconds); }
  signals:
    void atlasRequested(const AtlasDescriptor& atlas);
    void creationRequested();
    void titleChanged(const QString& title);
    void loaded();
    void flowContextChanged(const QString& atlasId, const QString& flowId,
                            const QString& flowTitle);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void populate();
    void launch();
    void retry();
    void useCopyOf(const AtlasDescriptor& atlas);
    void copyChanged();
    void showCopyProgress();
    void updateCopyNotice();
    void updateMachineLibrary(bool hasAtlases);
    void installKetAtlas();
    void handleIndexChanged();
    void ensureVisibleThumbnails();
    void probeFlowContext();
    void returnToLibrary();
    void releaseBrowser();
    void showError(const QString& error);
    void showMissingCli();
    AtlasIndex* index_;
    AtlasDescriptor atlas_;
    AtlasProcess process_;
    QTimer idle_;
    QTimer restoreTimer_;
    QLineEdit* search_;
    QListWidget* grid_;
    QLabel* count_;
    QLabel* scope_;
    QLabel* empty_;
    QLabel* status_;
    QLabel* installCommand_;
    QLabel* lastValidNotice_;
    faifo::Banner* copyNotice_;
    QAbstractButton* refreshLibrary_{nullptr};
    QAbstractButton* retry_;
    QAbstractButton* locate_;
    QAbstractButton* install_;
    QAbstractButton* chooseAnother_;
    QStackedWidget* pages_;
    QWidget* picker_;
    QWidget* messagePage_;
    QWidget* browserContainer_{nullptr};
    QWebView* browser_{nullptr};
    QProcess* installer_{nullptr};
    QByteArray installOutput_;
    QString savedQuery_;
    QVariantMap savedState_;
    AtlasThumbnailCache thumbnails_;
    QTimer flowProbe_;
    QTimer missingBundle_;
    QString preferredFlowId_;
    // Set while the Atlas shown is on a machine; the viewer serves this copy.
    std::shared_ptr<MachineAtlasCopy> copy_;
    QTimer copyReload_;
    bool waitingForCopy_{false};
    bool reloadsCopy_{true};
    bool deferred_{false};
    bool active_{true};
    bool applyingStyle_{false};
};
} // namespace faifocode
