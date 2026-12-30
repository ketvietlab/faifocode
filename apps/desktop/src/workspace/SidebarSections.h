// The sidebar's sections (specs/003): for each machine a heading and its repository list, in
// the order given, and the row that opens Connections. It never asks a backend; every signal
// about a row or a heading carries the machine id.
#pragma once

#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSection.h"

#include <QHash>
#include <QVector>
#include <QWidget>

class QAbstractButton;
class QLabel;
class QVBoxLayout;

namespace faifocode {

class SidebarMachineHeader;

class SidebarSections final : public QWidget {
    Q_OBJECT
  public:
    // Starts with this computer's section.
    explicit SidebarSections(QWidget* parent = nullptr);

    // The sections in order. A section keeps its list and rows while its id stays.
    void setSections(const QVector<SidebarSection>& sections);
    [[nodiscard]] QVector<SidebarSection> sections() const;
    void setRepositories(const QString& machineId, const QVector<SidebarRepository>& repositories);
    // The machine has a new id and is the same one: its list and settings move with it.
    void changeMachineId(const QString& from, const QString& to);
    // The machine is gone, and its settings with it.
    void removeMachine(const QString& machineId);
    // The name a machine's heading shows; its id while it has no section.
    [[nodiscard]] QString machineName(const QString& machineId) const;
    void setFilterText(const QString& text);
    void applyZoom(int zoomPercent);

    // The list of a machine; null when it has no section.
    [[nodiscard]] SidebarRepositoryList* list(const QString& machineId) const;
    // The first section's list: this computer's, or the one machine a window shows.
    [[nodiscard]] SidebarRepositoryList* primaryList() const;
    [[nodiscard]] SidebarMachineHeader* header(const QString& machineId) const;

  signals:
    // A list was made for a machine, so that its owner can connect to it.
    void listAdded(faifocode::SidebarRepositoryList* list);
    void connectionsRequested();
    void addRepositoryRequested(const QString& machineId);
    void connectRequested(const QString& machineId);
    void updateRequested(const QString& machineId);
    void showWindowRequested(const QString& machineId);
    void connectionDetailsRequested(const QString& machineId);
    void disconnectRequested(const QString& machineId);

  private:
    struct Entry {
        SidebarSection section;
        QWidget* box{nullptr};
        SidebarMachineHeader* header{nullptr};
        QLabel* empty{nullptr};
        SidebarRepositoryList* list{nullptr};
        QVector<SidebarRepository> repositories;
        bool folded{false};
        // Its list has been read: only then can it be said to be empty.
        bool listed{false};
    };
    Entry* entry(const QString& machineId);
    [[nodiscard]] const Entry* entry(const QString& machineId) const;
    Entry createEntry(const SidebarSection& section);
    void feed(Entry& entry);
    void present();
    void orderFocusChain();

    QVector<Entry> entries_;
    QVBoxLayout* layout_;
    QLabel* filterEmpty_;
    QAbstractButton* connectRow_;
    QString filterText_;
    int zoomPercent_{100};
};

} // namespace faifocode
