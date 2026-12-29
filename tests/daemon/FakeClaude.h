#pragma once

#include "ScriptFixture.h"

#include <QFile>
#include <QString>

inline bool writeFakeClaude(const QString& path, const QString& logPath) {
    QFile script(path);
    if (!script.open(QIODevice::WriteOnly)) {
        return false;
    }
    QString escapedLog = logPath;
    escapedLog.replace('\\', "\\\\");
    escapedLog.replace('\'', "\\'");
    // MSVC rejects a literal over 16380 bytes (C2026): keep each piece under 12000.
    const QString source = QString::fromUtf8(R"PY(#!/usr/bin/env python3
import hashlib, json, os, sys, threading, time

log_path = '%1'
turns = 0
lock = threading.Lock()

def safe_setup(params):
    value=json.loads(json.dumps(params))
    value.pop('managedTransportEpoch',None)
    for server in value.get('mcpServers',{}).values():
        for key in ('FAIFOCODE_AGENT_MUTATION_TOKEN','FAIFOCODE_AGENT_TRANSPORT_EPOCH'):
            if key in server.get('env',{}): server['env'][key]='[redacted]'
    return value

def emit(value):
    with lock:
        print(json.dumps(value), flush=True)

def log(value):
    # newline='\n': Windows would otherwise turn every newline of a logged prompt into CRLF.
    with open(log_path, 'a', encoding='utf-8', newline='\n') as output:
        output.write(value + '\n')

log('args:' + json.dumps(sys.argv[1:]))
if os.environ.get('FAIFOCODE_CLAUDE_PAIR'):
    log('pair:' + os.environ['FAIFOCODE_CLAUDE_PAIR'])
    log('program:' + os.environ.get('FAIFOCODE_CLAUDE_EXECUTABLE', ''))

# Sessions whose next size the sidecar would mark as read after a compaction.
compacted_sessions = set()

def usage_payload(session_id, tokens, window):
    payload = {'tokenUsage': {'last': {'totalTokens': tokens}, 'modelContextWindow': window}}
    # A test may have a probe started before the compaction answer after it.
    if session_id in compacted_sessions and not os.path.exists(log_path + '.stale-reading'):
        compacted_sessions.remove(session_id)
        payload['after_compaction'] = True
    return payload

def finish(session_id, turn_id, thread_id, text='finished', context=85000, cache_ttl=None,
           terminal_usage=False, native=False, status='completed', background=False):
    item_id = 'claude-answer-' + turn_id
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'turn.started',
        'payload': {'turn_id': turn_id, 'thread_id': thread_id}}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'item.started',
        'payload': {'item_id': item_id, 'item_type': 'agentMessage',
                    'item': {'id': item_id, 'type': 'agentMessage', 'text': '',
                             'status': 'inProgress'}}}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'assistant.delta',
        'payload': {'item_id': item_id, 'delta': text}}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'item.completed',
        'payload': {'item_id': item_id, 'item_type': 'agentMessage', 'text': text,
                    'item': {'id': item_id, 'type': 'agentMessage', 'text': text,
                             'status': 'completed'}}}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'usage.session',
        'payload': {'mode': 'api_key', 'budgetUsd': 5, 'estimatedCostUsd': 12.5,
                    'inputTokens': 200, 'outputTokens': -1, 'raw_private': 'must-not-journal'}}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'usage.context',
        'payload': usage_payload(session_id, context, 200000)}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'usage.limits',
        'payload': {'limits': [
            {'id': 'five_hour', 'label': 'Session', 'usedPercent': 41.5, 'resetsAt': 1790000000},
            {'id': 'over', 'label': 'Over', 'usedPercent': 140, 'resetsAt': 1790000000},
            {'id': '', 'label': 'Nameless', 'usedPercent': 5, 'resetsAt': 1790000000},
            {'id': 'unknown', 'label': 'Unknown', 'usedPercent': None, 'resetsAt': 1790000000}]}}})
    if native:
        compacted_sessions.add(session_id)
        item = {'id': turn_id + '-native', 'type': 'contextCompaction'}
        emit({'method': 'event', 'params': {'sessionId': session_id, 'type': 'item.completed',
            'payload': {'turn_id': turn_id, 'item_id': item['id'], 'item': item}}})
    if background:
        emit({'method': 'event', 'params': {'sessionId': session_id, 'type': 'tasks.changed',
            'payload': {'tasks': [{'task_id': 'busy', 'kind': 'shell',
                'status': 'running', 'title': 'Fixture job'}]}}})
    completed = {'status': status, 'thread_id': thread_id, 'turn_id': turn_id}
    if terminal_usage:
        completed['context_tokens'] = context
    if cache_ttl:
        completed['cache_ttl'] = cache_ttl
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'turn.completed', 'payload': completed}})

