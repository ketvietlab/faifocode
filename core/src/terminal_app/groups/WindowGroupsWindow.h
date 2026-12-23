#pragma once

#include <QWidget>

namespace faifo {
class Dialog;
}

namespace faifocode {

class WindowGroupStore;

// Window > Edit Window Groups… (#612): rename and delete the groups, and choose the one that opens
// when the app starts. One window serves every terminal window.
class WindowGroupsWindow final : public QWidget {
    Q_OBJECT

  public:
    static WindowGroupsWindow* showWindow(WindowGroupStore& groups);
    explicit WindowGroupsWindow(WindowGroupStore& groups, QWidget* parent = nullptr);

    void startRename(const QString& id);
    faifo::Dialog* confirmRemoval(const QString& id);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void build();
    QWidget* createRow(const QString& id, const QString& name, const QString& contents);
    QWidget* createEditor(const QString& id, const QString& name);
    void stopRename();
    void report(const QString& problem);

    WindowGroupStore& groups_;
    QWidget* content_ = nullptr;
    QString renaming_;
};

} // namespace faifocode
