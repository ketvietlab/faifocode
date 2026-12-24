// A Microsoft Store and a relaunch helper that do what a test says (ADR 2026-12-08).
#pragma once

#include "Relauncher.h"
#include "StoreUpdates.h"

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

    [[nodiscard]] bool canInstallSilently() const override { return silent; }
    void check(std::function<void(const CheckResult&)> done) override {
        calls_->append(QStringLiteral("check"));
        done(found);
    }
    void download(quintptr, std::function<void(Result)> done) override {
        calls_->append(QStringLiteral("download"));
        done(downloaded);
    }
    void install(quintptr, std::function<void(Result)> done) override {
        calls_->append(QStringLiteral("install"));
        done(installed);
    }

  private:
    QStringList* calls_;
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
