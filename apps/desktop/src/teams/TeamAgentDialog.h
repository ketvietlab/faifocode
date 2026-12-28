#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVariantList>
#include <QWidget>
#include <functional>
#include <optional>

namespace faifo {
class Dialog;
class FieldRow;
class Select;
} // namespace faifo
class QLabel;

namespace faifocode {

// The agent a team member runs: a provider, a model of it and an effort (#465).
struct TeamAgent final {
    QString provider;
    QString model;
    QString effort;

    [[nodiscard]] bool isEmpty() const { return provider.isEmpty(); }
    [[nodiscard]] QJsonObject json() const;
    friend bool operator==(const TeamAgent&, const TeamAgent&) = default;
};

// Choices over the app's model list (model/list entries tagged with their provider).
namespace team_agents {
[[nodiscard]] QStringList readyProviders(const QVariantList& models);
[[nodiscard]] QString providerLabel(const QString& provider);
// The provider's default model and its default effort; empty when the provider has none.
[[nodiscard]] TeamAgent defaultFor(const QVariantList& models, const QString& provider);
// `agent` when `models` still has it, else its provider's default, else `fallback`.
[[nodiscard]] TeamAgent carried(const QVariantList& models, const TeamAgent& agent,
                                const TeamAgent& fallback);
// "Claude · Opus · high".
[[nodiscard]] QString label(const QVariantList& models, const TeamAgent& agent);

// A new reviewer starts on Claude, which keeps a review read-only (ADR 0067).
inline constexpr char reviewerProvider[] = "claude";
// faifocode#295: Codex, Cursor, Antigravity and Grok Build review only with Full access;
// FaifoCode checks the branch after each review.
[[nodiscard]] inline bool reviewsWithFullAccess(const QString& provider) {
    return provider == QLatin1String("codex") || provider == QLatin1String("cursor") ||
           provider == QLatin1String("antigravity") || provider == QLatin1String("grok");
}
} // namespace team_agents

// Which providers the chooser offers: any for a leader or developer; Claude for a reviewer, and
// Codex, Cursor, Antigravity and Grok Build too when its team starts members with Full access
// (listed but disabled otherwise). `team` (T-3, Change provider…) lists every provider, one not set
// up disabled with how to set it up, and sets model and effort side by side.
enum class AgentChoice { member, reviewer, fullAccessReviewer, team };
// The role a member's choice is for: a change of provider then starts on the role's model and
// effort (TeamAgentRules), not on the provider's default.
enum class TeamAgentRole { leader, developer, reviewer };

// The Model & context choice of one role, as the conversation's dialog offers it: a provider,
// its models and their efforts. A reviewer's choice is limited and says why.
class TeamAgentChooser final : public QWidget {
    Q_OBJECT

  public:
    TeamAgentChooser(const QVariantList& models, const TeamAgent& current,
                     AgentChoice choice = AgentChoice::member, QWidget* parent = nullptr,
                     std::optional<TeamAgentRole> role = std::nullopt);

    [[nodiscard]] TeamAgent agent() const;
    [[nodiscard]] faifo::Select* providers() const { return providers_; }
    [[nodiscard]] faifo::Select* modelSelect() const { return models_; }
    // A newer model list: the choice stays when the list still has it.
    void setModels(const QVariantList& models);
    void setModels(const QVariantList& models, const TeamAgent& current);
    // An open chooser follows the form's agent until a choice is made in it.
    void followModels(const QVariantList& models, const TeamAgent& formAgent);
    // Whether any provider offered can be chosen.
    [[nodiscard]] bool hasChoice() const;

    // Opens the chooser in a dialog over `anchor`; `chosen` runs on Use.
    static faifo::Dialog* present(QWidget* anchor, const QString& role, const QVariantList& models,
                                  const TeamAgent& current, AgentChoice choice,
                                  std::function<void(const TeamAgent&)> chosen,
                                  std::optional<TeamAgentRole> memberRole = std::nullopt);

  signals:
    void modelsChanged();

  private:
    // Every provider this choice offers, those that cannot be chosen disabled.
    void fillProviders();
    void select(const TeamAgent& current);
    void fillModels(const QString& model);
    void fillEfforts(const QString& effort);
    // What a provider starts on here: the role's agent, or the provider's default.
    [[nodiscard]] TeamAgent startingAgent(const QString& provider) const;

    QVariantList entries_;
    AgentChoice choice_;
    std::optional<TeamAgentRole> role_;
    faifo::FieldRow* providerRow_{nullptr};
    faifo::Select* providers_;
    faifo::Select* models_;
    faifo::Select* efforts_;
    // The user changed a select here.
    bool touched_{false};
};

} // namespace faifocode
