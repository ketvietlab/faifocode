#include "terminal/TerminalHost.h"

#include "workspace/OwnerWorkspaceFiles.h"

#include <QJsonArray>

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace faifocode::daemon::terminal {
namespace {

QJsonObject failed(const char* code, const QString& message) {
    return {{"ok", false}, {"error_code", QLatin1String(code)}, {"error_message", message}};
}

QJsonObject notFound() { return failed("not_found", QStringLiteral("This terminal has ended.")); }
QJsonObject attachedElsewhere() {
    return failed("attached_elsewhere", QStringLiteral("This terminal is open in another window."));
}

QJsonObject invalidRequest() {
    return failed("invalid_request", QStringLiteral("The terminal request is not valid."));
}

QJsonObject succeeded(QJsonObject payload = {}) {
    payload.insert("ok", true);
    return payload;
}

std::optional<qint64> offsetOf(const QJsonValue& value) {
    const qint64 offset = value.toInteger(-1);
    return offset >= 0 ? std::optional(offset) : std::nullopt;
}

std::optional<Grid> gridOf(const QJsonObject& payload) {
    const Grid grid{payload.value("rows").toInt(-1), payload.value("columns").toInt(-1)};
    if (grid.rows < 2 || grid.rows > 1'000 || grid.columns < 2 || grid.columns > 2'000)
        return std::nullopt;
    return grid;
}

QJsonObject invalidGrid() {
    return failed("invalid_grid",
                  QStringLiteral("A terminal has 2 to 1000 rows and 2 to 2000 columns."));
}

} // namespace

TerminalHost::TerminalHost(std::function<QStringList()> roots, TerminalLimits limits,
                           QObject* parent)
    : QObject(parent), roots_(std::move(roots)), limits_(limits), budget_(limits.tickBytes) {
    tick_.setSingleShot(true);
    tick_.setTimerType(Qt::PreciseTimer);
    tick_.setInterval(limits_.tickMs);
    connect(&tick_, &QTimer::timeout, this, &TerminalHost::tick);
    sweep_.setInterval(limits_.sweepMs);
    connect(&sweep_, &QTimer::timeout, this, &TerminalHost::sweep);
}

TerminalHost::~TerminalHost() {
    QList<HostShell*> shells;
    for (const TerminalSession* session : std::as_const(sessions_))
        if (session->shell() != nullptr)
            shells.append(session->shell());
    if (!shells.isEmpty())
        HostShell::endNow(shells, limits_.hangUpGraceMs);
    qDeleteAll(std::exchange(sessions_, {}));
}

bool TerminalHost::handles(const QString& type) { return type.startsWith(QStringLiteral("pty.")); }

void TerminalHost::handle(const quint64 connection, const QString& type, const QJsonObject& payload,
                          Reply reply) {
    if (type == "pty.open") {
        reply(open(connection, payload));
        return;
    }
    if (type == "pty.list") {
        reply(list());
        return;
    }
    TerminalSession* session = find(payload.value("terminal_id").toString());
    if (session == nullptr) {
        reply(notFound());
        return;
    }
    if (type == "pty.attach") {
        reply(attach(connection, payload, session));
        return;
    }
    if (type == "pty.close") {
        // A client that says which attachment it had does not mean to end another one's shell.
        const QString current = session->attachment();
        const QString client = payload.value("client_id").toString();
        if (payload.contains("attachment_id") && !current.isEmpty() &&
            payload.value("attachment_id").toString() != current &&
            (client.isEmpty() || client != session->client().id)) {
            reply(attachedElsewhere());
            return;
        }
        close(session, std::move(reply));
        return;
    }
    const bool known =
        type == "pty.detach" || type == "pty.write" || type == "pty.ack" || type == "pty.resize";
    if (!known) {
        reply(failed("unknown_operation", QStringLiteral("Unknown terminal operation.")));
        return;
    }
    const QString attachment = payload.value("attachment_id").toString();
    if (attachment.isEmpty() || attachment != session->attachment() ||
        connection != session->connection()) {
        reply(failed("not_attached",
                     QStringLiteral("This window is no longer attached to the terminal.")));
        return;
    }
    if (type == "pty.detach") {
        session->detach();
        shareRoom(connection);
        reply(succeeded());
    } else if (type == "pty.write") {
        reply(write(payload, session, limits_));
    } else if (type == "pty.ack") {
        const auto offset = offsetOf(payload.value("offset"));
        const bool taken = offset && session->acknowledge(*offset);
        if (taken)
            shareRoom(connection);
        reply(taken ? succeeded() : invalidRequest());
    } else {
        const auto grid = gridOf(payload);
        if (grid)
            session->setGrid(*grid);
        reply(grid ? succeeded() : invalidGrid());
    }
}

QJsonObject TerminalHost::open(const quint64 connection, const QJsonObject& payload) {
    const auto grid = gridOf(payload);
    if (!grid)
        return invalidGrid();
    QJsonObject failure;
    const QString directory =
        OwnerWorkspaceFiles(roots_()).directory(payload.value("path").toString(), &failure);
    if (directory.isEmpty())
        return failure;
    if (!makeRoom())
        return failed("session_limit",
                      QStringLiteral("This machine already has %1 terminals open. Close one first.")
                          .arg(limits_.sessions));
    QString error;
    auto shell =
        HostShell::start(directory, *grid, payload.value("shell_integration").toBool(), &error);
    if (!shell)
        return failed("start_failed", error);
    const QString integration = shell->integration();
    auto* session = new TerminalSession(std::move(shell), directory, *grid, limits_, ports(), this);
    connect(session, &TerminalSession::ended, this, [this, session] { sessionEnded(session); });
    sessions_.append(session);
    turns_.prepend(session);
    if (!sweep_.isActive())
        sweep_.start();
    qInfo("terminal %s opened", qUtf8Printable(session->id()));
    QJsonObject result = session->attach(connection, 0, std::nullopt, {});
    result.insert("shell_integration", integration);
    return succeeded(result);
}

QJsonObject TerminalHost::attach(const quint64 connection, const QJsonObject& payload,
                                 TerminalSession* session) {
    const bool resizes = payload.contains("rows") || payload.contains("columns");
    const auto grid = gridOf(payload);
    if (resizes && !grid)
        return invalidGrid();
    const auto offset = offsetOf(payload.value("offset"));
    if (payload.contains("offset") && !offset)
        return invalidRequest();
    const QString current = session->attachment();
    const quint64 previous = session->connection();
    const TerminalSession::Client client{payload.value("client_id").toString(),
                                         payload.value("attempt").toInteger()};
    if (!current.isEmpty()) {
        // The client itself, back on a new connection before the loss of the old one was noticed.
        // It does not know its attachment when the answer to its last attempt was lost.
        const bool returning = payload.value("previous_attachment_id").toString() == current ||
                               (!client.id.isEmpty() && client.id == session->client().id &&
                                client.attempt > session->client().attempt);
        if (!returning && !payload.value("take_over").toBool())
            return attachedElsewhere();
        session->detach(returning ? QString{} : QStringLiteral("taken_over"));
    }
    const QJsonObject result = session->attach(connection, offset, grid, client);
    if (!current.isEmpty())
        shareRoom(previous);
    return succeeded(result);
}

QJsonObject TerminalHost::write(const QJsonObject& payload, TerminalSession* session,
                                const TerminalLimits& limits) {
    if (session->state() != TerminalSession::State::Running)
        return failed("terminal_exited", QStringLiteral("The shell has exited."));
    const auto offset = offsetOf(payload.value("offset"));
    const auto data = QByteArray::fromBase64Encoding(payload.value("data").toString().toLatin1(),
                                                     QByteArray::AbortOnBase64DecodingErrors);
    if (!offset || !payload.value("data").isString() || !data)
        return invalidRequest();
    if (data.decoded.size() > limits.inputRequestBytes)
        return failed("input_too_large",
                      QStringLiteral("One request carries at most %1 KiB of input.")
                          .arg(limits.inputRequestBytes / 1024));
    const auto taken = session->write(*offset, data.decoded);
    QJsonObject result;
    if (taken == TerminalSession::Input::Accepted)
        result = succeeded();
    else if (taken == TerminalSession::Input::Gap)
        result = failed("input_gap", QStringLiteral("Input is missing before this piece."));
    else
        result = failed("input_full", QStringLiteral("The program is not reading its input."));
    result.insert("input_offset", session->inputOffset());
    return result;
}

QJsonObject TerminalHost::list() const {
    QJsonArray terminals;
    for (const TerminalSession* session : sessions_)
        terminals.append(session->describe());
    return succeeded({{"terminals", terminals}});
}

void TerminalHost::close(TerminalSession* session, Reply reply) {
    if (session->state() == TerminalSession::State::Exited) {
        remove(session, QStringLiteral("closed"));
        reply(succeeded());
        return;
    }
    closing_[session].append(std::move(reply));
    session->end();
}

void TerminalHost::sessionEnded(TerminalSession* session) {
    qInfo("terminal %s ended", qUtf8Printable(session->id()));
    if (!closing_.contains(session))
        return; // Kept for its output and exit code.
    const QList<Reply> replies = closing_.take(session);
    remove(session, QStringLiteral("closed"));
    for (const Reply& reply : replies)
        reply(succeeded());
}

void TerminalHost::remove(TerminalSession* session, const QString& reason) {
    sessions_.removeOne(session);
    turns_.removeOne(session);
    const quint64 connection = session->connection();
    session->detach(reason);
    session->deleteLater();
    shareRoom(connection);
    if (sessions_.isEmpty())
        sweep_.stop();
}

bool TerminalHost::makeRoom() {
    if (sessions_.size() < limits_.sessions)
        return true;
    TerminalSession* oldest = nullptr;
    for (TerminalSession* session : std::as_const(sessions_)) {
        if (session->state() != TerminalSession::State::Exited)
            continue;
        // One that is still shown in a window goes last.
        if (oldest == nullptr ||
            (!oldest->attachment().isEmpty() && session->attachment().isEmpty()))
            oldest = session;
    }
    if (oldest == nullptr)
        return false;
    remove(oldest, QStringLiteral("closed"));
    return true;
}

TerminalSession* TerminalHost::find(const QString& id) const {
    const auto it = std::find_if(sessions_.begin(), sessions_.end(),
                                 [&id](const TerminalSession* one) { return one->id() == id; });
    return it == sessions_.end() ? nullptr : *it;
}

TerminalSession::Ports TerminalHost::ports() {
    return {[this](const quint64 connection, const QString& type, const QJsonObject& payload) {
                emit outgoing(connection, type, payload);
            },
            [this](const quint64 connection) {
                qint64 room = limits_.connectionUnacknowledged;
                for (const TerminalSession* session : std::as_const(sessions_))
                    if (session->connection() == connection)
                        room -= session->unacknowledged();
                return room_ ? std::min(room, room_(connection)) : room;
            },
            [this](const qsizetype wanted) {
                const qsizetype taken = std::min(wanted, budget_);
                budget_ -= taken;
                return taken;
            },
            [this](const quint64 connection) { shareRoom(connection); },
            [this] {
                if (!tick_.isActive())
                    tick_.start();
            }};
}

void TerminalHost::tick() {
    budget_ = limits_.tickBytes;
    QList<quint64> connections;
    for (TerminalSession* session : std::as_const(sessions_)) {
        session->beginTick();
        if (!session->attachment().isEmpty() && !connections.contains(session->connection()))
            connections.append(session->connection());
    }
    for (const quint64 connection : std::as_const(connections))
        shareRoom(connection);
}

// The terminals of a connection share its room. They send one piece at a time, and whoever sent
// longest ago goes first: however much the others have waiting, and whenever the client answers,
// a terminal is behind each of them at most once.
void TerminalHost::shareRoom(const quint64 connection) {
    for (bool sent = true; sent;) {
        sent = false;
        const QList<TerminalSession*> turns = turns_;
        for (TerminalSession* session : turns) {
            if (session->attachment().isEmpty() || session->connection() != connection ||
                !session->sendNext())
                continue;
            if (turns_.removeOne(session))
                turns_.append(session);
            sent = true;
            break;
        }
    }
}

void TerminalHost::sweep() {
    const QList<TerminalSession*> sessions = sessions_;
    for (TerminalSession* session : sessions) {
        if (!session->expired())
            continue;
        if (session->state() == TerminalSession::State::Exited) {
            remove(session, QStringLiteral("closed"));
        } else {
            closing_.insert(session, {});
            session->end();
        }
    }
}

void TerminalHost::connectionDrained(const quint64 connection) { shareRoom(connection); }

void TerminalHost::connectionClosed(const quint64 connection) {
    const QList<TerminalSession*> sessions = sessions_;
    for (TerminalSession* session : sessions)
        if (session->connection() == connection)
            session->detach();
}

int TerminalHost::openCount() const {
    return static_cast<int>(
        std::count_if(sessions_.begin(), sessions_.end(), [](const TerminalSession* session) {
            return session->state() != TerminalSession::State::Exited;
        }));
}

} // namespace faifocode::daemon::terminal
