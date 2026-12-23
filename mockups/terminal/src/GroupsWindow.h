// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>

namespace faifo {
class Dialog;
}

// Window > Edit Window Groups… (#612): rename and delete the groups, and choose the one that opens
// when the app starts. One window serves every terminal window.
class GroupsWindow final : public QWidget {
    Q_OBJECT

  public:
    static GroupsWindow* showWindow();
    explicit GroupsWindow(QWidget* parent = nullptr);

    void startRename(const QString& id);
    faifo::Dialog* confirmRemoval(const QString& id);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void build();
    QWidget* createRow(const QString& id, const QString& name, const QString& contents);
    QWidget* createEditor(const QString& id, const QString& name);
    void stopRename();

    QWidget* content_ = nullptr;
    QString renaming_;
};
