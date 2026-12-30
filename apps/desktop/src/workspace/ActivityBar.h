#pragma once

#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"

#include <QByteArray>
#include <QPointer>
#include <QStringList>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

namespace faifocode {
class BrandLockup;
class TitleBand;
} // namespace faifocode
class QAbstractButton;
class QComboBox;
class QLabel;
class QMenu;
class QResizeEvent;
class QScrollArea;
class QToolButton;
namespace faifo {
class Avatar;
class NavItem;
class UpdatePill;
class Banner;
} // namespace faifo

namespace faifocode {

class AttentionBell;
class ConnectionsButton;
class SidebarFilterField;

class ActivityBar final : public QWidget {
    Q_OBJECT

  public:
    enum class Mode { Explorer, Search, SourceControl, AgentWorkspace, Atlas, Remote, Settings };
    Q_ENUM(Mode)

    // Medium logical pixels; the shown width follows interface zoom, as in the mock.
    static constexpr int kWidth = 180;
    static constexpr int kMinWidth = 180;
    static constexpr int kMaxWidth = 360;
    // Below this window width, in points, the sidebar gives up 15% to the content (the mock's
    // 1600 pt breakpoint): 240 becomes 204.
    static constexpr int kWideWindow = 1600;
    static constexpr qreal kNarrowFactor = 0.85;

    explicit ActivityBar(QWidget* parent = nullptr);

    void setMode(Mode mode);
    void focusRepositoryFilter();
    // Shows where a conversation, by its daemon session id, or a team where `sessionId` is empty,
    // is listed: what is folded or filtered away above it opens, and the sidebar scrolls to it.
    // `machineId` names the section it is in; this computer's, or the only one, without it.
    void reveal(const QString& teamId, const QString& sessionId, const QString& machineId = {});
    void setSidebarWidth(int width);
    // Unscaled (Medium) width, persisted as `sidebar/width`.
    [[nodiscard]] int sidebarWidth() const noexcept { return sidebarWidth_; }
    // The least saved width the sidebar can show as it is now: the top band, the lockup and the
    // machine picker need that much, so a narrower one is shown at this and not dragged to.
    [[nodiscard]] int narrowestSidebarWidth() const;
    // The share of the persisted width shown at this window width: 1, or kNarrowFactor below
    // kWideWindow.
    [[nodiscard]] qreal widthFactor() const noexcept { return narrow_ ? kNarrowFactor : 1.0; }
    void setRepositories(const QVector<SidebarRepository>& repositories);
    // Everything that waits for the user, on every machine; the bell shows no number at zero.
    void setAttention(int total);
    // The Attention page is open: the bell is lit, and the Connections button is not.
    void setAttentionShown(bool shown);
    [[nodiscard]] SidebarRepositoryList* repositoryList() const { return sections_->primaryList(); }
    // A heading and a list for each machine. Rows come by machine id.
    [[nodiscard]] SidebarSections* sections() const { return sections_; }
    // The top band, which holds the sidebar toggle and the Attention bell.
    [[nodiscard]] TitleBand* titleBand() const { return titleBand_; }
    void setMachines(const QStringList& machineIds, const QStringList& names,
                     const QString& selectedId);
    // The name the picker shows for a machine; its id while it lists none.
    [[nodiscard]] QString machineName(const QString& machineId) const;
    // Shows `machineId` in the picker without asking for it (machineRequested is not emitted).
    void showMachine(const QString& machineId);
    // A remote machine is picked: no Add repository, and a notice while it lists none.
    void setRemoteMachineSelected(bool selected);
    // ADR 0144: a machine window adds repositories on its machine, so it keeps Add repository.
    void setAddsOnMachine(bool adds);
    // Shows the "Update ready" reminder above the identity button; empty hides it.
    void setStorageStatus(const QVariantMap& result);
    // Where an install the application runs itself stands; Offered for everything before it.
    enum class UpdateState { Offered, Installing, Waiting, Failed, Cancelled };
    // `downloaded` reads "Restart to install"; otherwise the update still needs a review. The
    // other states say what happened instead, with `reason` as the tooltip.
    void setPendingUpdate(const QString& version, bool downloaded = false,
                          UpdateState state = UpdateState::Offered, const QString& reason = {});
    // The signed-in account from remote.status (ADR 0109); empty shows the product name.
    void setAccount(const QString& name);
    // The keys the user menu shows next to Settings.
    void setSettingsShortcut(const QKeySequence& keys);
    // Lays the sidebar out at the interface zoom. Colours come from faifo::Tokens and follow
    // faifo::Appearance's theme on their own.
    void applyZoom(int zoomPercent = 100);
    [[nodiscard]] Mode mode() const noexcept;