# ADR 0139: the sidecar's answer to the daemon's /compact.
def compact(session_id, turn_id, thread_id):
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'turn.started',
        'payload': {'turn_id': turn_id, 'thread_id': thread_id}}})
    if os.path.exists(log_path + '.hold-compact'):
        hanging[session_id] = turn_id
        return
    # A history with nothing to compact succeeds without a compact boundary.
    if not os.path.exists(log_path + '.noop-compact'):
        compacted_sessions.add(session_id)
        item = {'id': turn_id + '-compact', 'type': 'contextCompaction'}
        emit({'method': 'event', 'params': {
            'sessionId': session_id, 'type': 'item.completed',
            'payload': {'turn_id': turn_id, 'item_id': item['id'],
                        'item_type': 'contextCompaction', 'item': item}}})
    # A test may say what size the compaction leaves.
    size = 20000
    if os.path.exists(log_path + '.compact-size'):
        with open(log_path + '.compact-size', encoding='utf-8') as source:
            size = int(source.read())
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'usage.context',
        'payload': usage_payload(session_id, size, 1000000)}})
    emit({'method': 'event', 'params': {
        'sessionId': session_id, 'type': 'turn.completed',
        'payload': {'status': 'completed', 'thread_id': thread_id}}})

waiting = {}
hanging = {}

