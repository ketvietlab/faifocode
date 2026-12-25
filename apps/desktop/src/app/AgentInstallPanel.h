#pragma once

#include <QFrame>
#include <QVariantMap>

class QAbstractButton;
class QLabel;

namespace faifocode {

// The self-install card of an agent in Settings → Providers (mockups/qt AgentInstallCard with
// inSettings). It renders an install_guide card. FaifoCode types a command into a terminal and
// never presses Return.
class AgentInstallPanel final : public QFrame {
    Q_OBJECT

  public:
    explicit AgentInstallPanel(const QVariantMap& card, QWidget* parent = nullptr);

    [[nodiscard]] QString phase() const { return card_.value(QStringLiteral("phase")).toString(); }
    // While the daemon checks again.
    void setChecking(bool checking);

  signals:
    void typeRequested(const QString& provider, const QString& command);
    void checkRequested(const QString& provider);
    void dismissRequested(const QString& provider);
    void linkRequested(const QString& url);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void applyColors();

    QVariantMap card_;
    QAbstractButton* check_{nullptr};
    QLabel* note_{nullptr};
};

} // namespace faifocode
