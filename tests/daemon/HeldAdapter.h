#pragma once

#include "providers/ProviderAdapter.h"

#include <QJsonObject>
#include <QList>
#include <QPair>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

namespace agent_test {

using namespace faifocode::daemon;

// Stands in for Claude or an ACP provider and answers only when the test says so.
class HeldAdapter final : public ProviderAdapter {
  public:
    HeldAdapter(QString name, QObject* parent = nullptr)
        : ProviderAdapter(parent), name_(std::move(name)) {}

    QString name() const override { return name_; }
    bool isAvailable() const override { return true; }
    bool isReady() const override { return true; }
    QString executable() const override { return QStringLiteral("held"); }
    QString missingMessage() const override { return QStringLiteral("missing"); }
    bool supports(const QString&) const override { return true; }
    void runtimeStatus(std::function<void(const compat::Runtime&)> callback) override {
        runtimes.append(std::move(callback));
    }
    void call(const QString& method, const QJsonObject&, Callback callback,
              DispatchGuard) override {
        replies.append({method, std::move(callback)});
    }
    void configurationCatalog(Callback callback) override {
        replies.append({QStringLiteral("catalog"), std::move(callback)});
    }
    void respond(const QJsonValue&, const QJsonObject&) override {}
    void stopStartingTurn(const QString&) override { ++startsGivenUp; }
    void respondError(const QJsonValue&, const QString&, const QString&) override {}
    void stop() override {}

    bool holds(const QString& method) const {
        return std::any_of(replies.cbegin(), replies.cend(),
                           [&method](const auto& reply) { return reply.first == method; });
    }
    std::optional<Callback> take(const QString& method) {
        for (qsizetype i = 0; i < replies.size(); ++i)
            if (replies.at(i).first == method)
                return replies.takeAt(i).second;
        return std::nullopt;
    }
    void answerAll(const QString& error) {
        compat::Runtime runtime;
        runtime.provider = name_;
        runtime.status = compat::SupportStatus::Unknown;
        for (const auto& callback : std::exchange(runtimes, {}))
            callback(runtime);
        for (const auto& reply : std::exchange(replies, {}))
            reply.second({{"thread", QJsonObject{{"id", "late-thread"}}},
                          {"turn", QJsonObject{{"id", "late-turn"}}}},
                         error);
    }

    QList<QPair<QString, Callback>> replies;
    int startsGivenUp = 0;
    QList<std::function<void(const compat::Runtime&)>> runtimes;

  private:
    QString name_;
};

} // namespace agent_test
