#pragma once

#include <QObject>
#include <QString>

#include <functional>

namespace faifocode {

// Finder and the Dock open documents through QFileOpenEvent instead of the command line:
// double-clicking a file FaifoText handles, dropping one on its icon, or "Open With". Installed
// on the application, it passes each local path to the handler and consumes the event.
class FileOpenFilter : public QObject {
    Q_OBJECT

  public:
    using Handler = std::function<void(const QString& path)>;

    explicit FileOpenFilter(Handler handler, QObject* parent = nullptr);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    Handler handler_;
};

} // namespace faifocode
