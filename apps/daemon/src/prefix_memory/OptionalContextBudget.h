#pragma once

#include <QJsonObject>
#include <QString>
#include <optional>

namespace faifocode::daemon::prefix_memory {
using Tokens = qint64;
using Bound = std::optional<Tokens>;

// These are host-verified identities, with an opaque generation for the physical window.
struct Window {
    QString principal, machine, repository, account, adapter, model, thread, generation;

    bool valid() const;
    bool operator==(const Window&) const = default;
};

enum class Kind { ExplicitRecall, Prefix, Schema, Automatic };

struct Occupancy {
    Window window;
    Tokens capacity = 0;
    Tokens occupied = -1;
};

struct RequiredInput {
    Bound instructions, nativeOverhead, tools, userText, attachments, rules, handoff;
    Bound replyReserve, toolReserve;
};

struct Envelope {
    std::optional<Occupancy> observation;
    // This alternative is available only after proving both an empty history and effective
    // capacity.
    Bound verifiedEmptyCapacity;
    Bound uncoveredRequired;
    Bound smallerEffectiveLimit;
    RequiredInput required;
};

struct Charges {
    Tokens reserved = 0;
    Tokens window = 0;
    Tokens turn = 0;
    Tokens automatic = 0;
};

struct Capacity {
    Tokens occupied = 0;
    Tokens free = 0;
    Tokens windowLeft = 0;
    Tokens turnLeft = 0;
    Tokens available(Kind kind) const;

    Tokens windowCapacity = 0;
    Tokens automaticCharged = 0;
};

std::optional<Capacity> capacity(const Window& window, const Envelope& envelope,
                                 const Charges& charges);

// Pass only events already attributed by the adapter to this native turn and window.
class CodexUsage {
  public:
    explicit CodexUsage(Window window);
    void beginTurn(const QString& turn, bool verifiedNewCounters = false);
    void observe(const Window& source, const QString& turn, quint64 sequence,
                 const QJsonObject& usage);
    void finishTurn(const QString& turn, bool verifiedFinal);
    std::optional<Occupancy> occupancy() const;
    Bound turnInput() const;
    Bound turnCachedInput() const;
    void invalidateOccupancy();

  private:
    Window window_;
    QString turn_;
    quint64 sequence_ = 0;
    QJsonObject event_;
    bool finished_ = true;
    bool validCounters_ = false;
    bool conflictingInput_ = false;
    bool conflictingCache_ = false;
    std::optional<Occupancy> occupancy_;
    Bound boundaryInput_, boundaryCached_;
    Bound latestInput_, latestCached_, inputHighWater_, cachedHighWater_;
    Bound turnInput_, turnCached_;
};

} // namespace faifocode::daemon::prefix_memory
