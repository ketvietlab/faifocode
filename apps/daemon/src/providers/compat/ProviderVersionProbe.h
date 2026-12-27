#pragma once

#include "providers/compat/ProviderCompatibility.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>
#include <optional>

class QProcess;
class QProcessEnvironment;
class QTimer;

namespace faifocode::daemon::compat {

// Runs `<cli> --version` without blocking the daemon and evaluates it against the manifest.
// Results are cached per executable fingerprint (path, size, modification time), so every
// provider launch re-checks cheaply and a CLI update on disk is noticed at the next launch.
class ProviderVersionProbe final : public QObject {
    Q_OBJECT

  public:
    using Callback = std::function<void(const Runtime&)>;
    struct Invocation final {
        QString program;
        QStringList arguments;
        QString
            nativeArguments{}; // Windows cmd.exe command line; see QProcess::setNativeArguments.
        // Added to the daemon's own environment for this CLI.
        void (*prepare)(QProcessEnvironment&){nullptr};
        // Why this CLI cannot be launched at all; nothing is started when set.
        QString error{};
    };
    using InvocationBuilder = std::function<Invocation(const QString& executable)>;

    static constexpr int timeoutMs = 5000;

    explicit ProviderVersionProbe(Policy policy, InvocationBuilder invocation = {},
                                  QObject* parent = nullptr);
    ~ProviderVersionProbe() override;

    // Sees the first output line of every probe that ran, before it is evaluated.
    using OutputObserver = void (*)(const QString& executable, const QString& line);
    void setOutputObserver(OutputObserver observer) { observer_ = observer; }

    // Calls back synchronously when a cached result still matches the executable on disk.
    void check(const QString& executable, Callback callback);
    [[nodiscard]] std::optional<Runtime> cached(const QString& executable) const;
    [[nodiscard]] const Policy& policy() const noexcept { return policy_; }

    // The executable generation on disk: a symlink resolves to its target, so switching an
    // installer's "current" link to a new release changes the fingerprint.
    struct Fingerprint final {
        QString path;
        qint64 size{-1};
        QDateTime modified;
        bool operator==(const Fingerprint&) const = default;
    };
    [[nodiscard]] static Fingerprint fingerprintOf(const QString& executable);

  private:
    [[nodiscard]] Runtime unstartable(const QString& executable, const QString& message,
                                      bool brokenFile = false) const;
    // `startError` is why the process could not be started at all.
    void finish(const QString& output, const QString& startError = {});

    Policy policy_;
    InvocationBuilder invocation_;
    OutputObserver observer_{nullptr};
    QProcess* process_{nullptr};
    QTimer* timeout_{nullptr};
    QString probing_;
    Fingerprint probingFingerprint_;
    QList<Callback> waiters_;
    std::optional<Fingerprint> cachedFingerprint_;
    Runtime cachedRuntime_;
};

} // namespace faifocode::daemon::compat
