#include "OptionalContextBudget.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace faifocode::daemon::prefix_memory {
namespace {

Tokens percent(Tokens count, Tokens rate) {
    return (count / 100) * rate + ((count % 100) * rate) / 100;
}

bool reached(Tokens occupied, Tokens window, Tokens rate) {
    const Tokens roundedUp = percent(window, rate) + ((window % 100) * rate % 100 != 0);
    return occupied >= roundedUp;
}

Bound sum(std::initializer_list<Bound> counts) {
    Tokens total = 0;
    for (const auto& count : counts) {
        if (!count || *count < 0 || *count > std::numeric_limits<Tokens>::max() - total)
            return std::nullopt;
        total += *count;
    }
    return total;
}

Bound counter(const QJsonObject& object, const char* name) {
    const auto value = object.value(QLatin1String(name)).toInteger(-1);
    return value >= 0 ? Bound{value} : std::nullopt;
}

} // namespace

bool Window::valid() const {
    return !principal.isEmpty() && !machine.isEmpty() && !repository.isEmpty() &&
           !account.isEmpty() && !adapter.isEmpty() && !model.isEmpty() && !thread.isEmpty() &&
           !generation.isEmpty();
}

std::optional<Capacity> capacity(const Window& window, const Envelope& envelope,
                                 const Charges& charges) {
    if (!window.valid() || charges.reserved < 0 || charges.reserved > charges.window ||
        charges.turn < 0 || charges.turn > charges.window || charges.automatic < 0 ||
        charges.automatic > charges.turn)
        return std::nullopt;

    auto observation = envelope.observation;
    if (!observation && envelope.verifiedEmptyCapacity)
        observation = Occupancy{window, *envelope.verifiedEmptyCapacity, 0};
    if (!observation || observation->window != window || observation->capacity <= 0 ||
        observation->occupied < 0 || observation->occupied > observation->capacity)
        return std::nullopt;

    Tokens limit = observation->capacity;
    if (envelope.smallerEffectiveLimit) {
        if (*envelope.smallerEffectiveLimit <= 0)
            return std::nullopt;
        limit = std::min(limit, *envelope.smallerEffectiveLimit);
    }
    const auto& required = envelope.required;
    const auto occupied =
        sum({observation->occupied, envelope.uncoveredRequired, required.instructions,
             required.nativeOverhead, required.tools, required.userText, required.attachments,
             required.rules, required.handoff, charges.reserved});
    const auto reserve = sum({required.replyReserve, required.toolReserve});
    if (!occupied || !reserve)
        return std::nullopt;

    const auto ceiling = std::min(limit - *reserve, percent(limit, 90));
    return Capacity{*occupied,
                    ceiling > *occupied ? ceiling - *occupied : 0,
                    std::max<Tokens>(0, std::min<Tokens>(4000, percent(limit, 5)) - charges.window),
                    std::max<Tokens>(0, 2000 - charges.turn),
                    limit,
                    charges.automatic};
}

Tokens Capacity::available(Kind kind) const {
    const auto shared = std::min({free, windowLeft, turnLeft});
    if (kind == Kind::ExplicitRecall)
        return std::min<Tokens>(shared, 500);
    if (reached(occupied, windowCapacity, 80))
        return 0;
    if (kind == Kind::Prefix)
        return std::min<Tokens>(shared, 800);
    if (kind == Kind::Schema)
        return shared;
    const Tokens ceiling = reached(occupied, windowCapacity, 60)   ? 500
                           : reached(occupied, windowCapacity, 30) ? 1000
                                                                   : 2000;
    return std::min(shared, std::max<Tokens>(0, ceiling - automaticCharged));
}

CodexUsage::CodexUsage(Window window) : window_(std::move(window)) {}

