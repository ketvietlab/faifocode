#include "runtime/ApprovalQuestion.h"

#include "VisibleText.h"
#include "cloud/CloudEventProjection.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>
#include <QUuid>

namespace faifocode::daemon {
namespace {

constexpr qsizetype outgoingCommandCharacters = 4096;
constexpr qsizetype outgoingToolCharacters = 4000;
constexpr qsizetype reasonBytes = 16 * 1024;
// Room for everything but the command in a provider's local question.
constexpr qsizetype providerFieldBytes = 48 * 1024;
constexpr qsizetype environmentNameCharacters = 1000;

const QString readItLocally =
    QStringLiteral("Read all of it in FaifoCode on the computer that runs it before you allow it.");

qsizetype encodedSize(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

QString oneLine(const QString& text) { return visibleText(text, VisibleLines::Escaped); }

QString notShown(const qsizetype characters) {
    return QStringLiteral("%1 more characters of the command are not shown here.").arg(characters);
}

void addToReason(QJsonObject& question, const QStringList& sentences) {
    QStringList parts;
    if (const auto reason = question.value("reason").toString(); !reason.isEmpty())
        parts.append(reason);
    parts.append(sentences);
    if (!parts.isEmpty())
        question.insert("reason", parts.join(u'\n'));
}

// The names fit every copy; the values are only for the local one.
QString environmentSentence(const QJsonObject& environment) {
    const auto names = [&](const bool removed) {
        QStringList shown;
        qsizetype length = 0;
        qsizetype more = 0;
        for (auto it = environment.begin(); it != environment.end(); ++it) {
            if (it.value().isNull() != removed)
                continue;
            length += it.key().size() + 2;
            if (length > environmentNameCharacters)
                ++more;
            else
                shown.append(it.key());
        }
        if (more > 0)
            shown.append(QStringLiteral("%1 more").arg(more));
        return shown.join(QStringLiteral(", "));
    };
    const auto set = names(false);
    const auto removed = names(true);
    if (set.isEmpty() && removed.isEmpty())
        return {};
    if (removed.isEmpty())
        return QStringLiteral("It sets these environment variables: %1.").arg(set);
    if (set.isEmpty())
        return QStringLiteral("It removes these environment variables: %1.").arg(removed);
    return QStringLiteral("It sets these environment variables: %1. It removes: %2.")
        .arg(set, removed);
}

QJsonArray environmentRows(const QJsonObject& environment) {
    QJsonArray rows;
    for (auto it = environment.begin(); it != environment.end(); ++it)
        rows.append(it.value().isNull() ? QJsonObject{{"name", it.key()}, {"removed", true}}
                                        : QJsonObject{{"name", it.key()},
                                                      {"value", oneLine(it.value().toString())}});
    return rows;
}

// The command without the environment values it repeats, as itself and as JSON writes them.
RedactedText withoutValues(QString command, const QJsonObject& environment) {
    RedactedText result;
    for (auto it = environment.begin(); it != environment.end(); ++it) {
        const auto value = it.value().toString();
        if (value.size() < 4)
            continue;
        const auto encoded =
            QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
        for (const auto& spelling : {value, encoded.sliced(2, encoded.size() - 4)}) {
            if (!command.contains(spelling))
                continue;
            command.replace(spelling, QStringLiteral("[redacted]"));
            result.hidden = true;
        }
    }
    result.text = command;
    return result;
}

// `recordCut`: `command` may itself be only the start, so how much is missing is not known.
void insertOutgoingCommand(QJsonObject& question, const QString& command,
                           const QJsonObject& environment, QStringList sentences,
                           const bool recordCut = false) {
    const auto valueless = withoutValues(command, environment);
    const auto redacted = redactCloudText(valueless.text);
    const auto shown = visiblePrefix(redacted.text, outgoingCommandCharacters);
    const bool hidden = valueless.hidden || redacted.hidden;
    question.insert("command", shown.text);
    const bool cut = recordCut || shown.omitted > 0;
    question.insert("command_complete", !hidden && !cut);
    if (hidden)
        sentences.append(
            QStringLiteral("Parts of the command that may be secret are hidden here."));
    if (recordCut)
        sentences.append(QStringLiteral("The command may be longer than what is shown here."));
    else if (cut)
        sentences.append(notShown(shown.omitted));
    if (hidden || cut)
        sentences.append(readItLocally);
    addToReason(question, sentences);
}

QString processCommand(const QJsonObject& execution) {
    const auto command = execution.value("shell_command").toString();
    return command.isEmpty() ? QString::fromUtf8(QJsonDocument(execution.value("argv").toArray())
                                                     .toJson(QJsonDocument::Compact))
                             : command;
}

// Provider text shown next to the command. Everything else in the details is an identifier.
void showProviderText(QJsonObject& details) {
    for (const auto& key : {QStringLiteral("server_name"), QStringLiteral("tool_title")})
        if (details.value(key).isString())
            details.insert(key, oneLine(details.value(key).toString().left(1024)));
    if (details.value("reason").isString()) {
        const auto reason =
            visiblePrefix(details.value("reason").toString(), reasonBytes, VisibleLimit::JsonBytes);
        details.insert("reason", reason.omitted > 0 ? reason.text + QChar(0x2026) : reason.text);
    }
}

// The provider already waits, so a command too long to show is asked about and says so.
QJsonObject localProviderQuestion(QJsonObject question, const QString& command) {
    const auto shown = visiblePrefix(command, maximumApprovalQuestionBytes - providerFieldBytes,
                                     VisibleLimit::JsonBytes);
    question.insert("command", shown.text);
    question.insert("command_complete", shown.omitted == 0);
    if (shown.omitted > 0)
        addToReason(question,
                    {notShown(shown.omitted),
                     QStringLiteral("It is too long to show in full. Deny it if you need to read "
                                    "all of it first.")});
    return question;
}

} // namespace

ApprovalQuestion managedTaskQuestion(const QJsonObject& task, const QJsonObject& execution,
                                     const bool setup) {
    const auto kind = task.value("kind").toString();
    const auto title = task.value("title").toString();
    const QJsonObject common{{"task_id", task.value("task_id")},
                             {"title", oneLine(title)},
                             {"cwd", oneLine(execution.value("cwd").toString())},
                             {"background_task", true}};
    ApprovalQuestion question{common, common};
    const auto reason = [&question](const QString& text) {
        question.local.insert("reason", text);
        question.outgoing.insert("reason", text);
    };
    if (kind == "agent") {
        QStringList configuration;
        for (const auto* key : {"provider", "model", "effort"})
            if (const auto value = execution.value(QLatin1String(key)).toString(); !value.isEmpty())
                configuration.append(value);
        reason(QStringLiteral("Start an agent in the background: %1 (%2)?")
                   .arg(oneLine(title), oneLine(configuration.join(QStringLiteral(", ")))));
        question.outgoing.insert("command", QString{});
        question.outgoing.insert("command_complete", false);
        addToReason(question.outgoing,
                    {QStringLiteral("What it is told to do is not shown here."), readItLocally});
        question.local =
            localProviderQuestion(question.local, execution.value("prompt").toString());
        return question;
    }
    if (kind == "github") {
        const auto text =
            QStringLiteral("Read GitHub status for %1/%2.")
                .arg(execution.value("host").toString(), execution.value("repository").toString());
        reason(QStringLiteral("Run in the background: %1?").arg(oneLine(title)));
        question.local.insert("command", visibleText(text));
        question.local.insert("command_complete", true);
        insertOutgoingCommand(question.outgoing, text, {}, {});
        return question;
    }
    auto command = processCommand(execution);
    auto outgoingCommand = command;
    bool recordCut = false;
    if (setup) {
        // The commands, not the script around them. When their record may be cut, only the local
        // copy shows the script: it also holds configuration and paths of this machine.
        const auto commands = task.value("execution")
                                  .toObject()
                                  .value("worktree_setup")
                                  .toObject()
                                  .value("commands")
                                  .toString();
        outgoingCommand = commands;
        recordCut = commands.size() >= maximumRecordedSetupCommands;
        if (!recordCut)
            command = commands;
        reason(QStringLiteral("This worktree changed before its approved setup could start. "
                              "Allow the setup to run on the changed files?"));
    } else {
        reason(QStringLiteral("Run in the background: %1?").arg(oneLine(title)));
    }
    const auto environment = execution.value("env_delta").toObject();
    const auto environmentText = environmentSentence(environment);
    const QStringList sentences =
        environmentText.isEmpty() ? QStringList{} : QStringList{environmentText};
    insertOutgoingCommand(question.outgoing, outgoingCommand, environment, sentences, recordCut);
    addToReason(question.local, sentences);
    if (!environment.isEmpty())
        question.local.insert("environment", environmentRows(environment));
    auto exact = question.local;
    exact.insert("command", visibleText(command));
    exact.insert("command_complete", true);
    question.local = encodedSize(exact) <= maximumApprovalQuestionBytes
                         ? exact
                         : localProviderQuestion(question.local, command);
    return question;
}

bool fitsApprovalQuestion(const QString& title, const QJsonObject& execution) {
    // The job has no id yet. The one it gets is part of its question and has this length.
    const auto id = QUuid().toString(QUuid::WithoutBraces);
    const auto question = managedTaskQuestion(
        {{"task_id", id}, {"kind", "process"}, {"title", title}}, execution, false);
    return question.local.value("command_complete").toBool() &&
           encodedSize(question.local) <= maximumApprovalQuestionBytes;
}

ApprovalQuestion providerQuestion(QJsonObject details, const QString& cwd) {
    showProviderText(details);
    ApprovalQuestion question{details, details};
    const auto command = details.value("command");
    if (!command.isString() || command.toString().isEmpty())
        return question;
    question.outgoing.insert("command", visibleText(command.toString()));
    question.outgoing.insert("command_complete", true);
    question.local = localProviderQuestion(details, command.toString());
    if (!cwd.isEmpty())
        question.local.insert("cwd", oneLine(cwd));
    return question;
}

ApprovalQuestion toolCallQuestion(const QString& tool, const QJsonObject& input,
                                  QJsonObject details) {
    QString summary;
    for (const QString& key :
         {QStringLiteral("command"), QStringLiteral("file_path"), QStringLiteral("notebook_path"),
          QStringLiteral("url"), QStringLiteral("pattern")}) {
        const QString value = input.value(key).toString();
        if (!value.isEmpty()) {
            summary = value;
            break;
        }
    }
    const QString all = QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Indented));
    if (summary.isEmpty())
        summary = all;
    else if (input.size() > 1)
        summary = QStringLiteral("%1\n\n%2").arg(summary, all);
    summary = QStringLiteral("%1: %2").arg(tool, summary);
    showProviderText(details);
    ApprovalQuestion question{localProviderQuestion(details, summary), details};
    const auto shown = visiblePrefix(summary, outgoingToolCharacters);
    question.outgoing.insert("command", shown.text);
    question.outgoing.insert("command_complete", shown.omitted == 0);
    if (shown.omitted > 0)
        addToReason(question.outgoing, {notShown(shown.omitted), readItLocally});
    return question;
}

} // namespace faifocode::daemon
