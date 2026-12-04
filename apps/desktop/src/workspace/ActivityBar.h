#pragma once

#include "workspace/SidebarRepositoryList.h"

#include <QByteArray>
#include <QStringList>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

class QButtonGroup;
namespace ketplus {
class BrandLockup;
class TitleBand;
} // namespace ketplus
class QComboBox;
class QLabel;
class QMenu;
class QResizeEvent;
class QToolButton;
namespace faifo {
class NavItem;
class UpdatePill;
class Banner;
} // namespace faifo

namespace ketplus {

class SidebarFilterField;

struct ThemePalette;

class ActivityBar final : public QWidget {
    Q_OBJECT

  public:
    enum class Mode { Explorer, Search, SourceControl, AgentWorkspace, Atlas, Remote, Settings };
    Q_ENUM(Mode)

    // Medium logical pixels; the shown width follows interface zoom, as in the mock.
    static constexpr int kWidth = 240;
    static constexpr int kMinWidth = 180;
    static constexpr int kMaxWidth = 360;

    explicit ActivityBar(QWidget* parent = nullptr);

    void setMode(Mode mode);
    void focusRepositoryFilter();
    void setSidebarWidth(int width);
    // Unscaled (Medium) width, persisted as `sidebar/width`.
    [[nodiscard]] int sidebarWidth() const noexcept { return sidebarWidth_; }
    void setSourceControlAvailable(bool available);
    void setSourceControlCount(int count);
    void setRepositories(const QVector<SidebarRepository>& repositories);
    [[nodiscard]] SidebarRepositoryList* repositoryList() const { return repositoryList_; }
    // The top band, which holds the sidebar toggle.
    [[nodiscard]] TitleBand* titleBand() const { return titleBand_; }
    void setMachines(const QStringList& machineIds, const QStringList& names,
                     const QString& selectedId);
    // A remote machine is picked: no Add repository, and a notice while it lists none.
    void setRemoteMachineSelected(bool selected);
    // Shows the "Update ready" reminder above the identity button; empty hides it.
    void setStorageStatus(const QVariantMap& result);
    // `downloaded` reads "Restart to install"; otherwise the update still needs a review.
    void setPendingUpdate(const QString& version, bool downloaded = false);
    // The signed-in account from remote.status (ADR 0109); empty shows the product name.
    void setAccount(const QString& name);
    void applyPalette(const ThemePalette& palette, int zoomPercent = 100);
    [[nodiscard]] Mode mode() const noexcept;

  signals:
    void modeRequested(ketplus::ActivityBar::Mode mode);
    void repositoryRequested();
    void machineRequested(const QString& machineId);
    void repositoryActivationRequested(const QString& path);
    void newConversationRequested(const QString& repositoryPath);
    void conversationRenameRequested(const QString& worktreePath, const QString& conversationId);
    void conversationRequested(const QString& worktreePath, const QString& conversationId);
    void conversationContextMenuRequested(const QString& worktreePath,
                                          const QString& conversationId);
    void settingsRequested();
    void settingsSectionRequested(const QString& id);
    void identityRequested();
    void updatesRequested();
    // The shown width, after a drag or an interface zoom change.
    void sidebarWidthChanged(int width);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void refreshMachineNotice();
    void syncShownWidth();
    void refreshIdentityText();
    faifo::NavItem* addModeButton(const QByteArray& svgBody, const QString& label, Mode mode);
    void refreshIcons();

    QButtonGroup* group_{nullptr};
    SidebarFilterField* repositoryFilter_{nullptr};
    BrandLockup* brandLockup_{nullptr};
    TitleBand* titleBand_{nullptr};
    faifo::NavItem* explorerButton_{nullptr};
    faifo::NavItem* sourceControlButton_{nullptr};
    faifo::NavItem* agentButton_{nullptr};
    faifo::NavItem* remoteButton_{nullptr};
    QWidget* storageNotice_{nullptr};
    faifo::Banner* storageBanner_{nullptr};
    SidebarRepositoryList* repositoryList_{nullptr};
    QComboBox* machineSelect_{nullptr};
    QToolButton* repositoryAction_{nullptr};
    QLabel* machineNotice_{nullptr};
    bool remoteMachineSelected_{false};
    int repositoryCount_{0};
    faifo::UpdatePill* updateReadyButton_{nullptr};
    QToolButton* identityButton_{nullptr};
    QLabel* identityAvatar_{nullptr};
    QLabel* identityName_{nullptr};
    QLabel* identitySubtitle_{nullptr};
    QString accountName_;
    QMenu* userMenu_{nullptr};
    QWidget* resizeHandle_{nullptr};
    int sidebarWidth_{kWidth};
    int shownWidth_{0};
    QString iconMainColor_;
    QString iconMutedColor_;
    QString iconDisabledColor_;
    QString iconAccentColor_;
    QString iconPositiveColor_;
    QString iconWarningColor_;
    QString iconDangerColor_;
    Mode mode_{Mode::Explorer};
};

} // namespace ketplus
