#pragma once

#include <QList>
#include <QObject>

class QWidget;

namespace faifocode {

// Tells whether a kit dialog is open inside `window`. Its backdrop covers the top band, and the
// window buttons, which stack above it, dim themselves to match.
class ShownDialogs final : public QObject {
    Q_OBJECT

  public:
    ShownDialogs(QWidget* window, QObject* parent);

  signals:
    void changed(bool any);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void report();

    QWidget* window_;
    // Looked up here because the window's child tree cannot be searched while the window is
    // deleting it, which is when a screen deletes its dialog.
    QList<QWidget*> dialogs_;
};

} // namespace faifocode
