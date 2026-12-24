#include "runtime/CodexApprovals.h"

#include "CodexServerRequests.h"
#include "cloud/CloudEventProjection.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

namespace faifocode::daemon {
namespace {

// Together at most maximumProviderTextBytes.
constexpr qsizetype fileListBytes = 32 * 1024;
constexpr qsizetype contentBytes = maximumProviderTextBytes - fileListBytes - 16;
constexpr qsizetype permissionBytes = 8 * 1024;
// Longer than any list takes: a line whose value is cut is left out and counted, because the end
// of a path can change what it names.
constexpr qsizetype listedValueBytes = 2 * fileListBytes;
constexpr qsizetype sentenceValueBytes = 4 * 1024;
constexpr qsizetype nameBytes = 1024;

// Writes provider values for one copy of the question.
struct Copy final {
    bool outgoing{false};
    bool hidden{false};

    QString raw(const QString& text) {
        if (!outgoing)
            return text;
        const auto redacted = redactCloudText(text);
        hidden = hidden || redacted.hidden;
        return redacted.text;
    }
    QString line(const QString& text, const qsizetype bytes = listedValueBytes) {
        return shortVisibleLine(raw(text), bytes);
    }
    // A value this version does not know, as Codex sent it.
    QString json(const QJsonValue& value, const qsizetype bytes = listedValueBytes) {
        return shortVisibleLine(compactJson(outgoing ? redactedJson(value, hidden) : value), bytes);
    }
};

// Adds whole lines while they fit, then only counts them.
class LineList final {
  public:
    LineList(const qsizetype limit, const bool characters)
        : left_(limit), characters_(characters) {}

    void add(const QString& line) {
        const auto size = (characters_ ? line.size() : visibleJsonBytes(line)) + 2;
        if (leftOut_ > 0 || size > left_) {
            ++leftOut_;
            return;
        }
        left_ -= size;
        lines_.append(line);
    }
    [[nodiscard]] QString text() const { return lines_.join(u'\n'); }
    [[nodiscard]] qsizetype leftOut() const { return leftOut_; }

