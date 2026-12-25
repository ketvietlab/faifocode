// What happens when a call to the Store does not answer in time (ADR 2026-12-08). Portable, so
// that the late answer is tested on every platform.
#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace faifocode::store {

enum class Overdue {
    // A check or a download changes nothing that runs: answer "nothing" and ignore what comes.
    GiveUp,
    // An install may replace the package at any moment until Windows says it ended, and
    // FaifoEngine is held for it: ask it to stop, and go on waiting for its own answer.
    CancelAndWait
};

// The receiving end of one call: hand it the call's answer. `done` runs exactly once. After
// `timeout` without an answer, `overdue` says what happens. With CancelAndWait, `unanswered`
// runs once if `patience` after the cancel there is still no answer. The timers end with
// `context`.
template <class Value>
[[nodiscard]] std::function<void(std::optional<Value>)>
awaited(QObject* context, const std::chrono::milliseconds timeout, const Overdue overdue,
        std::function<void()> cancel, std::function<void(std::optional<Value>)> done,
        const std::chrono::milliseconds patience = {}, std::function<void()> unanswered = {}) {
    auto pending = std::make_shared<std::function<void(std::optional<Value>)>>(std::move(done));
    std::function<void(std::optional<Value>)> settle = [pending](std::optional<Value> value) {
        if (const auto once = std::exchange(*pending, {}))
            once(std::move(value));
    };
    QTimer::singleShot(timeout, context,
                       [context, pending, settle, overdue, patience, cancel = std::move(cancel),
                        unanswered = std::move(unanswered)] {
                           if (!*pending)
                               return;
                           if (overdue != Overdue::CancelAndWait) {
                               settle(std::nullopt);
                               return;
                           }
                           cancel();
                           if (!unanswered)
                               return;
                           QTimer::singleShot(patience, context, [pending, unanswered] {
                               if (*pending)
                                   unanswered();
                           });
                       });
    return settle;
}

} // namespace faifocode::store
