#!/usr/bin/env python3
"""Aggregate what agent team turns cost, from a daemon journal opened read-only.

    python3 benchmarks/team-usage-report.py <journal.sqlite3> [--since ISO] [--split ISO]...

Each --split starts a new period (A, B, C, ...) so a change can be read before and after.
Prints counts, token sums and estimated cost only: no message text, team name or
conversation id leaves the journal. Calls no provider.
"""
import argparse
import collections
import datetime
import json
import sqlite3
import statistics
import sys
import urllib.parse

CLAUDE = ("cacheCreationInputTokens", "cacheReadInputTokens", "inputTokens", "outputTokens",
          "estimatedCostUsd")
CODEX = ("inputTokens", "cachedInputTokens", "outputTokens")
LOW_OUTPUT = 400  # output tokens under which an automatic turn did little
COLD_CONTEXT = 50000  # the size from which a thread's cold cache is worth a reset
DOUBLE_WAKE_SECONDS = 10

TURNS = """
select session_id, event_type, sent_at,
 case event_type
  when 'user.message' then json_object('origin', json_extract(payload, '$.origin'),
     'kinds', (select group_concat(json_extract(value, '$.kind'))
               from json_each(payload, '$.agent_messages')))
  when 'session.context_reset' then json_object('reason', json_extract(payload, '$.reason'))
  else payload end
from replay_events
where session_id in (select session_id from team_members)
  and event_type in ('user.message', 'usage.session', 'usage.context', 'turn.completed',
                     'session.context_reset', 'runtime.stopped')
order by session_id, generation, cursor
"""


def open_journal(path):
    return sqlite3.connect("file:" + urllib.parse.quote(path) + "?mode=ro", uri=True)


def parse_time(text):
    return datetime.datetime.strptime(text[:19], "%Y-%m-%dT%H:%M:%S")


def quantile(values, share):
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * share))] if values else 0


def add_delta(total, previous, now, fields):
    """Usage counters are cumulative; a counter that drops means the process restarted."""
    restarted = previous is None or any(now.get(f, 0) < previous.get(f, 0) for f in fields)
    for f in fields:
        total[f] += now.get(f, 0) - (0 if restarted else previous.get(f, 0))


def read_turns(db, since):
    roles = {}
    for (document,) in db.execute("select document from teams"):
        for member in json.loads(document).get("members", []):
            roles[member["session_id"]] = member["role"]
    turns, resets = [], collections.Counter()
    turn, last_claude, last_codex = None, {}, {}
    # Every event is read, also those before `since`: the counters are cumulative, so the
    # first reported turn of a process needs the last count before it to subtract.
    for session, kind, at, payload in db.execute(TURNS):
        data = json.loads(payload) if payload else {}
        role = roles.get(session, "?")
        if kind == "user.message":
            turn = dict(session=session, at=at, role=role, auto=data.get("origin") == "agent",
                        kinds=tuple(sorted(set((data.get("kinds") or "").split(",")) - {""})),
                        provider=None, context=0, requests=0, end=None,
                        claude=dict.fromkeys(CLAUDE, 0), codex=dict.fromkeys(CODEX, 0))
            if at >= since:
                turns.append(turn)
        elif kind == "session.context_reset":
            if at < since:
                continue
            resets[(at, role, data.get("reason") or "?")] += 1
        elif turn is None or turn["session"] != session:
            continue
        elif kind == "usage.session":
            if "cacheReadInputTokens" in data:
                turn["provider"] = "claude"
                add_delta(turn["claude"], last_claude.get(session), data, CLAUDE)
                last_claude[session] = data
        elif kind == "usage.context":
            usage = data.get("tokenUsage", {})
            turn["context"] = usage.get("last", {}).get("totalTokens", turn["context"])
            total = usage.get("total")
            if total and "inputTokens" in total:
                turn["provider"] = "codex"
                turn["requests"] += 1
                add_delta(turn["codex"], last_codex.get(session), total, CODEX)
                last_codex[session] = total
        else:
            turn["end"] = at
    return turns, resets


