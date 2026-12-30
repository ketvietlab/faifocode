// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionBoard.h"
#include "attention/AttentionCard.h"

#include <QHash>
#include <QSet>
#include <QWidget>

#include <optional>

class QScrollArea;
class QVBoxLayout;

namespace faifo {
class EmptyState;
}

namespace faifocode::attention {

// Everything that waits for the user, on every machine a window shows: questions as cards that
// can be answered in place, failures and unread results as compact rows. A change of the board
// keeps the reader's place, filters, keyboard focus and the reply they picked.
class Page final : public QWidget {
    Q_OBJECT

  public:
    struct Filter final {
        // Empty: every machine, or every repository.
        QString machineId;
        QString repository;
        std::optional<Group> group;

        friend bool operator==(const Filter&, const Filter&) = default;
    };

    explicit Page(Board& board, QWidget* parent = nullptr);

    // A repository belongs to its machine: the same path on two machines is two repositories.
    void setFilter(const Filter& filter);
    [[nodiscard]] const Filter& filter() const { return filter_; }
    [[nodiscard]] QScrollArea* scrollArea() const { return scroll_; }

  signals:
    // A conversation is chosen for a pull request that several could own; empty otherwise.
    void openRequested(const QString& entryKey, const QString& factId, const QString& sessionId);
    // The banner of a machine that is not connected.
    void connectionsRequested();

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private:
    // A card the user picked a reply on, or is waiting to hear about.
    struct Pending final {
        CardState state;
        QString identity;
        Board::Destination destination;
    };
    // A card that was dealt with while this page was open.
    struct Finished final {
        QString key;
        QString identity;
        QString text;
        Board::Destination destination;
        // The list stopped naming it: what is listed under this key later is another question.
        bool gone{false};
    };
    // The widget the keyboard goes to after the next rebuild.
    struct Focus final {
        QString name;
        QString entry;
        QString fact;
        QString reply;
    };
    // Facts of one group that belong to one conversation.
    struct Members final {
        Entry entry;
        QList<Fact> facts;
    };

    void scheduleRebuild();
    // Whether the board lists the filtered machine; remembers that it did.
    bool noteMachine();
    void rebuild();
    [[nodiscard]] Focus focused() const;
    void restoreFocus(const Focus& focus, QWidget* content);
    void buildControls(QVBoxLayout* column, const QList<Entry>& entries, int replies, int reviews,
                       int results);
    void buildOffline(QVBoxLayout* column);
    void buildReplies(QVBoxLayout* column, const QList<Members>& members, int count);
    void buildReviews(QVBoxLayout* column, const QList<Members>& members);
    void buildResults(QVBoxLayout* column, const QList<Members>& members);
    void buildEmpty(QVBoxLayout* column, bool nothing, bool filtered);
    void buildAwaited(QVBoxLayout* column);
    void addClearFilters(faifo::EmptyState* empty);
    [[nodiscard]] QWidget* reviewRow(const Members& member, bool ruled, QWidget* parent);
    [[nodiscard]] QWidget* reviewGroup(const Members& member, bool ruled, QWidget* parent);
    [[nodiscard]] QString where(const Entry& entry) const;
    [[nodiscard]] bool isFinished(const Entry& entry, const Fact& fact) const;
    void reconcile(const QList<Entry>& entries);
    void pick(const Entry& entry, const Fact& fact, const QString& replyId);
    void cancel(const QString& key);
    void send(const QString& key);
    void markDone(const Entry& entry, const Fact& fact);
    void settle(const QString& key, const Board::Outcome& outcome, const QString& done);
    [[nodiscard]] Board::Done settling(const QString& key, const QString& done);
    void open(const Entry& entry, const Fact& fact, QWidget* from);
    [[nodiscard]] QWidget* workbench();
    [[nodiscard]] bool roomy() const;

    Board& board_;
    QScrollArea* scroll_;
    Filter filter_;
    // The filtered machine once the board has listed it: only then can it be said to have left.
    QString seenMachine_;
    QHash<QString, Pending> pending_;
    QList<Finished> finished_;
    // Entries whose failures are listed one by one.
    QSet<QString> expanded_;
    // What Undo brings back, and what the line beside it says.
    std::optional<Focus> focusNext_;
    bool roomy_{true};
    bool rebuildPending_{false};
};

} // namespace faifocode::attention
