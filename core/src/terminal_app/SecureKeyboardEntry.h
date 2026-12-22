#pragma once

#include <QObject>

#include <functional>
#include <optional>

namespace faifocode {

// The system's secure event input calls. macOS counts them: every successful enable needs
// exactly one successful disable, or the whole session stays in secure input. Each function
// returns whether the system accepted the call.
struct SecureEventInput final {
    std::function<bool()> enable;
    std::function<bool()> disable;

    // Empty where the platform has no such call (everything but macOS).
    [[nodiscard]] static std::optional<SecureEventInput> forThisSystem();
};

// Secure Keyboard Entry for the standalone FaifoTerm: the remembered choice, and the one place
// that turns secure event input on and off. It holds secure input only while the choice is on
// and a terminal window is active, and never holds it twice.
class SecureKeyboardEntry final : public QObject {
    Q_OBJECT

  public:
    explicit SecureKeyboardEntry(SecureEventInput system, QObject* parent = nullptr);
    ~SecureKeyboardEntry() override;

    // The user's choice, saved under terminal/secureKeyboardEntry.
    [[nodiscard]] bool isOn() const { return on_; }
    void setOn(bool on);

    // The choice is on but the system refused; the next activation tries again.
    [[nodiscard]] bool hasFailed() const { return failed_; }

    void setTerminalActive(bool active);

    // Looks again whether a visible TerminalWindow is the active window of the active
    // application. Windows call it when they show or hide, which need not move the focus.
    void refreshTerminalActive();

    // Releases secure input for good. Later activations do not take it again.
    void shutDown();

  signals:
    // isOn() or hasFailed() changed.
    void changed();

  private:
    void update();

    SecureEventInput system_;
    bool on_{false};
    bool terminalActive_{false};
    bool held_{false};
    bool failed_{false};
    bool shutDown_{false};
};

// Refreshes `entry` when the application or its focused window changes, and shuts it down when
// the application quits.
void followTerminalWindows(SecureKeyboardEntry& entry);

} // namespace faifocode