  private:
    QStringList lines_;
    qsizetype left_;
    qsizetype leftOut_{0};
    bool characters_;
};

QString changeLabel(const QJsonValue& kind, Copy& copy) {
    const auto type = kind.isObject() ? kind.toObject().value("type") : kind;
    if (type == "add")
        return QStringLiteral("Add");
    if (type == "delete")
        return QStringLiteral("Delete");
    if (type == "update")
        return QStringLiteral("Edit");
    if (kind.isUndefined() || kind.isNull())
        return QStringLiteral("Change");
    return copy.json(kind, nameBytes);
}

// "Edit /path", and under it where the file moves to.
QString changeLine(const QJsonObject& change, Copy& copy) {
    const auto path = change.value("path").toString();
    const auto moved = change.value("kind").toObject().value("move_path").toString();
    auto line = QStringLiteral("%1 %2").arg(
        changeLabel(change.value("kind"), copy),
        path.isEmpty() ? QStringLiteral("(a file Codex does not name)") : copy.line(path));
    if (!moved.isEmpty())
        line += QStringLiteral("\n  and move it to %1").arg(copy.line(moved));
    return line;
}

// What changes in each file, indented so that it cannot pass for the heading of another one.
VisiblePrefix changeContents(const QJsonArray& changes) {
    VisiblePrefix contents;
    qsizetype left = contentBytes;
    const auto add = [&](const QString& visible) {
        const auto size = visibleJsonBytes(visible);
        if (contents.omitted > 0 || size > left)
            return false;
        left -= size;
        contents.text += visible;
        return true;
    };
    Copy copy;
    for (const auto& value : changes) {
        const auto change = value.toObject();
        const auto diff = change.value("diff").toString();
        const bool named = add(changeLine(change, copy) + QStringLiteral(":\n"));
        if (diff.isEmpty()) {
            if (named)
                (void)add(QStringLiteral("  (Codex sent no content)\n\n"));
            continue;
        }
        if (!named) {
            contents.omitted += diff.size();
            continue;
        }
        for (qsizetype start = 0; start < diff.size();) {
            auto end = diff.indexOf(u'\n', start);
            if (end < 0)
                end = diff.size();
            const auto line = QStringView(diff).sliced(start, end - start);
            // Room for the indentation and the line break.
            const auto shown =
                visiblePrefix(line, std::max<qsizetype>(0, left - 4), VisibleLimit::JsonBytes);
            const bool added = add(QStringLiteral("  ") + shown.text + u'\n');
            if (!added || shown.omitted > 0) {
                contents.omitted = std::max<qsizetype>(
                    1, diff.size() - end + (added ? shown.omitted : line.size()));
                break;
            }
            start = end + 1;
        }
        (void)add(QStringLiteral("\n"));
    }
    while (contents.text.endsWith(u'\n'))
        contents.text.chop(1);
    return contents;
}

QString permissionPath(const QJsonValue& path, Copy& copy) {
    const auto object = path.toObject();
    const auto type = object.value("type");
    if (path.isString())
        return copy.line(path.toString());
    if (type == "path" && object.value("path").isString())
        return copy.line(object.value("path").toString());
    if (type == "glob_pattern" && object.value("pattern").isString())
        return QStringLiteral("everything that matches %1")
            .arg(copy.line(object.value("pattern").toString()));
    if (type == "special") {
        const auto special = object.value("value").toObject();
        const auto kind = special.value("kind");
        const auto subpath = special.value("subpath").toString();
        if (kind == "root")
            return QStringLiteral("every file on the computer");
        if (kind == "tmpdir" || kind == "slash_tmp")
            return QStringLiteral("the folder for temporary files");
        if (kind == "project_roots")
            return subpath.isEmpty()
                       ? QStringLiteral("the project folders")
                       : QStringLiteral("%1 in the project folders").arg(copy.line(subpath));
    }
    return copy.json(path);
}

// One line for each permission. What this version does not know is written as Codex sent it.
QStringList permissionLines(const QJsonObject& permissions, Copy& copy) {
    QStringList lines;
    const auto unknown = [&](const QString& key, const QJsonValue& value) {
        if (value.isNull())
            return;
        // With its name, which may be what says that the value is secret.
        const QJsonObject field{{key, value}};
        const auto shown = copy.outgoing ? redactedJson(field, copy.hidden).toObject() : field;
        lines.append(
            QStringLiteral("- %1: %2")
                .arg(copy.line(shown.begin().key(), nameBytes), copy.json(shown.begin().value())));
    };
    const auto access = [&](const QJsonValue& mode, const QString& path) {
        lines.append(mode == "read"    ? QStringLiteral("- read %1").arg(path)
                     : mode == "write" ? QStringLiteral("- change %1").arg(path)
                     : mode == "deny"
                         ? QStringLiteral("- no access to %1").arg(path)
                         : QStringLiteral("- %1 %2").arg(copy.json(mode, nameBytes), path));
    };
    for (auto it = permissions.begin(); it != permissions.end(); ++it) {
        if (it.key() == "network" && it.value().toObject().value("enabled").isBool()) {
            lines.append(it.value().toObject().value("enabled").toBool()
                             ? QStringLiteral("- use the network")
                             : QStringLiteral("- no use of the network"));
            continue;
        }
        if (it.key() == "network" && it.value().isObject() &&
            it.value().toObject().value("enabled").isNull())
            continue;
        if (it.key() != "fileSystem" || !it.value().isObject()) {
            unknown(it.key(), it.value());
            continue;
        }
        const auto files = it.value().toObject();
        // `entries` replaces the older `read` and `write`, which then repeat a part of it.
        const auto entries = files.value("entries").toArray();
        for (const auto& value : entries)
            access(value.toObject().value("access"),
                   permissionPath(value.toObject().value("path"), copy));
        for (auto field = files.begin(); field != files.end(); ++field) {
            const bool older = field.key() == "read" || field.key() == "write";
            if (older && entries.isEmpty())
                for (const auto& path : field.value().toArray())
                    access(field.key(), permissionPath(path, copy));
            else if (!older && field.key() != "entries")
                unknown(field.key(), field.value());
        }
    }
    return lines;
}

void addPermissions(QuestionNotes& notes, const QJsonValue& permissions) {
    if (permissions.isUndefined() || permissions.isNull())
        return;
    const auto write = [&](Copy copy, QStringList& sentences) {
        LineList list(permissionBytes, false);
        const auto lines = permissions.isObject()
                               ? permissionLines(permissions.toObject(), copy)
                               : QStringList{QStringLiteral("- %1").arg(copy.json(permissions))};
        for (const auto& line : lines)
            list.add(line);
        if (!lines.isEmpty())
            sentences.append(
                QStringLiteral("It also asks for these permissions:\n%1").arg(list.text()));
        if (list.leftOut() > 0) {
            sentences.append(
                QStringLiteral("%1 more permissions are not listed here.").arg(list.leftOut()));
        }
        notes.hidden = notes.hidden || copy.hidden;
        return list.leftOut() == 0;
    };
    // Both have the same room, so one does not show more than the other.
    if (!write({false}, notes.local))
        notes.localComplete = false;
    if (!write({true}, notes.outgoing))
        notes.outgoingComplete = false;
}

// A sentence with provider text in it, for each copy. `value` writes that text with Copy::raw(),
// one provider value at a time.
template <typename Value, typename Sentence>
void addSentence(QuestionNotes& notes, Value value, Sentence sentence) {
    Copy local;
    Copy outgoing{true};
    const auto shown = shortVisibleLine(value(local), sentenceValueBytes);
    notes.local.append(sentence(shown));
    notes.outgoing.append(sentence(shortVisibleLine(value(outgoing), sentenceValueBytes)));
    notes.hidden = notes.hidden || outgoing.hidden;
    if (shown.endsWith(QChar(0x2026)))
        notes.localComplete = notes.outgoingComplete = false;
}

// Input for a terminal that already runs, which Codex writes as a command:
// write_stdin --session-id 12 'the input'
void addTerminalInput(QuestionNotes& notes, const QString& command, const QString& cwd) {
    static const QRegularExpression call(
        QStringLiteral("\\Awrite_stdin --session-id ([0-9]{1,20}) (?=.)"),
        QRegularExpression::DotMatchesEverythingOption);
    const auto match = call.match(command);
    if (match.hasMatch())
        notes.add(QStringLiteral("This types into terminal %1, which is already running. What it "
                                 "types comes after that number. Codex does not say here what "
                                 "runs in that terminal.")
                      .arg(match.captured(1)));
    else if (command.isEmpty())
        notes.addUnknown(QStringLiteral("This types into a terminal that is already running. Codex "
                                        "did not say which terminal, or what it types."));
    else
        notes.addUnknown(QStringLiteral("This types into a terminal that is already running. "
                                        "FaifoCode cannot tell which one from what Codex sent."));
    if (!cwd.isEmpty())
        notes.local.append(QStringLiteral("That terminal was started in %1.")
                               .arg(Copy{}.line(cwd, sentenceValueBytes)));
}

QJsonObject itemDetails(const QString& type, const QJsonObject& params) {
    return {{"request_type", type},
            {"item_id", params.value("itemId").toString()},
            {"reason", params.value("reason").toString()}};
}

QString moreFiles(const qsizetype count) {
    return QStringLiteral("%1 more files are not listed here.").arg(count);
}

} // namespace

ProposedChanges proposedChanges(const QJsonArray& changes) {
    ProposedChanges proposed;
    Copy local;
    Copy outgoing{true};
    LineList files(fileListBytes, false);
    LineList outgoingFiles(outgoingCommandCharacters, true);
    for (const auto& value : changes) {
        files.add(changeLine(value.toObject(), local));
        outgoingFiles.add(changeLine(value.toObject(), outgoing));
    }
    proposed.files = files.text();
    proposed.filesLeftOut = files.leftOut();
    proposed.outgoingFiles = outgoingFiles.text();
    proposed.outgoingFilesLeftOut = outgoingFiles.leftOut();
    proposed.hidden = outgoing.hidden;
    proposed.contents = changeContents(changes);
    return proposed;
}

void CodexFileChanges::note(const QString& method, const QJsonObject& params) {
    if (method == QStringLiteral("item/fileChange/patchUpdated")) {
        keep(params.value("itemId").toString(), params.value("changes").toArray());
        return;
    }
    const auto item = params.value("item").toObject();
    if (item.value("type") != "fileChange")
        return;
    if (method == QStringLiteral("item/started"))
        keep(item.value("id").toString(), item.value("changes").toArray());
    else if (method == QStringLiteral("item/completed"))
        forget(item.value("id").toString());
}

void CodexFileChanges::keep(const QString& itemId, const QJsonArray& changes) {
    // The latest word counts, also when it no longer names any file.
    forget(itemId);
    if (itemId.isEmpty() || changes.isEmpty())
        return;
    items_.insert(itemId, proposedChanges(changes));
    order_.append(itemId);
    if (order_.size() > maximumItems)
        items_.remove(order_.takeFirst());
    if (order_.size() > itemsWithContents) {
        auto& older = items_[order_.at(order_.size() - 1 - itemsWithContents)];
        older.contents = {};
        older.contentsKept = false;
    }
}

void CodexFileChanges::forget(const QString& itemId) {
    if (items_.remove(itemId))
        order_.removeOne(itemId);
}

void CodexFileChanges::clear() {
    items_.clear();
    order_.clear();
}

ApprovalQuestion codexCommandQuestion(const QJsonObject& params) {
    const auto command = params.value("command"); // a list of arguments from older versions
    auto cwd = params.value("cwd").toString();
    const auto kind = params.value("kind").toString();
    const auto network = params.value("networkApprovalContext").toObject();
    QuestionNotes notes;
    if (!network.isEmpty()) {
        const auto target = [&network](Copy& copy) {
            const auto host = network.value("host").toString();
            const auto protocol = network.value("protocol").toString();
            return (host.isEmpty() ? QStringLiteral("a host that Codex does not name")
                                   : copy.raw(host)) +
                   (protocol.isEmpty() ? QString{}
                                       : QStringLiteral(" (%1)").arg(copy.raw(protocol)));
        };
        addSentence(notes, target, [](const QString& shown) {
            return QStringLiteral("It asks to connect to %1.").arg(shown);
        });
    }
    if (kind == QStringLiteral("writeStdin")) {
        addTerminalInput(notes, commandText(command), cwd);
        cwd.clear(); // where the terminal started, not where the input takes effect
    } else {
        if (!kind.isEmpty() && kind != QStringLiteral("command"))
            addSentence(
                notes, [&](Copy& copy) { return copy.raw(kind); },
                [](const QString& shown) {
                    return QStringLiteral("Codex calls this request \"%1\", which this version of "
                                          "FaifoCode does not know.")
                        .arg(shown);
                });
        if (commandText(command).isEmpty())
            notes.addUnknown(
                network.isEmpty()
                    ? QStringLiteral("Codex did not say which command it wants to run.")
                    : QStringLiteral("Codex did not say which command needs this."));
    }
    addPermissions(notes, params.value("additionalPermissions"));
    return providerQuestion(itemDetails(QStringLiteral("command"), params), command, notes, cwd);
}

ApprovalQuestion codexFileChangeQuestion(const QJsonObject& params,
                                         const CodexFileChanges& changes) {
    const auto proposed = changes.find(params.value("itemId").toString());
    QuestionNotes notes;
    if (const auto root = params.value("grantRoot").toString(); !root.isEmpty())
        addSentence(
            notes, [&](Copy& copy) { return copy.raw(root); },
            [](const QString& shown) {
                return QStringLiteral(
                           "It also asks to change any file in %1 until this conversation "
                           "ends.")
                    .arg(shown);
            });
    if (proposed.files.isEmpty() && proposed.filesLeftOut == 0) {
        notes.addUnknown(QStringLiteral("Codex has not said which files it wants to change."));
        return visibleTextQuestion(itemDetails(QStringLiteral("file_change"), params), {}, {},
                                   notes);
    }
    if (proposed.filesLeftOut > 0) {
        notes.local.append(moreFiles(proposed.filesLeftOut));
        notes.localComplete = false;
    }
    if (proposed.outgoingFilesLeftOut > 0)
        notes.outgoing.append(moreFiles(proposed.outgoingFilesLeftOut));
    if (!proposed.contentsKept) {
        notes.local.append(QStringLiteral("What changes in these files is no longer in memory, so "
                                          "it is not shown."));
        notes.localComplete = false;
    }
    notes.outgoing.append(QStringLiteral("What changes in these files is not shown here."));
    notes.moreLocally = true;
    notes.hidden = notes.hidden || proposed.hidden;
    auto local = proposed.contents;
    local.text = local.text.isEmpty() ? proposed.files
                                      : proposed.files + QStringLiteral("\n\n") + local.text;
    return visibleTextQuestion(itemDetails(QStringLiteral("file_change"), params), local,
                               proposed.outgoingFiles, notes);
}

ApprovalQuestion codexToolQuestion(const QJsonObject& params) {
    const auto details = codex_requests::mcpToolApprovalDetails(params);
    const auto meta = params.value("_meta").toObject();
    // Codex 0.154.0 sends no name; its message has it.
    const auto name = meta.value("tool_name").toString(meta.value("tool_title").toString());
    const auto input = meta.value("tool_params");
    if (!input.isUndefined())
        return toolInputQuestion(name, input, details);
    QuestionNotes notes;
    notes.addUnknown(
        QStringLiteral("Codex did not say what input this tool gets. It may get none."));
    return providerQuestion(details, name, notes);
}

} // namespace faifocode::daemon