def output_tokens(turn):
    return turn[turn["provider"]]["outputTokens"]


def report_turns(turns, resets, period):
    groups = collections.defaultdict(list)
    for turn in turns:
        if turn["provider"]:
            groups[(period(turn["at"]), turn["provider"], turn["role"])].append(turn)
    print("== turns per period, provider and role")
    for key in sorted(groups):
        group = groups[key]
        auto = [t for t in group if t["auto"]]
        context = [t["context"] for t in group if t["context"]]
        line = "%s %-6s %-9s turns %5d auto %3.0f%% context p50/p90 %4.0fk/%4.0fk" % (
            key + (len(group), 100 * len(auto) / len(group), quantile(context, .5) / 1e3,
                   quantile(context, .9) / 1e3))
        if key[1] == "claude":
            cost = [t["claude"]["estimatedCostUsd"] for t in group]
            line += " | $/turn mean %.2f p50 %.2f, cache read %.0fk write %.1fk, out %.0f" % (
                statistics.mean(cost), quantile(cost, .5),
                statistics.mean(t["claude"]["cacheReadInputTokens"] for t in group) / 1e3,
                statistics.mean(t["claude"]["cacheCreationInputTokens"] for t in group) / 1e3,
                statistics.mean(t["claude"]["outputTokens"] for t in group))
        else:
            line += " | input/turn %.0fk uncached %.1fk, out %.0f, requests %.1f" % (
                statistics.mean(t["codex"]["inputTokens"] for t in group) / 1e3,
                statistics.mean(t["codex"]["inputTokens"] - t["codex"]["cachedInputTokens"]
                                for t in group) / 1e3,
                statistics.mean(t["codex"]["outputTokens"] for t in group),
                statistics.mean(t["requests"] for t in group))
        print(line)

    print("\n== automatic leader turns by what started them")
    started = collections.defaultdict(collections.Counter)
    for turn in turns:
        if turn["role"] == "leader" and turn["auto"]:
            started[period(turn["at"])]["+".join(turn["kinds"]) or "?"] += 1
    for name in sorted(started):
        total = sum(started[name].values())
        print(name, total, "; ".join("%s %d (%.0f%%)" % (k, n, 100 * n / total)
                                     for k, n in started[name].most_common(8)))

    print("\n== turns by role, and automatic turns per team day")
    for name in sorted({period(t["at"]) for t in turns}):
        mine = [t for t in turns if period(t["at"]) == name]
        by_role = collections.Counter(t["role"] for t in mine)
        days = len({t["at"][:10] for t in mine})
        print("%s leader %d developer %d reviewer %d, leader per developer turn %.2f, "
              "automatic per day %.0f" % (
                  name, by_role["leader"], by_role["developer"], by_role["reviewer"],
                  by_role["leader"] / max(1, by_role["developer"]),
                  sum(t["auto"] for t in mine) / max(1, days)))

    by_session = collections.defaultdict(list)
    for turn in turns:
        by_session[turn["session"]].append(turn)
    double, double_cost = collections.Counter(), collections.Counter()
    cold = collections.defaultdict(list)
    low = collections.defaultdict(list)
    for session_turns in by_session.values():
        session_turns.sort(key=lambda t: t["at"])
        for before, turn in zip([None] + session_turns, session_turns):
            name = period(turn["at"])
            gap = None
            if before and before["end"]:
                gap = (parse_time(turn["at"]) - parse_time(before["end"])).total_seconds()
            if (turn["role"] == "leader" and turn["kinds"] == ("digest",) and before
                    and before["auto"] and "digest" not in before["kinds"]
                    and gap is not None and gap <= DOUBLE_WAKE_SECONDS):
                double[name] += 1
                double_cost[name] += turn["claude"]["estimatedCostUsd"]
            written = turn["claude"]["cacheCreationInputTokens"]
            if turn["context"] >= COLD_CONTEXT and written >= turn["context"] / 2:
                cold[(name, turn["role"])].append((written, turn["claude"]["estimatedCostUsd"]))
            if turn["auto"] and turn["provider"] and output_tokens(turn) < LOW_OUTPUT:
                low[(name, turn["role"], turn["provider"])].append(turn)

    print("\n== digest turns starting within %d s of another automatic leader turn"
          % DOUBLE_WAKE_SECONDS)
    for name in sorted(double):
        print("%s %d (Claude $%.1f)" % (name, double[name], double_cost[name]))
    print("\n== Claude turns that wrote at least half of a context of %d tokens or more"
          % COLD_CONTEXT)
    for key in sorted(cold):
        print("%s %-9s %4d turns, cache write %.1fM, $%.0f" % (
            key + (len(cold[key]), sum(c[0] for c in cold[key]) / 1e6,
                   sum(c[1] for c in cold[key]))))
    print("\n== automatic turns under %d output tokens" % LOW_OUTPUT)
    for key in sorted(low):
        of = sum(t["auto"] for t in groups[(key[0], key[2], key[1])])
        first = collections.Counter(t["kinds"][0] if t["kinds"] else "?" for t in low[key])
        print("%s %-9s %-6s %4d (%.0f%% of automatic) %s" % (
            key + (len(low[key]), 100 * len(low[key]) / max(1, of),
                   ", ".join("%s %d" % kn for kn in first.most_common(4)))))
    print("\n== context resets by reason")
    by_reason = collections.Counter()
    for (at, role, reason), count in resets.items():
        by_reason[(period(at), role, reason)] += count
    for key in sorted(by_reason):
        print("%s %-9s %-13s %d" % (key + (by_reason[key],)))


