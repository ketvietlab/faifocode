// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QList>
#include <QListWidget>
#include <QString>

struct MockProcess final {
    qint64 pid = 0;
    QString name;
    bool foreground = false;
};

// The processes on the tab's tty: name, foreground mark and pid, as kit navigation rows.
class InspectorProcessList final : public QListWidget {
    Q_OBJECT

  public:
    explicit InspectorProcessList(QWidget* parent = nullptr);
    // Keeps the selected process while it is still listed.
    void setProcesses(const QList<MockProcess>& processes);
    [[nodiscard]] MockProcess selected() const;
};