void CodexUsage::beginTurn(const QString& turn, bool verifiedNewCounters) {
    if (turn.isEmpty() || turn == turn_)
        return;
    if (!finished_) {
        boundaryInput_.reset();
        boundaryCached_.reset();
        invalidateOccupancy();
    }
    if (verifiedNewCounters && turn_.isEmpty()) {
        boundaryInput_ = 0;
        boundaryCached_ = 0;
    }
    turn_ = turn;
    sequence_ = 0;
    event_ = {};
    finished_ = false;
    validCounters_ = true;
    conflictingInput_ = false;
    conflictingCache_ = false;
    latestInput_.reset();
    latestCached_.reset();
    inputHighWater_ = boundaryInput_;
    cachedHighWater_ = boundaryCached_;
    turnInput_.reset();
    turnCached_.reset();
}

void CodexUsage::observe(const Window& source, const QString& turn, quint64 sequence,
                         const QJsonObject& usage) {
    if (turn != turn_ || source != window_ || sequence == 0) {
        invalidateOccupancy();
        return;
    }
    if (sequence <= sequence_) {
        if (sequence == sequence_ && event_ != usage) {
            invalidateOccupancy();
            validCounters_ = false;
            conflictingInput_ = true;
            if (finished_) {
                turnInput_.reset();
                turnCached_.reset();
                boundaryInput_.reset();
                boundaryCached_.reset();
            }
        }
        return;
    }
    if (finished_) {
        invalidateOccupancy();
        boundaryInput_.reset();
        boundaryCached_.reset();
        return;
    }
    sequence_ = sequence;
    event_ = usage;
    const auto last = usage.value("last").toObject();
    const auto total = usage.value("total").toObject();
    const auto limit = counter(usage, "modelContextWindow");
    const auto occupied = counter(last, "totalTokens");
    const auto lastInput = counter(last, "inputTokens");
    const auto lastOutput = counter(last, "outputTokens");
    const auto lastSum = sum({lastInput, lastOutput});
    const bool splitSupplied = last.contains("inputTokens") || last.contains("outputTokens");
    const auto input = counter(total, "inputTokens");
    if (input && inputHighWater_ && *input < *inputHighWater_)
        conflictingInput_ = true;
    if (!input || conflictingInput_)
        validCounters_ = false;
    else
        inputHighWater_ = input;
    latestInput_ = input;

    if (conflictingInput_ || !window_.valid() || window_.adapter != QStringLiteral("codex") ||
        !limit || *limit == 0 || !occupied || *occupied > *limit ||
        (splitSupplied && lastSum != occupied)) {
        invalidateOccupancy();
    } else {
        occupancy_ = Occupancy{source, *limit, *occupied};
    }

    const auto cached = counter(total, "cachedInputTokens");
    if (cached &&
        ((input && *cached > *input) || (cachedHighWater_ && *cached < *cachedHighWater_)))
        conflictingCache_ = true;
    latestCached_ = cached && input && !conflictingCache_ ? cached : std::nullopt;
    if (latestCached_)
        cachedHighWater_ = latestCached_;
}

void CodexUsage::finishTurn(const QString& turn, bool verifiedFinal) {
    if (finished_ || turn != turn_)
        return;
    finished_ = true;
    if (verifiedFinal && validCounters_ && latestInput_) {
        if (boundaryInput_)
            turnInput_ = *latestInput_ - *boundaryInput_;
        if (turnInput_ && latestCached_ && boundaryCached_ &&
            *latestCached_ - *boundaryCached_ <= *turnInput_)
            turnCached_ = *latestCached_ - *boundaryCached_;
        boundaryInput_ = latestInput_;
        boundaryCached_ = latestCached_;
    } else {
        boundaryInput_.reset();
        boundaryCached_.reset();
        invalidateOccupancy();
    }
}

std::optional<Occupancy> CodexUsage::occupancy() const { return occupancy_; }

Bound CodexUsage::turnInput() const { return turnInput_; }

Bound CodexUsage::turnCachedInput() const { return turnCached_; }

void CodexUsage::invalidateOccupancy() { occupancy_.reset(); }

} // namespace faifocode::daemon::prefix_memory
