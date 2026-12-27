#pragma once

#include "teams/SidebarAgentChange.h"

#include <QHash>
#include <QVariantList>
#include <QWidget>

#include <functional>

class QScrollArea;

namespace faifo {
class Badge;
class Banner;
class Choice;
class Dialog;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// The body of Change Agent for N Conversations…: the agent, model and effort, one line per
// conversation with when it switches, and after sending each line's result.
class SidebarAgentChangeForm final : public QWidget {
    Q_OBJECT

  public:
    struct Services {
        TeamDirectory* teams = nullptr;
        // Providers that cannot start a turn now, such as a signed out one.
        std::function<QStringList()> unusable;
        // Moves one conversation off a team; `done` takes an empty string, or why it did not.
        std::function<void(const AgentChangeRow&, const TeamAgent&,
                           std::function<void(const QString&)> done)>
            apply;
    };

    SidebarAgentChangeForm(Services services, AgentChangeSelection selection,
                           const QVariantList& models, QWidget* parent = nullptr);

    // A newer model list: the user's choice stays when the list still has it.
    void setModels(const QVariantList& models);
    [[nodiscard]] TeamAgentChooser* chooser() const { return chooser_; }
    [[nodiscard]] faifo::Choice* row(const QString& key) const { return choices_.value(key); }
    [[nodiscard]] QSet<QString> checked() const;
    [[nodiscard]] AgentChangePlan plan() const;
    [[nodiscard]] bool canSubmit() const;
    void submit();
    [[nodiscard]] bool isSending() const { return waiting_ > 0; }
    [[nodiscard]] bool showsResults() const { return showsResults_; }

    // Wrapped lines take their height from the width (see TeamProviderForm).
    [[nodiscard]] QSize minimumSizeHint() const override;

    static faifo::Dialog* present(QWidget* anchor, Services services,
                                  AgentChangeSelection selection, const QVariantList& models);

  signals:
    void changed();
    void resultsShown();

  private:
    struct Result {
        QString badge;
        QString line;
        int tone = 0; // faifo::BadgeTone
        bool moved = false;
    };

    [[nodiscard]] QVariantList usable(const QVariantList& models) const;
    [[nodiscard]] TeamAgent suggested(const QVariantList& models) const;
    void describe();
    void answered();
    void showResults();

    Services services_;
    AgentChangeSelection selection_;
    QVariantList models_;
    QWidget* fields_;
    TeamAgentChooser* chooser_;
    QHash<QString, faifo::Choice*> choices_;
    QHash<QString, faifo::Badge*> badges_;
    faifo::Banner* blocked_;
    faifo::Banner* summary_;
    QWidget* results_;
    QHash<QString, Result> outcomes_;
    QStringList movedDefaults_;
    QStringList failedDefaults_; // a line per team whose default could not change
    QString lostProvider_;       // the choice that stopped being ready as it was sent
    TeamAgent sent_;
    int waiting_ = 0;
    bool showsResults_ = false;
};

} // namespace faifocode
