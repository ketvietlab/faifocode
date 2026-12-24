// A Microsoft Store and a relaunch helper that do what a test says (ADR 2026-12-08).
#pragma once

#include "Relauncher.h"
#include "StoreDeadline.h"
#include "StoreUpdates.h"

#include <QObject>
#include <QStringList>

#include <functional>
#include <utility>

namespace store_fakes {

using faifocode::store::CheckResult;
using faifocode::store::Result;

class FakeStore final : public faifocode::store::StoreUpdates {
  public:
    explicit FakeStore(QStringList* calls) : calls_(calls) {}

    bool silent{true};
    CheckResult found{true, true, QStringLiteral("9.9.9")};
    Result downloaded{Result::Done};
    Result installed{Result::Done};
    // Holds the next check's answer back until answerCheck() when set.
    bool slow{false};
    void answerCheck() { std::exchange(pendingCheck_, {})(found); }
    // Set: install() is not answered, through the deadline the real Store uses, run short.
    bool hangs{false};
    // How long the caller was willing to wait after the cancel.
    std::chrono::milliseconds patience{};
    void answerInstall(Result result) { settle_(result); }

    [[nodiscard]] bool canInstallSilently() const override { return silent; }
    void check(std::function<void(const CheckResult&)> done) override {
        calls_->append(QStringLiteral("check"));
        if (slow)
            pendingCheck_ = std::move(done);
        else
            done(found);
    }
    void download(quintptr, std::function<void(Result)> done) override {
        calls_->append(QStringLiteral("download"));
        done(downloaded);
    }
    void install(quintptr, faifocode::store::Unanswered unanswered,
                 std::function<void(Result)> done) override {
        calls_->append(QStringLiteral("install"));
        patience = unanswered.patience;
        if (!hangs) {
            done(installed);
            return;
        }
        constexpr std::chrono::milliseconds soon{10};
        settle_ = faifocode::store::awaited<Result>(
            &timers_, soon, faifocode::store::Overdue::CancelAndWait,
            [this] { calls_->append(QStringLiteral("cancel asked")); },
            [done = std::move(done)](std::optional<Result> result) {
                done(result.value_or(Result::Failed));
            },
            soon, std::move(unanswered.report));
    }

  private:
    QStringList* calls_;
    std::function<void(const CheckResult&)> pendingCheck_;
    std::function<void(std::optional<Result>)> settle_;
    QObject timers_;
};

class FakeRelauncher final : public faifocode::store::Relauncher {
  public:
    explicit FakeRelauncher(QStringList* calls) : calls_(calls) {}

    bool ready{true};
    // Holds the answer back until answer() when set.
    bool slow{false};

    void start(faifocode::store::RelaunchTarget target, std::function<void(bool)> done) override {
        calls_->append(target == faifocode::store::RelaunchTarget::Engine
                           ? QStringLiteral("helper for engine")
                           : QStringLiteral("helper for app"));
        if (slow)
            pending_ = std::move(done);
        else
            done(ready);
    }
    void cancel() override { calls_->append(QStringLiteral("helper cancelled")); }
    void answer() { std::exchange(pending_, {})(ready); }

  private:
    QStringList* calls_;
    std::function<void(bool)> pending_;
};

} // namespace store_fakes