for line in sys.stdin:
    message = json.loads(line)
    method = message.get('method')
    message_id = message.get('id')
    params = message.get('params') or {}
    if method is None and message_id in waiting:
        log('permission:' + json.dumps(message.get('result') or message.get('error')))
        finish(*waiting.pop(message_id))
        continue
    if method == 'initialize':
        emit({'id': message_id, 'result': {'sdk': False}})
    elif method == 'model/list':
        models = [
            {'model': 'sonnet', 'displayName': 'Claude Sonnet', 'hidden': False,
             'provider': 'claude', 'defaultReasoningEffort': 'medium',
             'supportedReasoningEfforts': [{'reasoningEffort': 'low'},
                                           {'reasoningEffort': 'medium'},
                                           {'reasoningEffort': 'high'}]},
            {'model': 'opus', 'displayName': 'Claude Opus', 'hidden': False,
             'provider': 'claude', 'defaultReasoningEffort': 'high',
             'supportedReasoningEfforts': [{'reasoningEffort': 'low'},
                                           {'reasoningEffort': 'medium'},
                                           {'reasoningEffort': 'high'}]},
            {'model': 'claude-opus-4-6', 'displayName': 'Claude Opus 4.6', 'hidden': False,
             'provider': 'claude', 'defaultReasoningEffort': 'high',
             'supportedReasoningEfforts': [{'reasoningEffort': 'low'},
                                           {'reasoningEffort': 'medium'},
                                           {'reasoningEffort': 'high'},
                                           {'reasoningEffort': 'xhigh'},
                                           {'reasoningEffort': 'max'}]}]
        emit({'id': message_id, 'result': {'data': models}})
)PY"
                                             R"PY(    elif method == 'turn/start':
        if 'fail-start' in params.get('prompt', ''):
            # The SDK refuses the turn before it starts; nothing is logged for it.
            emit({'id': message_id, 'error': {'message': 'synthetic SDK unavailable'}})
            continue
        log('setup:' + json.dumps(safe_setup(params)))
        log('browser:' + json.dumps(safe_setup(params).get('mcpServers')))
        log('policy:' + json.dumps({'instructions': params.get('browserInstructions'), 'prompt': params.get('prompt'), 'images': params.get('images')}))
        turns += 1
        session_id = params.get('sessionId')
        turn_id = 'claude-turn-' + str(turns)
        thread_id = params.get('resume') or ('claude-thread-' + str(turns))
        log('turn:' + session_id + ':' + params.get('prompt', ''))
        result={'turn': {'id': turn_id}, 'thread': {'id': thread_id}}
        if params.get('managedTransportEpoch'):
            result['managedTransportEpoch']=params['managedTransportEpoch']
        if params.get('compact') and os.path.exists(log_path + '.held-start-compact'):
            # The turn is answered and started once the test makes the file; it then runs until
            # stopped.
            log('compact:' + session_id)
            def held_compact(message_id=message_id, result=result, session_id=session_id,
                             turn_id=turn_id, thread_id=thread_id):
                while not os.path.exists(log_path + '.start'):
                    time.sleep(0.01)
                hanging[session_id] = turn_id
                emit({'id': message_id, 'result': result})
                emit({'method': 'event', 'params': {
                    'sessionId': session_id, 'type': 'turn.started',
                    'payload': {'turn_id': turn_id, 'thread_id': thread_id}}})
            threading.Thread(target=held_compact, daemon=True).start()
            continue
        emit({'id': message_id, 'result': result})
        params['prompt'] = params.get('prompt', '').split('\n\n<faifocode_response_preferences>')[0]
        if params.get('compact'):
            log('compact:' + session_id + ':' + params.get('prompt', '') + ':' +
                str(params.get('resume')))
            if os.path.exists(log_path + '.fail-compact'):
                emit({'method': 'event', 'params': {'sessionId': session_id, 'type': 'runtime.error',
                    'payload': {'message': 'Fixture compaction failed'}}})
                emit({'method': 'event', 'params': {'sessionId': session_id, 'type': 'turn.completed',
                    'payload': {'status': 'failed', 'thread_id': thread_id, 'turn_id': turn_id}}})
            else:
                compact(session_id, turn_id, thread_id)
        elif ('hands this conversation over' in params.get('prompt', '') and
              os.path.exists(log_path + '.hold-handover')):
            # A test may have the provider compact during the turn that writes the note.
            if os.path.exists(log_path + '.compact-handover'):
                emit({'method': 'event', 'params': {
                    'sessionId': session_id, 'type': 'item.completed',
                    'payload': {'turn_id': turn_id, 'item_id': turn_id + '-compact',
                                'item_type': 'contextCompaction',
                                'item': {'id': turn_id + '-compact',
                                         'type': 'contextCompaction'}}}})
                emit({'method': 'event', 'params': {
                    'sessionId': session_id, 'type': 'usage.context',
                    'payload': {'tokenUsage': {'last': {'totalTokens': 90000},
                                               'modelContextWindow': 1000000}}}})
            # A leader's handover turn runs until the test says how it ends, or it is stopped.
            hanging[session_id] = turn_id
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'turn.started',
                'payload': {'turn_id': turn_id, 'thread_id': thread_id}}})
            def held_handover(session_id=session_id, turn_id=turn_id, thread_id=thread_id):
                end = log_path + '.end-handover'
                while not os.path.exists(end):
                    if hanging.get(session_id) != turn_id:
                        return
                    time.sleep(0.01)
                with open(end, encoding='utf-8') as source:
                    status = source.read()
                os.remove(end)
                hanging.pop(session_id, None)
                finish(session_id, turn_id, thread_id, status=status)
            threading.Thread(target=held_handover, daemon=True).start()
        elif params.get('prompt') == 'fixture-file-link':
            finish(session_id, turn_id, thread_id, '[File](./README.md:2)')
        elif params.get('prompt', '').startswith('post-turn '):
            size, behavior = params['prompt'].splitlines()[0].split()[1:3]
            finish(session_id, turn_id, thread_id, context=int(size), cache_ttl='1h',
                   terminal_usage=behavior != 'missing', native=behavior == 'native',
                   background=behavior == 'background',
                   status=behavior if behavior in ('failed', 'interrupted') else 'completed')
        elif 'big-context' in params.get('prompt', ''):
            finish(session_id, turn_id, thread_id, context=250000,
                   cache_ttl='5m' if 'short-cache' in params.get('prompt', '') else '1h')
        elif params.get('prompt', '').split('\n', 1)[0] == 'needs-approval':
            waiting['perm-' + str(turns)] = (session_id, turn_id, thread_id)
            # A test may leave another tool call in `<log>.permission`.
            permission = {'tool': 'Bash', 'input': {'command': 'ls -la'}}
            if os.path.exists(log_path + '.permission'):
                with open(log_path + '.permission', encoding='utf-8') as source:
                    permission = json.load(source)
            emit({'id': 'perm-' + str(turns), 'method': 'permission.request', 'params': {
                'sessionId': session_id, **permission}})
        elif params.get('prompt') == 'hang' or 'please hang' in params.get('prompt', ''):
            hanging[session_id] = turn_id
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'turn.started',
                'payload': {'turn_id': turn_id, 'thread_id': ''}}})
        elif params.get('prompt') == 'held-start':
            # turn.started follows once the test makes the file; the turn then runs until stopped.
            def held_start(session_id=session_id, turn_id=turn_id):
                while not os.path.exists(log_path + '.start'):
                    time.sleep(0.01)
                hanging[session_id] = turn_id
                emit({'method': 'event', 'params': {
                    'sessionId': session_id, 'type': 'turn.started',
                    'payload': {'turn_id': turn_id, 'thread_id': ''}}})
            threading.Thread(target=held_start, daemon=True).start()
        elif params.get('prompt') == 'tool-hang':
            hanging[session_id] = turn_id
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'turn.started',
                'payload': {'turn_id': turn_id, 'thread_id': ''}}})
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'item.started',
                'payload': {'item_id': 'tool-1', 'item_type': 'commandExecution',
                            'item': {'id': 'tool-1', 'tool': 'Bash',
                                     'type': 'commandExecution'}}}})
        elif params.get('prompt') == 'wait-loop-hang':
            hanging[session_id] = turn_id
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'turn.started',
                'payload': {'turn_id': turn_id, 'thread_id': ''}}})
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'item.started',
                'payload': {'item_id': 'tool-2', 'item_type': 'dynamicToolCall',
                            'item': {'id': 'tool-2', 'tool': 'Monitor',
                                     'type': 'dynamicToolCall'}}}})
        elif params.get('prompt') == 'background':
            emit({'method': 'event', 'params': {
                'sessionId': session_id, 'type': 'tasks.changed',
                'payload': {'tasks': [
                    {'task_id': 't1', 'kind': 'shell', 'title': 'Sleep', 'status': 'running',
                     'command': 'sleep 100', 'started_at': 1790000000000, 'has_output': True},
                    {'task_id': 'bad', 'kind': 'shell', 'title': 'Bad', 'status': 'exploded'}]}}})
            finish(session_id, turn_id, thread_id)
        elif params.get('prompt') == 'slow-start':
            def late(session_id=session_id, turn_id=turn_id, thread_id=thread_id):
                finish(session_id, turn_id, thread_id)
            threading.Timer(0.2, late).start()
        elif params.get('prompt') == 'ask-approval':
            finish(session_id, turn_id, thread_id,
                   'The PR is ready.\n\n| Task | Status |\n|---|---|\n| Tests | done |\n\n'
                   'Should I push and open the PR?')
        elif 'Do not review again' in params.get('prompt', ''):
            finish(session_id, turn_id, thread_id,
                   '```faifocode-findings-v1\n' + json.dumps({'version': 1, 'findings': [
                       {'id': 'f1', 'severity': 'p2', 'impact': 'behavior', 'scope': 'task',
                        'close_when': 'regression_passes', 'mandatory_rule': False}]}) + '\n```')
        elif 'no-findings' in params.get('prompt', ''):
            finish(session_id, turn_id, thread_id, 'Looks fine.\nVerdict: no findings')
        elif 'with-findings' in params.get('prompt', ''):
            finish(session_id, turn_id, thread_id, 'README.md:1 needs work.\nVerdict: findings')
        else:
            finish(session_id, turn_id, thread_id)
    elif method == 'thread/fork':
        log('fork:' + json.dumps(params, sort_keys=True))
        emit({'id': message_id, 'result': {'thread': {'id': 'fork-of-' + params['threadId']}}})
    elif method == 'turn/steer':
        log('steer:' + str(params.get('sessionId')) + ':' + str(params.get('prompt')))
        for image in params.get('images', []):
            with open(image, 'rb') as data:
                log('steer-image:' + hashlib.sha256(data.read()).hexdigest())
        params['prompt'] = params.get('prompt', '').split('\n\n<faifocode_response_preferences>')[0]
        if params.get('prompt') == 'unanswered steer':
            pass
        elif params.get('prompt') == 'refused steer':
            emit({'id': message_id, 'error': {'message': 'The agent refused the message.'}})
        elif params.get('sessionId') in hanging:
            emit({'id': message_id, 'result': {}})
        else:
            emit({'id': message_id, 'error': {'message': 'The Claude turn has already finished.'}})
    elif method == 'task/output':
        log('task-output:' + params.get('taskId', ''))
        emit({'id': message_id, 'result': {'output': 'tick\n' * 3000, 'total_bytes': 15000,
                                           'truncated': False}})
    elif method == 'task/stop':
        log('task-stop:' + params.get('taskId', ''))
        emit({'id': message_id, 'result': {}})
        emit({'method': 'event', 'params': {
            'sessionId': params.get('sessionId'), 'type': 'tasks.changed',
            'payload': {'tasks': [{'task_id': params.get('taskId'), 'kind': 'shell',
                                   'title': 'Sleep', 'status': 'stopped'}]}}})
    elif method == 'turn/interrupt':
        log('interrupt:' + str(params.get('sessionId')))
        if os.path.exists(log_path + '.refuse-interrupt'):
            emit({'id': message_id, 'error': {'message': 'The stop was refused.'}})
            continue
        emit({'id': message_id, 'result': {}})
        if params.get('sessionId') in hanging:
            hanging.pop(params.get('sessionId'))
            emit({'method': 'event', 'params': {
                'sessionId': params.get('sessionId'), 'type': 'turn.completed',
                'payload': {'status': 'interrupted', 'thread_id': ''}}})
    elif message_id is not None:
        emit({'id': message_id, 'error': {'message': 'Unknown method'}})
)PY")
                               .arg(escapedLog);
    const QByteArray encoded = source.toUtf8();
    if (script.write(encoded) != encoded.size()) {
        return false;
    }
    return finalizeScriptFixture(script);
}