  signals:
    void modeRequested(faifocode::ActivityBar::Mode mode);
    // The lit Connections button was clicked: back to what Connections was opened over.
    void connectionsCloseRequested();
    void repositoryRequested(const QString& machineId);
    void attentionRequested();
    void machineRequested(const QString& machineId);
    void repositoryActivationRequested(const QString& path, const QString& machineId);
    void newConversationRequested(const QString& repositoryPath, const QString& machineId);
    void conversationRenameRequested(const QString& worktreePath, const QString& conversationId,
                                     const QString& machineId);
    void conversationRequested(const QString& worktreePath, const QString& conversationId,
                               const QString& machineId);
    void conversationContextMenuRequested(const QString& worktreePath,
                                          const QString& conversationId, const QString& machineId);
    void settingsRequested();
    void settingsSectionRequested(const QString& id);
    void identityRequested();
    void updatesRequested();
    // The shown width, after a drag or an interface zoom change.
    void sidebarWidthChanged(int width);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void scrollToRevealed();
    void refreshMachineNotice();
    // The picker shows while it offers a choice; otherwise this computer's heading is there.
    void refreshMachineRow();
    void connectList(SidebarRepositoryList* list);
    void syncShownWidth();
    // Shows the persisted width at the zoom and window width, never so narrow that the bell
    // runs under the sidebar toggle.
    void refreshWidth();
    // Lights the bell or the Connections button, whichever shows what is on screen.
    void refreshDestination();
    void refreshIdentityText();
    // Fonts, text colours and icons from faifo::Tokens at the current theme and zoom.
    void refreshAppearance();
    void refreshIcons();

    SidebarFilterField* repositoryFilter_{nullptr};
    QScrollArea* contextScroll_{nullptr};
    AttentionBell* attentionBell_{nullptr};
    BrandLockup* brandLockup_{nullptr};
    TitleBand* titleBand_{nullptr};
    ConnectionsButton* connectionsButton_{nullptr};
    QWidget* storageNotice_{nullptr};
    faifo::Banner* storageBanner_{nullptr};
    SidebarSections* sections_{nullptr};
    QWidget* machineRow_{nullptr};
    // The list whose reveal is being scrolled to.
    QPointer<SidebarRepositoryList> revealing_;
    QComboBox* machineSelect_{nullptr};
    QAbstractButton* repositoryAction_{nullptr};
    QLabel* machineNotice_{nullptr};
    bool remoteMachineSelected_{false};
    bool addsOnMachine_{false};
    int repositoryCount_{0};
    faifo::UpdatePill* updateReadyButton_{nullptr};
    QToolButton* identityButton_{nullptr};
    faifo::Avatar* identityAvatar_{nullptr};
    QLabel* identityName_{nullptr};
    QLabel* identitySubtitle_{nullptr};
    QString accountName_;
    QMenu* userMenu_{nullptr};
    QWidget* resizeHandle_{nullptr};
    int sidebarWidth_{kWidth};
    // The shown width, in pixels, below which the content would be cut.
    int floorWidth_{0};
    int shownWidth_{0};
    bool narrow_{false};
    int zoomPercent_{100};
    Mode mode_{Mode::Explorer};
    bool attentionShown_{false};
};

} // namespace faifocode
