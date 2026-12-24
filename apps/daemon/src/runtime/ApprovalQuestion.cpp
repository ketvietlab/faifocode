#include "runtime/ApprovalQuestion.h"

#include "cloud/CloudEventProjection.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>
#include <QUuid>

namespace faifocode::daemon {
namespace {

constexpr qsizetype reasonBytes = 16 * 1024;
constexpr qsizetype providerNameBytes = 1024;
constexpr qsizetype directoryBytes = 8 * 1024;
constexpr qsizetype environmentNameCharacters = 1000;

const QString readItLocally =
    QStringLiteral("Read all of it in FaifoCode on the computer that runs it before you allow it.");

qsizetype encodedSize(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

QString oneLine(const QString& text) { return visibleText(text, VisibleLines::Escaped); }

QString notShown(const qsizetype characters) {
    return QStringLiteral("%1 more characters are not shown here.").arg(characters);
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

// `command` holds nothing that may be secret; `hidden` says that something was taken out.
// `recordCut`: it may itself be only the start, so how much is missing is not known.
void insertRedactedCommand(QJsonObject& question, const RedactedText& command,
                           QStringList sentences, const bool recordCut = false) {
    const auto shown = visiblePrefix(command.text, outgoingCommandCharacters);
    question.insert("command", shown.text);
    const bool cut = recordCut || shown.omitted > 0;
    question.insert("command_complete", !command.hidden && !cut);
    if (command.hidden)
        sentences.append(QStringLiteral("Parts that may be secret are hidden here."));
    if (recordCut)
        sentences.append(QStringLiteral("The command may be longer than what is shown here."));
    else if (cut)
        sentences.append(notShown(shown.omitted));
    if (command.hidden || cut)
        sentences.append(readItLocally);
    addToReason(question, sentences);
}

// A command is text, or a list of arguments that is redacted before it becomes text.
RedactedText redactedCommand(const QJsonValue& command, const QJsonObject& environment = {}) {
    if (command.isString()) {
        const auto valueless = withoutValues(command.toString(), environment);
        auto redacted = redactCloudText(valueless.text);
        redacted.hidden = redacted.hidden || valueless.hidden;
        return redacted;
    }
    auto source = command;
    RedactedText redacted;
    if (command.isArray() && !environment.isEmpty()) {
        QJsonArray arguments;
        for (const auto& argument : command.toArray()) {
            const auto valueless = withoutValues(argument.toString(), environment);
            redacted.hidden = redacted.hidden || valueless.hidden;
            arguments.append(argument.isString() ? QJsonValue(valueless.text) : argument);
        }
        source = arguments;
    }
    redacted.text = commandText(redactedJson(source, redacted.hidden));
    return redacted;
}

QJsonValue processCommand(const QJsonObject& execution) {
    const auto command = execution.value("shell_command");
    return command.toString().isEmpty() ? QJsonValue(execution.value("argv").toArray()) : command;
}

// Provider text shown next to the command. Everything else in the details is an identifier.
const QStringList providerNames{QStringLiteral("server_name"), QStringLiteral("tool_title")};

void showProviderText(QJsonObject& details) {
    for (const auto& key : providerNames)
        if (details.value(key).isString())
            details.insert(key, shortVisibleLine(details.value(key).toString(), providerNameBytes));
    if (details.value("reason").isString()) {
        const auto reason =
            visiblePrefix(details.value("reason").toString(), reasonBytes, VisibleLimit::JsonBytes);
        details.insert("reason", reason.omitted > 0 ? reason.text + QChar(0x2026) : reason.text);
    }
}

void insertLocalText(QJsonObject& question, const VisiblePrefix& shown) {
    question.insert("command", shown.text);
    question.insert("command_complete", shown.omitted == 0);
    if (shown.omitted > 0)
        addToReason(question,
                    {notShown(shown.omitted),
                     QStringLiteral("It is too long to show in full. Deny it if you need to read "
                                    "all of it first.")});
}

// The provider already waits, so a command too long to show is asked about and says so.
QJsonObject localProviderQuestion(QJsonObject question, const QString& command) {
    insertLocalText(question,
                    visiblePrefix(command, maximumProviderTextBytes, VisibleLimit::JsonBytes));
    return question;
}

// A provider's question before what it will do is in it. The agent writes the reason and may
// repeat the command there, and a server names itself and its tools, so the outgoing copies of
// these are redacted as well.
struct ProviderDraft final {
    ApprovalQuestion question;
    bool hidden{false};
};
ProviderDraft providerDraft(const QJsonObject& details, const QuestionNotes& notes) {
    ProviderDraft draft{{details, details}, notes.hidden};
    for (const auto& key : providerNames + QStringList{QStringLiteral("reason")}) {
        if (!details.value(key).isString())
            continue;
        const auto redacted = redactCloudText(details.value(key).toString());
        draft.question.outgoing.insert(key, redacted.text);
        draft.hidden = draft.hidden || redacted.hidden;
    }
    showProviderText(draft.question.local);
    showProviderText(draft.question.outgoing);
    addToReason(draft.question.local, notes.local);
    return draft;
}

ApprovalQuestion withNotes(ApprovalQuestion question, const QuestionNotes& notes) {
    if (!notes.localComplete)
        question.local.insert("command_complete", false);
    // An outgoing command that is not complete already says where to read it.
    if (notes.moreLocally && question.outgoing.value("command_complete").toBool())
        addToReason(question.outgoing, {readItLocally});
    if (!notes.outgoingComplete || notes.moreLocally)
        question.outgoing.insert("command_complete", false);
    return question;
}

ApprovalQuestion askProvider(const QJsonObject& details, const QString& local,
                             RedactedText outgoing, const QuestionNotes& notes) {
    auto draft = providerDraft(details, notes);
    outgoing.hidden = outgoing.hidden || draft.hidden;
    draft.question.local = localProviderQuestion(draft.question.local, local);
    insertRedactedCommand(draft.question.outgoing, outgoing, notes.outgoing);
    return withNotes(draft.question, notes);
}

QString inputText(const QJsonValue& input) {
    if (input.isObject() || input.isArray()) {
        const auto document =
            input.isObject() ? QJsonDocument(input.toObject()) : QJsonDocument(input.toArray());
        return QString::fromUtf8(document.toJson(QJsonDocument::Indented)).trimmed();
    }
    return compactJson(input);
}

QString toolCallText(const QString& tool, const QJsonObject& input) {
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
    const QString all = inputText(input);
    if (summary.isEmpty())
        summary = all;
    else if (input.size() > 1)
        summary = QStringLiteral("%1\n\n%2").arg(summary, all);
    return QStringLiteral("%1: %2").arg(tool, summary);
}

// The same call for the outgoing copy. The name comes from the provider, like the input.
template <typename Text>
RedactedText redactedCall(const QString& tool, const QJsonValue& input, Text text) {
    auto name = redactCloudText(tool);
    const auto shown = redactedJson(input, name.hidden);
    return {text(name.text, shown), name.hidden};
}

} // namespace

QString compactJson(const QJsonValue& value) {
    // Qt writes only objects and arrays as documents.
    const auto list =
        QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
    return list.sliced(1, list.size() - 2);
}

QJsonValue redactedJson(const QJsonValue& value, bool& hidden) {
    const auto text = [&hidden](const QString& source) {
        const auto redacted = redactCloudText(source);
        hidden = hidden || redacted.hidden;
        return redacted.text;
    };
    if (value.isString())
        return text(value.toString());
    if (value.isArray()) {
        // Arguments of a command: ["--token", "..."].
        static const QRegularExpression option(QStringLiteral("\\A--?[A-Za-z][\\w-]*\\z"));
        QJsonArray items;
        bool secretNext = false;
        for (const auto& item : value.toArray()) {
            hidden = hidden || secretNext;
            items.append(secretNext ? QJsonValue(QStringLiteral("[redacted]"))
                                    : redactedJson(item, hidden));
            const auto name = item.toString();
            secretNext = !secretNext && isSecretFieldName(name) && option.match(name).hasMatch();
        }
        return items;
    }
    if (!value.isObject())
        return value;
    const auto source = value.toObject();
    // A list of headers or variables: {"name": "API_KEY", "value": "..."}.
    const bool namesSecret = isSecretFieldName(source.value("name").toString()) ||
                             isSecretFieldName(source.value("key").toString());
    QJsonObject fields;
    for (auto it = source.begin(); it != source.end(); ++it) {
        const bool secret = !it.value().isNull() && !it.value().isBool() &&
                            (isSecretFieldName(it.key()) || (namesSecret && it.key() == "value"));
        hidden = hidden || secret;
        fields.insert(text(it.key()), secret ? QJsonValue(QStringLiteral("[redacted]"))
                                             : redactedJson(it.value(), hidden));
    }
    return fields;
}

QString commandText(const QJsonValue& command) {
    return command.isString()                          ? command.toString()
           : command.isUndefined() || command.isNull() ? QString()
                                                       : compactJson(command);
}

QString shortVisibleLine(const QString& text, const qsizetype bytes) {
    const auto shown = visiblePrefix(text, bytes, VisibleLimit::JsonBytes, VisibleLines::Escaped);
    return shown.omitted > 0 ? shown.text + QChar(0x2026) : shown.text;
}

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
        insertRedactedCommand(question.outgoing, redactedCommand(text), {});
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
    insertRedactedCommand(question.outgoing, redactedCommand(outgoingCommand, environment),
                          sentences, recordCut);
    addToReason(question.local, sentences);
    if (!environment.isEmpty())
        question.local.insert("environment", environmentRows(environment));
    auto exact = question.local;
    exact.insert("command", visibleText(commandText(command)));
    exact.insert("command_complete", true);
    question.local = encodedSize(exact) <= maximumApprovalQuestionBytes
                         ? exact
                         : localProviderQuestion(question.local, commandText(command));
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

ApprovalQuestion providerQuestion(const QJsonObject& details, const QJsonValue& command,
                                  const QuestionNotes& notes, const QString& cwd) {
    auto question = askProvider(details, commandText(command), redactedCommand(command), notes);
    if (!cwd.isEmpty())
        question.local.insert("cwd", shortVisibleLine(cwd, directoryBytes));
    return question;
}

ApprovalQuestion visibleTextQuestion(const QJsonObject& details, const VisiblePrefix& local,
                                     const QString& outgoing, const QuestionNotes& notes) {
    auto draft = providerDraft(details, notes);
    insertLocalText(draft.question.local, local);
    // Visible text must not be made visible twice, so it is put in as it is.
    insertRedactedCommand(draft.question.outgoing, {{}, draft.hidden}, notes.outgoing);
    draft.question.outgoing.insert("command", outgoing);
    return withNotes(draft.question, notes);
}

ApprovalQuestion toolCallQuestion(const QString& tool, const QJsonObject& input,
                                  const QJsonObject& details) {
    const auto outgoing =
        redactedCall(tool, input, [](const QString& name, const QJsonValue& shown) {
            return toolCallText(name, shown.toObject());
        });
    return askProvider(details, toolCallText(tool, input), outgoing, {});
}

ApprovalQuestion toolInputQuestion(const QString& tool, const QJsonValue& input,
                                   const QJsonObject& details) {
    const auto text = [](const QString& name, const QJsonValue& value) {
        return name.isEmpty() ? inputText(value)
                              : QStringLiteral("%1: %2").arg(name, inputText(value));
    };
    return askProvider(details, text(tool, input), redactedCall(tool, input, text), {});
}

} // namespace faifocode::daemon
