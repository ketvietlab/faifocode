#pragma once

#include <QObject>

#include <memory>

namespace faifocode::daemon {

// Reports that the machine's route to the internet may have changed: another primary interface,
// router or address. macOS reports it. Other systems do not, and there the relay socket's own
// ping is what notices.
class NetworkWatch final : public QObject {
    Q_OBJECT

  public:
    explicit NetworkWatch(QObject* parent = nullptr);
    ~NetworkWatch() override;

    // The system accepted the registration.
    [[nodiscard]] bool subscribed() const;

  signals:
    void changed();

  private:
    struct System;
    std::unique_ptr<System> system_;
};

} // namespace faifocode::daemon
