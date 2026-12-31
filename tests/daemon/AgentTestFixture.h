#pragma once

// Shared by the agent messaging and turn review tests: a journal, a SessionHost and the
// scripted fake providers in a temporary directory. No real provider is ever started.
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include "FakeClaude.h"
#include "FakeCodex.h"
#include "FakeCursor.h"
#include "RetiredProviders.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>

#include <memory>

namespace agent_test {

using namespace faifocode::daemon;

inline QJsonObject request(const QString& type, const QJsonObject& payload = {},
                           const QString& sessionId = {}, const qint64 generation = -1) {
    QJsonObject result{{"protocol_version", protocol::currentVersion},
                       {"message_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                       {"message_type", type},
                       {"sent_at", protocol::timestamp()},
                       {"payload", payload}};
    if (!sessionId.isEmpty())
        result.insert("session_id", sessionId);
    if (generation >= 0)
        result.insert("session_generation", generation);
    return result;
}

// Puts a marker a fake provider watches for in place with all of its content. Written in place,
// the file exists before it is filled, and the fake can read it empty.
inline bool publish(const QString& path, const QByteArray& content = {}) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() &&
           file.commit();
}

inline QString text(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

inline QByteArray logText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

struct Fixture final {
    QTemporaryDir directory;
    QString codexLog;
    QString claudeLog;
    QString cursorLog;
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<CodexAdapter> codex;
    std::unique_ptr<ClaudeAdapter> claude;
    std::unique_ptr<CursorAdapter> cursor;
    std::unique_ptr<SessionHost> host;

    // The daemon's order (DaemonService): stopping an adapter fails its pending calls into the
    // host, and a stop may report itself to the host, so every adapter stops while the host and
    // the other adapters still exist. The host then goes before the adapters it points to.
    ~Fixture() {
        for (ProviderAdapter* adapter : {static_cast<ProviderAdapter*>(codex.get()),
                                         static_cast<ProviderAdapter*>(claude.get()),
                                         static_cast<ProviderAdapter*>(cursor.get())})
            if (adapter != nullptr)
                adapter->stop();
        host.reset();
        cursor.reset();
        claude.reset();
        codex.reset();
    }

    // Most tests are not about how long what can wait is held for a team's leader (ADR
    // 2026-12-30), so it reaches the leader at once unless `leaderHolds` asks for the defaults.
    bool open(const bool endpoint = false, const bool leaderHolds = false) {
        // Cursor is retired; the engine's behavior with it is still covered here.
        faifocode::retired_providers::list().clear();
        if (!directory.isValid())
            return false;
        codexLog = directory.filePath("codex.log");
        claudeLog = directory.filePath("claude.log");
        cursorLog = directory.filePath("cursor.log");
        if (!writeFakeCodex(directory.filePath(fixtureName("fake-codex")), codexLog) ||
            !writeFakeClaude(directory.filePath(fixtureName("fake-claude")), claudeLog) ||
            !writeFakeCursor(directory.filePath(fixtureName("fake-cursor")), cursorLog))
            return false;
        journal = std::make_unique<LocalJournal>(directory.filePath("journal.sqlite3"));
        codex = std::make_unique<CodexAdapter>(directory.filePath(fixtureName("fake-codex")));
        claude = std::make_unique<ClaudeAdapter>(directory.filePath(fixtureName("fake-claude")));
        cursor = std::make_unique<CursorAdapter>(directory.filePath(fixtureName("fake-cursor")));
        restart(endpoint);
        if (!leaderHolds &&
            !host->handleCommand(request("team.settings.update",
                                         {{"leader_updates", QJsonObject{{"hold_seconds", 0},
                                                                         {"reply_hold_seconds", 0},
                                                                         {"info_rides", false}}}}),
                                 "desktop-test")
                 .value("ok")
                 .toBool())
            return false;
        return journal->isOpen();
    }

    // As when the daemon ends and starts again: the next host gets provider processes of its own.
    // A surviving adapter would hand the replies the old host still waits for to a freed host.
    void restart(const bool endpoint = false) {
        if (host) {
            host.reset();
            codex = std::make_unique<CodexAdapter>(codex->executable());
            claude = std::make_unique<ClaudeAdapter>(claude->executable());
            cursor = std::make_unique<CursorAdapter>(cursor->executable());
        }
        host =
            std::make_unique<SessionHost>(journal.get(), codex.get(), claude.get(), cursor.get());
        if (endpoint)
            host->setAgentEndpoint(directory.filePath("daemon.sock"), "/opt/faifoengine");
    }

    QString start(const QString& provider, const QString& prompt, const QString& sessionId = {},
                  const QString& worktree = {},
                  const QString& permission = QStringLiteral("workspace-write")) {
        const QJsonObject result = host->handleCommand(
            request("session.start_turn",
                    {{"worktree_path", worktree.isEmpty() ? directory.path() : worktree},
                     {"prompt", prompt},
                     {"options", QJsonObject{{"provider", provider}, {"permission", permission}}}},
                    sessionId, sessionId.isEmpty() ? -1 : 1),
            "desktop-test");
        return result.value("ok").toBool() ? result.value("session_id").toString() : QString{};
    }

    QJsonArray events(const QString& sessionId) const {
        return journal->eventsAfter(sessionId, 1, 0);
    }

    int count(const QString& sessionId, const QString& type) const {
        int total = 0;
        for (const QJsonValue& value : events(sessionId))
            if (value.toObject().value("event_type").toString() == type)
                ++total;
        return total;
    }

    QList<QJsonObject> payloads(const QString& sessionId, const QString& type) const {
        QList<QJsonObject> result;
        for (const QJsonValue& value : events(sessionId))
            if (value.toObject().value("event_type").toString() == type)
                result.append(value.toObject().value("payload").toObject());
        return result;
    }

    QString number(const QString& sessionId) const {
        return journal->conversationNumber(sessionId, 1);
    }

    QJsonObject agents(const QString& sessionId, const QString& operation,
                       const QJsonObject& payload = {}) {
        return host->handleAgentCommand(host->agentToken(sessionId), operation, payload);
    }
};

} // namespace agent_test
