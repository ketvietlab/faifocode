// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionQuestions.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>

namespace faifocode::attention {
namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(faifocode::attention)
};

} // namespace

QString Question::identity() const {
    QStringList parts{
        requestId, QString::number(revision), QString::number(turnSequence), askedAt, summary,
        context};
    for (const Reply& reply : replies)
        parts.append({reply.id, reply.text});
    return parts.join(u'\n');
}

Fact replyFact(const QVariantMap& conversation, const qint64 at) {
    const QVariantMap open = conversation.value(QStringLiteral("openQuestion")).toMap();
    const QString summary = open.value(QStringLiteral("summary")).toString().simplified();
    Fact fact{.kind = Kind::Reply,
              .id = QStringLiteral("reply"),
              .title =
                  summary.isEmpty() ? Text::tr("Asked you to decide before it goes on") : summary,
              .at = at};
    const auto asked =
        QDateTime::fromString(open.value(QStringLiteral("asked_at")).toString(), Qt::ISODate);
    if (asked.isValid())
        fact.at = asked.toMSecsSinceEpoch();
    fact.reference = open.value(QStringLiteral("team_decision_id")).toString();
    Question& question = fact.question;
    question.summary = summary;
    question.askedAt = open.value(QStringLiteral("asked_at")).toString();
    question.context = open.value(QStringLiteral("context")).toString();
    question.requestId = open.value(QStringLiteral("request_id")).toString();
    question.revision = open.value(QStringLiteral("revision")).toLongLong();
    question.turnSequence = open.value(QStringLiteral("turn_sequence")).toLongLong();
    question.contextRevision = open.value(QStringLiteral("expected_context_revision")).toLongLong();
    // Only a request with an identity can be answered.
    if (question.requestId.isEmpty())
        return fact;
    for (const QVariant& value : open.value(QStringLiteral("choices")).toList()) {
        const QVariantMap choice = value.toMap();
        question.replies.append({choice.value(QStringLiteral("id")).toString(),
                                 choice.value(QStringLiteral("label")).toString(),
                                 choice.value(QStringLiteral("reply")).toString(),
                                 choice.value(QStringLiteral("recommended")).toBool()});
    }
    return fact;
}

Fact decisionFact(const QString& teamId, const QString& teamName, const QJsonObject& decision,
                  const qint64 at) {
    const QString id = decision.value(QStringLiteral("id")).toString();
    QStringList detail{Text::tr("%1 decision %2").arg(teamName, id)};
    Fact fact{.kind = Kind::Decision,
              .id = QStringLiteral("team/%1/%2").arg(teamId, id),
              .reference = id,
              .teamId = teamId,
              .title = decision.value(QStringLiteral("question")).toString().simplified(),
              .at = at};
    if (const QString task = decision.value(QStringLiteral("task_id")).toString();
        !task.isEmpty()) {
        fact.question.blocks = task;
        detail.append(Text::tr("Blocks %1").arg(task));
    }
    fact.detail = detail.join(QStringLiteral(" · "));
    fact.question.summary = fact.title;
    fact.question.context = decision.value(QStringLiteral("context")).toString();
    const QString recommended = decision.value(QStringLiteral("recommended")).toString();
    for (const auto& value : decision.value(QStringLiteral("choices")).toArray()) {
        const QString choice = value.toString();
        if (choice.isEmpty())
            continue;
        const Reply reply{choice, choice, choice, choice == recommended};
        if (reply.recommended)
            fact.question.replies.prepend(reply);
        else
            fact.question.replies.append(reply);
    }
    return fact;
}

QString reasonSentence(const QString& reason) {
    static const QHash<QString, const char*> sentences{
        {QStringLiteral("pr_closed"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The pull request was closed")},
        {QStringLiteral("failure"), QT_TRANSLATE_NOOP("faifocode::attention", "The checks failed")},
        {QStringLiteral("cancelled"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The run was cancelled")},
        {QStringLiteral("timed_out"),
         QT_TRANSLATE_NOOP("faifocode::attention", "It ran past its time limit")},
        {QStringLiteral("connection_error"),
         QT_TRANSLATE_NOOP("faifocode::attention", "GitHub could not be reached")},
        {QStringLiteral("monitor_start_failed"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The watch could not start")},
        {QStringLiteral("handshake_failed"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The job could not start")},
        {QStringLiteral("spawn_failed"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The job could not start")},
        {QStringLiteral("permission_denied"),
         QT_TRANSLATE_NOOP("faifocode::attention", "Permission was not given")},
        {QStringLiteral("approval_withdrawn"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The approval was withdrawn")},
        {QStringLiteral("worktree_replaced"),
         QT_TRANSLATE_NOOP("faifocode::attention", "Its worktree was replaced")},
        {QStringLiteral("executor_lost"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The process running it was lost")},
        {QStringLiteral("daemon_restarted"),
         QT_TRANSLATE_NOOP("faifocode::attention", "FaifoEngine restarted while it ran")},
        {QStringLiteral("daemon_restart_before_launch"),
         QT_TRANSLATE_NOOP("faifocode::attention", "FaifoEngine restarted before it started")},
        {QStringLiteral("lease_expired"),
         QT_TRANSLATE_NOOP("faifocode::attention", "The process running it stopped answering")},
        {QStringLiteral("child_failed"),
         QT_TRANSLATE_NOOP("faifocode::attention", "An agent it started failed")},
    };
    static const QRegularExpression code(QStringLiteral("\\A[a-z0-9]+(_[a-z0-9]+)*\\z"));
    if (const auto found = sentences.constFind(reason); found != sentences.cend())
        return QCoreApplication::translate("faifocode::attention", found.value());
    if (!code.match(reason).hasMatch())
        return reason;
    return Text::tr("It ended for a reason this version cannot name");
}

} // namespace faifocode::attention