def report_rounds(db):
    """Review passes per reviewed task against the team's limit, over the whole journal."""
    rounds = collections.defaultdict(collections.Counter)
    asked = collections.Counter()
    for (document,) in db.execute("select document from teams"):
        team = json.loads(document)
        limit = team.get("max_rounds") or 0
        for task in team.get("tasks", []):
            if task.get("round", 0):
                rounds[limit][min(task["round"], 8)] += 1
            for entry in task.get("history", []):
                if entry.get("kind") in ("review_arbitrated", "findings_resolved",
                                         "review_pass_asked", "review_pass_declined"):
                    asked[entry["kind"]] += 1
    print("\n== review passes per reviewed task, by the team's limit (8 stands for 8 or more)")
    for limit in sorted(rounds):
        count = sum(rounds[limit].values())
        over = sum(n for r, n in rounds[limit].items() if r > limit)
        mean = sum(r * n for r, n in rounds[limit].items()) / count
        print("limit %d: %d tasks, %d over the limit (%.0f%%), mean %.2f, %s" % (
            limit, count, over, 100 * over / count, mean, dict(sorted(rounds[limit].items()))))
    print("arbitration history entries:", dict(asked))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("journal", help="path of the daemon's journal.sqlite3")
    parser.add_argument("--since", default="", help="report only turns that started at or after this UTC time")
    parser.add_argument("--split", action="append", default=[],
                        help="UTC time at which the next period starts; repeat for more")
    arguments = parser.parse_args()
    splits = sorted(arguments.split)

    def period(at):
        return chr(ord("A") + sum(at >= split for split in splits))

    try:
        db = open_journal(arguments.journal)
        turns, resets = read_turns(db, arguments.since)
    except sqlite3.Error as error:
        sys.exit("Cannot read %s: %s" % (arguments.journal, error))
    if not turns:
        sys.exit("No team turns in this journal.")
    print("%d team turns, %s to %s" % (len(turns), min(t["at"] for t in turns)[:19],
                                         max(t["at"] for t in turns)[:19]))
    report_turns(turns, resets, period)
    report_rounds(db)


if __name__ == "__main__":
    main()
