#pragma once

#include "app/SidebarSelection.h"
#include "app/WorkbenchHost.h"
#include "workspace/SidebarRepositoryList.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSize>

#include <optional>

class QMainWindow;

namespace faifocode {

// What belongs to one top-level window: its title, size, full screen, compact size, title band
// and window buttons. DesktopWindow uses it for the workbenches in its stack; a MainWindow
// built without a window uses one for itself.
class WindowFrame : public QObject, public WorkbenchHost {
    Q_OBJECT

  public:
    explicit WindowFrame(QMainWindow* window);

    // The title band and window buttons of the platform. Called once, after the window has its
    // central widget.
    void setupChrome();

    void show(QWidget* workbench) override;
    [[nodiscard]] bool isInFront(const QWidget* workbench) const override;
    void setTitle(const QWidget* workbench, const QString& title) override;
    void setModified(const QWidget* workbench, bool modified) override;
    void setFilePath(const QWidget* workbench, const QString& path) override;
    void setMachineId(const QWidget* workbench, const QString& machineId) override;
    void setMode(const QWidget* workbench, ActivityBar::Mode mode) override;
    void setRepositories(const QWidget* workbench,
                         const QList<SidebarRepository>& repositories) override;
    void setSelection(const QWidget* workbench, const SidebarSelection& selection) override;
    void close() override;
    void setCompact(const QWidget* workbench, bool compact) override;
    void setFullScreen(const QWidget* workbench, bool fullScreen) override;
    [[nodiscard]] bool isFullScreen() const override;
    [[nodiscard]] int width() const override;
    [[nodiscard]] int height() const override;
    [[nodiscard]] QWidget* dialogParent() const override;
    void ask(const QWidget* workbench, std::function<void()> question) override;
    [[nodiscard]] OneBandHeader* header() const override { return header_; }
    void startMove() override;
    void doubleClickBand() override;
    bool holdSidebar(QWidget* workbench, ActivityBar* sidebar) override;

    // The workbench in front changed: applies what it set while behind.
    void setFront(const QWidget* workbench);
    void forget(const QWidget* workbench);
    // Keeps a workbench's rows out of its section while something else fills it.
    void setRowsHeld(const QWidget* workbench, bool held);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

    QMainWindow* window_;

  private:
    struct Document {
        QString title;
        QString filePath;
        bool modified{false};
    };

    // What a workbench shows in the sidebar.
    struct Sidebar {
        QPointer<ActivityBar> bar;
        QString machineId;
        std::optional<ActivityBar::Mode> mode;
        std::optional<QList<SidebarRepository>> repositories;
        SidebarSelection selection;
        bool held{false};
    };

    void apply(const Document& document);
    void applyMode(const QWidget* workbench);
    void applyRows(const QWidget* workbench);
    void answer();

    const QWidget* front_{nullptr};
    QHash<const QWidget*, Document> documents_;
    QHash<const QWidget*, Sidebar> sidebars_;
    OneBandHeader* header_{nullptr};
    QHash<const QWidget*, QList<std::function<void()>>> waiting_;
    bool maximizedBeforeFullScreen_{false};
    bool compact_{false};
    QByteArray normalGeometry_;
    QSize normalMinimum_;
    QSize normalSize_;
};

} // namespace faifocode
