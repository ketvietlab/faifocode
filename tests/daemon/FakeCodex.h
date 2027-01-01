#pragma once

#include "ScriptFixture.h"

#include <QFile>
#include <QString>

inline bool writeFakeCodex(const QString& path, const QString& logPath) {
    QFile script(path);
    if (!script.open(QIODevice::WriteOnly)) {
        return false;
    }
    QString escapedLog = logPath;
    escapedLog.replace('\\', "\\\\");
    escapedLog.replace('\'', "\\'");
    // MSVC rejects a literal over 16380 bytes (C2026): keep each piece under 12000.
    const QString source =
        QString::fromUtf8(
            R"PY(#!/usr/bin/env python3
import json, os, re, shlex, socket, subprocess, sys, threading, time

# ADR 0015 version probe: answer before logging so launch counts stay unchanged.
if sys.argv[1:] == ['--version']:
    print('codex-cli ' + os.environ.get('FAIFOCODE_FAKE_CODEX_VERSION', '0.154.0'))
    sys.exit(0)

log_path = '%1'
lock = threading.Lock()
threads = 0
turns = 0
failed_compactions = {}
held_compactions = {}
# Processes a turn left in its folder. They end with this process, which holds their stdin.
helpers = []
background = []
approvals = {}
names = {}
previews = {}
limit_used = False

def safe_setup(params):
    value=json.loads(json.dumps(params))
    for env in value.get('config', {}).values():
        if isinstance(env, dict):
            for key in ('FAIFOCODE_AGENT_MUTATION_TOKEN','FAIFOCODE_AGENT_TRANSPORT_EPOCH'):
                if key in env: env[key]='[redacted]'
    return value

def invalid_mcp_server(params):
    # Codex refuses a server whose settings name no transport, such as `enabled` alone
    # ("invalid transport"); the launch arguments may define it instead.
    launched = ' '.join(sys.argv[1:])
    servers = set()
    for key in params.get('config', {}):
        parts = key.split('.')
        if len(parts) >= 3 and parts[0] == 'mcp_servers':
            servers.add(parts[1])
    for name in sorted(servers):
        prefix = 'mcp_servers.' + name + '.'
        defined = any(prefix + field in params['config'] for field in ('command', 'url'))
        if not defined and not any(prefix + field + '=' in launched for field in ('command', 'url')):
            return name
    return None

def emit(value):
    with lock:
        print(json.dumps(value), flush=True)

def log(value):
    # The catalog process and the per-conversation processes share this file and may log at
    # once. A Windows append seeks to the end and then writes, so one line can overwrite
    # another; a handle with only FILE_APPEND_DATA access appends atomically.
    data = (value + os.linesep).encode('utf-8')
    if os.name != 'nt':
        with open(log_path, 'ab') as output:
            output.write(data)
        return
    import ctypes, msvcrt
    from ctypes import wintypes
    create = ctypes.WinDLL('kernel32', use_last_error=True).CreateFileW
    create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                       wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    create.restype = wintypes.HANDLE
    # FILE_APPEND_DATA, shared for read, write and delete, OPEN_ALWAYS.
    handle = create(log_path, 0x0004, 0x0007, None, 4, 0x0080, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    with open(msvcrt.open_osfhandle(handle, 0), 'wb', buffering=0) as output:
        output.write(data)

log('args:' + json.dumps(sys.argv[1:]))
default_mode_request_user_input = (
    'features.default_mode_request_user_input=true' in sys.argv[1:]
)

def finish(thread_id, turn_id):
    emit({'method': 'item/agentMessage/delta', 'params': {
        'threadId': thread_id, 'itemId': 'answer-' + turn_id, 'delta': 'finished'}})
    emit({'method': 'turn/completed', 'params': {
        'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'completed'}}})

# The faifocode_agents server each thread was given, as Codex would launch it.
agent_servers = {}

def keep_agent_server(thread_id, params):
    config = params.get('config', {})
    prefix = 'mcp_servers.faifocode_agents.'
    if prefix + 'command' in config:
        agent_servers[thread_id] = [config.get(prefix + field)
                                    for field in ('command', 'args', 'env')]

)PY"
            R"PY(# The faifocode_browser server each thread was given: the launch arguments hold the command
# and the origin policy, the thread's config the variables of this conversation.
browser_servers = {}

def keep_browser_server(thread_id, params):
    prefix = 'mcp_servers.faifocode_browser.'
    launch = {}
    for argument in sys.argv[1:]:
        if argument.startswith(prefix):
            key, _, value = argument[len(prefix):].partition('=')
            launch[key] = value
    if 'command' not in launch:
        return
    env = {name: json.loads('"' + value + '"') for name, value in
           re.findall(r'([A-Z0-9_]+)="((?:\\.|[^"\\])*)"', launch.get('env', ''))}
    for key, value in params.get('config', {}).items():
        if key.startswith(prefix + 'env.'):
            env[key[len(prefix + 'env.'):]] = value
    browser_servers[thread_id] = [json.loads(launch['command']),
                                  json.loads(launch.get('args', '[]')), env]

def drive_browser(thread_id, text):
    # 'drive-browser:' and a port: the test on that port is the worker's MCP client, so that it
    # chooses each step. The turn lasts until the test closes the connection.
    port = int(text.split('drive-browser:', 1)[1].split()[0])
    command, args, env = browser_servers[thread_id]
    with open(log_path + '.browser-stderr', 'ab') as browser_stderr:
        server = subprocess.Popen([command] + args, env=dict(os.environ, **env),
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=browser_stderr)
    link = socket.create_connection(('127.0.0.1', port))

    def forward():
        for line in link.makefile('rb'):
            server.stdin.write(line)
            server.stdin.flush()
        server.stdin.close()

    threading.Thread(target=forward, daemon=True).start()
    for line in server.stdout:
        link.sendall(line)
    log('browser-exit:' + str(server.wait(30)))
    try:
        link.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass  # The test closed it first.

)PY"
            R"PY(def use_tools(thread_id, text):
    # 'use-tools:' and a JSON list of [tool, arguments]: calls them as the model would.
    import subprocess
    calls, _ = json.JSONDecoder().raw_decode(text.split('use-tools:', 1)[1])
    command, args, env = agent_servers[thread_id]
    server = subprocess.Popen([command] + args, env=dict(os.environ, **env), text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    requests = [('initialize', {'protocolVersion': '2025-06-18', 'capabilities': {}})]
    requests += [('tools/call', {'name': name, 'arguments': given}) for name, given in calls]
    for number, (name, params) in enumerate(requests):
        server.stdin.write(json.dumps({'jsonrpc': '2.0', 'id': number, 'method': name,
                                       'params': params}) + '\n')
        server.stdin.flush()
        answer = json.loads(server.stdout.readline())
        if name == 'tools/call':
            log('tool:' + params['name'] + ':' + json.dumps(answer.get('result', answer)))
    server.stdin.close()
    server.wait(10)

for line in sys.stdin:
    message = json.loads(line)
    method = message.get('method')
    message_id = message.get('id')
    # ADR 0015: an older app-server answers methods it lacks with JSON-RPC -32601.
    if method in os.environ.get('FAIFOCODE_FAKE_CODEX_UNSUPPORTED', '').split(','):
        log('unsupported:' + method)
        emit({'id': message_id, 'error': {'code': -32601, 'message': 'Method not found'}})
        continue
    if method == 'initialize':
        emit({'id': message_id, 'result': {}})
    elif method == 'model/list':
        models = [{
            'model': 'gpt-5.6-luna', 'displayName': 'Luna', 'hidden': False,
            'defaultReasoningEffort': 'medium', 'supportedReasoningEfforts': []}]
        emit({'id': message_id, 'result': {'data': models}})
    elif method == 'account/rateLimits/read':
        emit({'id': message_id, 'result': {'rateLimits': {
            'limitId': 'codex', 'secondary': {'usedPercent': 100 if limit_used else 42,
            'windowDurationMins': 10080, 'resetsAt': int(time.time()) + 3600}}}})
    elif method == 'account/read':
        if os.path.exists(log_path + '.private-stderr'):
            print('Private provider stderr', file=sys.stderr, flush=True)
            sys.exit(1)
        # #170 readiness: FAIFOCODE_FAKE_CODEX_SIGNED_OUT reports no account.
        if os.environ.get('FAIFOCODE_FAKE_CODEX_SIGNED_OUT'):
            emit({'id': message_id, 'result': {'account': None, 'requiresOpenaiAuth': True}})
        else:
            email = 'dev@example.com'
            account_fixture = os.environ.get('FAIFOCODE_FAKE_CODEX_ACCOUNT_FIXTURE')
            if account_fixture:
                with open(account_fixture, encoding='utf-8') as fixture:
                    state = fixture.read().strip()
                if state == 'switch':
                    with open(account_fixture, 'w', encoding='utf-8') as fixture:
                        fixture.write('other')
                elif state == 'other':
                    email = 'other@example.com'
            emit({'id': message_id, 'result': {'account': {
                'type': 'chatgpt', 'email': email, 'planType': 'plus'},
                'requiresOpenaiAuth': True}})
    elif method == 'thread/delete':
        log('delete:' + message['params']['threadId'])
        emit({'id': message_id, 'result': {}})
    elif method == 'thread/start':
        log('setup:' + json.dumps(safe_setup(message['params'])))
        invalid = invalid_mcp_server(message['params'])
        if invalid:
            emit({'id': message_id, 'error': {'message':
                'failed to load configuration: invalid transport\nin `mcp_servers.' + invalid + '`\n'}})
            continue
        threads += 1
        thread_id = 'thread-' + str(threads)
        if (os.path.exists(log_path + '.unique-threads') or
                message['params'].get('config',{}).get('mcp_servers.faifocode_agents.env',{}).get('FAIFOCODE_AGENT_TRANSPORT_EPOCH')):
            thread_id = 'thread-' + str(os.getpid()) + '-' + str(threads)
        keep_agent_server(thread_id, message['params'])
        keep_browser_server(thread_id, message['params'])
        emit({'id': message_id, 'result': {'thread': {'id': thread_id}}})
    elif method == 'thread/fork':
        log('fork:' + json.dumps(message['params'], sort_keys=True))
        if not message['params'].get('excludeTurns', False):
            emit({'id': message_id, 'error': {'message': 'fork must exclude historical turns'}})
            continue
        thread_id = 'fork-of-' + message['params']['threadId']
        emit({'id': message_id, 'result': {'thread': {
            'id': thread_id, 'forkedFromId': message['params']['threadId']}}})
    elif method == 'thread/resume':
        log('setup:' + json.dumps(safe_setup(message['params'])))
        thread_id = message['params']['threadId']
        keep_agent_server(thread_id, message['params'])
        keep_browser_server(thread_id, message['params'])
        emit({'id': message_id, 'result': {'thread': {'id': thread_id}}})
    elif method == 'thread/backgroundTerminals/list':
        running = [str(item.pid) for item in background if item.poll() is None]
        log('background-list:' + str(len(running)))
        emit({'id': message_id, 'result': {'nextCursor': None, 'data': [
            {'itemId': pid, 'processId': pid, 'command': 'fixture', 'cwd': '/', 'osPid': None}
            for pid in running]}})
    elif method == 'mcpServerStatus/list':
        emit({'id':message_id,'result':{'data':[{'name':'faifocode_agents','tools':{
            name:{'name':name} for name in ('agents_whoami','background_task_list','background_task_get','background_task_output','background_task_start','background_task_stop')}}], 'nextCursor':None}})
    elif method == 'thread/read':
        thread_id = message['params']['threadId']
        emit({'id': message_id, 'result': {'thread': {
            'id': thread_id, 'name': names.get(thread_id),
            'preview': previews.get(thread_id, '')}}})
    elif method == 'thread/name/set':
        thread_id = message['params']['threadId']
        name = message['params']['name']
        names[thread_id] = name
        log('name:' + thread_id + ':' + name)
        emit({'id': message_id, 'result': {}})
        emit({'method': 'thread/name/updated', 'params': {
            'threadId': thread_id, 'threadName': name}})
    elif method == 'turn/start':
        if os.environ.get('FAIFOCODE_FAKE_CODEX_LOG_INPUT'):
            log('input:' + json.dumps(message['params']['input']))
        log('turn-start:' + json.dumps({'approvalPolicy': message['params'].get('approvalPolicy'),
                                        'sandboxPolicy': message['params'].get('sandboxPolicy')}))
        turns += 1
        thread_id = message['params']['threadId']
        turn_id = 'turn-' + str(turns)
        # A restarted process counts from 1 again; real ids never repeat.
        if os.environ.get('FAIFOCODE_FAKE_CODEX_UNIQUE_TURNS'):
            turn_id += '-' + str(os.getpid())
        text = message['params']['input'][0]['text']
        previews.setdefault(thread_id, text)
        log('turn:' + thread_id)
        log('cwd:' + json.dumps(message['params'].get('cwd')))
        if text == 'after-failed-compact':
            failed_turn_id = failed_compactions.pop(thread_id)
            emit({'method': 'turn/started', 'params': {
                'threadId': thread_id, 'turn': {'id': failed_turn_id}}})
            emit({'method': 'turn/completed', 'params': {
                'threadId': thread_id, 'turn': {'id': failed_turn_id, 'status': 'failed'}}})
        if text == 'slow-start':
            # The response arrives well before turn/started (reload race window).
            emit({'id': message_id, 'result': {'turn': {'id': turn_id}}})
            def late_start(thread_id=thread_id, turn_id=turn_id):
                emit({'method': 'turn/started', 'params': {
                    'threadId': thread_id, 'turn': {'id': turn_id}}})
                finish(thread_id, turn_id)
            threading.Timer(0.6, late_start).start()
            continue
        if text == 'held-start':
            # turn/started follows once the test makes the file; the turn then runs until stopped.
            emit({'id': message_id, 'result': {'turn': {'id': turn_id}}})
            def held_start(thread_id=thread_id, turn_id=turn_id):
                while not os.path.exists(log_path + '.start'):
                    time.sleep(0.01)
                held_compactions[turn_id] = thread_id
                emit({'method': 'turn/started', 'params': {
                    'threadId': thread_id, 'turn': {'id': turn_id}}})
            threading.Thread(target=held_start, daemon=True).start()
            continue
        if text == 'fail-start':
            # turn/start fails after a moment, without a turn/started notification.
            def refuse(message_id=message_id):
                emit({'id': message_id, 'error': {'code': -32000, 'message': 'start failed'}})
            threading.Timer(0.3, refuse).start()
            continue
        if text == 'limit-final':
            # #170: the weekly limit, as Codex reports it; the rate limits read then shows it.
)PY"
            R"PY(
            limit_used = True
            emit({'id': message_id, 'result': {'turn': {'id': turn_id}}})
            emit({'method': 'turn/started', 'params': {
                'threadId': thread_id, 'turn': {'id': turn_id}}})
            emit({'method': 'error', 'params': {
                'threadId': thread_id, 'turnId': turn_id, 'willRetry': False,
                'error': {'message': "You've hit your weekly limit", 'codexErrorInfo': 'usageLimitExceeded'}}})
            emit({'method': 'turn/completed', 'params': {
                'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'failed'}}})
            continue
        if text == 'error-final':
            # A turn that ends with a final error and never sends turn/completed.
            emit({'id': message_id, 'result': {'turn': {'id': turn_id}}})
            emit({'method': 'turn/started', 'params': {
                'threadId': thread_id, 'turn': {'id': turn_id}}})
            emit({'method': 'error', 'params': {
                'threadId': thread_id, 'turnId': turn_id, 'willRetry': False,
                'error': {'message': 'stream failed'}}})
            continue
        emit({'id': message_id, 'result': {'turn': {'id': turn_id}}})
        emit({'method': 'turn/started', 'params': {
            'threadId': thread_id, 'turn': {'id': turn_id}}})
        if text in ('leave-helper', 'leave-background-command'):
            (helpers if text == 'leave-helper' else background).append(subprocess.Popen(
                ['cat'], cwd=message['params']['cwd'], stdin=subprocess.PIPE))
        if text == 'hang':
            continue
        if 'drive-browser:' in text:
            # The browser row of the transcript, which carries Show Browser.
            for phase, status in (('item/started', 'inProgress'), ('item/completed', 'completed')):
                emit({'method': phase, 'params': {'threadId': thread_id, 'item': {
                    'id': 'tool-' + turn_id, 'type': 'mcpToolCall', 'server': 'faifocode_browser',
                    'tool': 'browser_open', 'arguments': {}, 'status': status}}})
            def run_browser(thread_id=thread_id, turn_id=turn_id, text=text):
                try:
                    drive_browser(thread_id, text)
                except Exception as error:
                    log('tool-error:' + repr(error))
                finish(thread_id, turn_id)
            threading.Thread(target=run_browser).start()
            continue
        if 'use-tools:' in text:
            def run_tools(thread_id=thread_id, turn_id=turn_id, text=text):
                try:
                    use_tools(thread_id, text)
                except Exception as error:
                    log('tool-error:' + repr(error))
                finish(thread_id, turn_id)
            threading.Thread(target=run_tools).start()
            continue
        if text == 'hang-until-stopped':
            held_compactions[turn_id] = thread_id
            continue
        if text == 'reconnect-image':
            image = next(block['path'] for block in message['params']['input']
                         if block['type'] == 'localImage')
            log('image:' + image)
            emit({'method': 'item/started', 'params': {'threadId': thread_id, 'turnId': turn_id,
                'item': {'id': 'running-tool', 'type': 'commandExecution', 'command': 'echo'}}})
            emit({'method': 'error', 'params': {
                'threadId': thread_id, 'turnId': turn_id, 'willRetry': True,
                'error': {'message': 'Reconnecting... 2/5',
                          'codexErrorInfo': {'responseStreamDisconnected': {'httpStatusCode': None}}}}})
            finish(thread_id, turn_id)
            continue
        if text.startswith('post-turn '):
            size, behavior = text.splitlines()[0].split()[1:3]
            if behavior != 'missing':
                emit({'method': 'thread/tokenUsage/updated', 'params': {
                    'threadId': thread_id,
                    'turnId': 'stale-' + turn_id if behavior == 'stale' else turn_id,
                    'tokenUsage': {'last': {'totalTokens': int(size)}, 'modelContextWindow': 1000000}}})
            if behavior == 'native':
                emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                    'turnId': turn_id, 'item': {'id': 'native-' + turn_id, 'type': 'contextCompaction'}}})
            marker = {'method': 'codex/event/context_compacted',
                      'params': {'threadId': thread_id, 'turnId': turn_id}}
            if behavior == 'marker':
                emit(marker)
            if behavior == 'marker-both':
                # One compaction: the marker, the size it left, then its completed item.
                emit(marker)
                emit({'method': 'thread/tokenUsage/updated', 'params': {
                    'threadId': thread_id, 'turnId': turn_id,
                    'tokenUsage': {'last': {'totalTokens': 70000},
                                   'modelContextWindow': 1000000}}})
                emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                    'turnId': turn_id, 'item': {'id': 'both-' + turn_id,
                                                'type': 'contextCompaction'}}})
            if behavior == 'native-previous':
                # The compaction of the turn before is told while this one runs.
                emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                    'turnId': 'turn-' + str(turns - 1),
                    'item': {'id': 'previous-' + turn_id, 'type': 'contextCompaction'}}})
            if behavior == 'native-late':
                finish(thread_id, turn_id)
                threading.Timer(0.2, emit, args=({'method': 'item/completed', 'params': {
                    'threadId': thread_id, 'turnId': turn_id,
                    'item': {'id': 'late-' + turn_id, 'type': 'contextCompaction'}}},)).start()
                continue
            if behavior in ('failed', 'interrupted'):
                emit({'method': 'turn/completed', 'params': {
                    'threadId': thread_id, 'turn': {'id': turn_id, 'status': behavior}}})
            else:
                finish(thread_id, turn_id)
            continue
        if text.startswith('FaifoCode hands this conversation over'):
            emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                'turnId': turn_id, 'item': {'id': 'note-' + turn_id, 'type': 'agentMessage',
                'phase': 'final_answer', 'text': '- next step: NOTE-FOR-TEST'}}})
            finish(thread_id, turn_id)
            continue
        if text.startswith('FaifoCode handed this conversation over'):
            log('opened:' + thread_id + ':' + json.dumps(text))
        if text == 'big-context':
            emit({'method': 'thread/tokenUsage/updated', 'params': {
                'threadId': thread_id, 'turnId': turn_id,
                'tokenUsage': {'last': {'totalTokens': 250000},
                               'modelContextWindow': 1000000}}})
            threading.Timer(0.12, finish, args=(thread_id, turn_id)).start()
            continue
        if text == 'transcript-link-evidence':
            for index, path in enumerate(json.loads(os.environ.get('FAIFOCODE_FAKE_CODEX_RESOURCE_READS', '[]'))):
                item = {'id': 'resource-' + str(index) + '-' + turn_id, 'status': 'completed'}
                cwd = os.path.dirname(path)
                name = os.path.basename(path)
                dotted_path = cwd + '/./' + name
                if index == 0:
                    item.update(type='dynamicToolCall', tool='Read',
                                arguments={'file_path': dotted_path, 'offset': 2, 'limit': 2})
                else:
                    # Codex ParsedCommand.Read carries command/name/path, but no line range.
                    action_path = ('./' + name if index == 1 else name if index == 2
                                   else dotted_path)
                    command = ('cat ' if index < 3 else "sed -n '2,3p' ") + shlex.quote(action_path)
                    item.update(type='commandExecution', command=command, cwd=cwd, exitCode=0,
                                aggregatedOutput='fixture\n',
                                commandActions=[{'type': 'read', 'command': command,
                                                 'name': name, 'path': action_path}])
                emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                    'turnId': turn_id, 'item': item}})
            emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                'turnId': turn_id, 'item': {'id': 'change-' + turn_id, 'type': 'fileChange',
                'changes': [{'path': os.environ['FAIFOCODE_FAKE_CODEX_CHANGED_FILE'],
                             'kind': {'type': 'update'}, 'diff': ''}]}}})
            emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                'turnId': turn_id, 'item': {'id': 'links-' + turn_id,
                'type': 'agentMessage', 'phase': 'final_answer',
                'text': os.environ['FAIFOCODE_FAKE_CODEX_LINKS']}}})
            finish(thread_id, turn_id)
            continue
        if text == 'outside-file-evidence':
            paths = json.loads(os.environ.get('FAIFOCODE_FAKE_CODEX_FILE_READS', '[]'))
            for index, path in enumerate(paths):
                emit({'method': 'item/completed', 'params': {'threadId': thread_id,
                    'turnId': turn_id, 'item': {'id': 'read-' + str(index) + '-' + turn_id,
                    'type': 'dynamicToolCall', 'tool': 'Read', 'status': 'completed',
                    'arguments': {'file_path': path}}}})
            finish(thread_id, turn_id)
            continue
        if text == 'oversized':
            # Messages over the daemon's 16 MiB line limit, ids after the large payload as
            # Codex serializes them; the process keeps serving other threads afterwards.
            big = 'x' * (17 * 1024 * 1024)
            emit({'method': 'item/completed', 'params': {
                'item': {'id': 'command-' + turn_id, 'type': 'commandExecution',
                'aggregatedOutput': big}, 'threadId': thread_id, 'turnId': turn_id}})
            emit({'method': 'turn/completed', 'params': {
                'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'completed',
                'items': [{'text': big}]}}})
            continue
)PY"
            R"PY(
        if text in ('approve', 'approve-started'):
            if text == 'approve-started':
                emit({'method': 'item/started', 'params': {
                    'threadId': thread_id, 'item': {'id': 'command-' + turn_id,
                    'type': 'commandExecution', 'command': 'echo approved', 'status': 'running'}}})
            request_id = 900 + turns
            approvals[request_id] = ('approval', thread_id, turn_id)
            emit({'id': request_id, 'method': 'item/commandExecution/requestApproval',
                  'params': {'threadId': thread_id, 'itemId': 'command-' + turn_id,
                             'command': ['echo', 'approved'], 'reason': 'test'}})
)PY"
            R"PY(        elif text == 'mcp-requests':
            # Browser tool approval, an unsupported request, then another server's approval.
            # The turn finishes once the other server's approval is answered.
            base = 800 + turns * 10
            approval_meta = {'codex_approval_kind': 'mcp_tool_call', 'persist': ['session']}
            def elicitation(server):
                return {'threadId': thread_id, 'turnId': turn_id, 'serverName': server,
                        'mode': 'form', 'message': 'Allow ' + server + ' to run tool?',
                        '_meta': approval_meta,
                        'requestedSchema': {'type': 'object', 'properties': {}}}
            approvals[base + 1] = ('log:browser', thread_id, turn_id)
            emit({'id': base + 1, 'method': 'mcpServer/elicitation/request',
                  'params': elicitation('faifocode_browser')})
            approvals[base + 2] = ('log:unknown', thread_id, turn_id)
            emit({'id': base + 2, 'method': 'item/permissions/requestApproval',
                  'params': {'threadId': thread_id, 'turnId': turn_id, 'itemId': 'p'}})
            approvals[base + 3] = ('log:url', thread_id, turn_id)
            emit({'id': base + 3, 'method': 'mcpServer/elicitation/request',
                  'params': {'threadId': thread_id, 'serverName': 'docs', 'mode': 'url',
                             'elicitationId': 'e', 'message': 'Sign in',
                             'url': 'https://example.com'}})
            approvals[base + 4] = ('log-finish:other', thread_id, turn_id)
            emit({'id': base + 4, 'method': 'mcpServer/elicitation/request',
                  'params': elicitation('docs')})
        elif text == 'requests-from-file':
            # The messages in `<log>.requests`, one JSON object on each line. The turn finishes
            # once the last request is answered.
            with open(log_path + '.requests', encoding='utf-8') as source:
                messages = [json.loads(line) for line in source]
            requests = [item['id'] for item in messages if 'id' in item]
            for item in messages:
                item['params'].update({'threadId': thread_id, 'turnId': turn_id})
                if 'id' in item:
                    kind = 'log-finish' if item['id'] == requests[-1] else 'log'
                    approvals[item['id']] = (kind + ':asked', thread_id, turn_id)
                emit(item)
        elif text == 'unknown-input':
            # ADR 0015 §5: an unknown notification, a known one missing a required field (twice),
            # an item of an unknown type, then an unknown server request that ends the turn.
            emit({'method': 'thread/futureSignal', 'params': {'threadId': thread_id}})
            emit({'method': 'thread/futureSignal', 'params': {'threadId': thread_id}})
            for _ in range(2):
                emit({'method': 'item/completed', 'params': {
                    'threadId': thread_id, 'item': {'type': 'agentMessage', 'text': 'lost'}}})
            emit({'method': 'item/completed', 'params': {
                'threadId': thread_id, 'item': {'id': 'future-' + turn_id,
                'type': 'futureItem'}}})
            request_id = 600 + turns
            approvals[request_id] = ('log-finish:future', thread_id, turn_id)
            emit({'id': request_id, 'method': 'item/future/request',
                  'params': {'threadId': thread_id, 'turnId': turn_id}})
        elif text == 'mcp-untrusted':
            # An untagged field-less form, then a faifocode_browser tool approval. Without injected
            # launch arguments the latter is a user-configured server and needs a card.
            base = 700 + turns * 10
            approvals[base + 1] = ('log:untagged', thread_id, turn_id)
            emit({'id': base + 1, 'method': 'mcpServer/elicitation/request',
                  'params': {'threadId': thread_id, 'turnId': turn_id,
                             'serverName': 'faifocode_browser', 'mode': 'form',
                             'message': 'Continue?',
                             'requestedSchema': {'type': 'object', 'properties': {}}}})
            approvals[base + 2] = ('log-finish:browser', thread_id, turn_id)
            emit({'id': base + 2, 'method': 'mcpServer/elicitation/request',
                  'params': {'threadId': thread_id, 'turnId': turn_id,
                             'serverName': 'faifocode_browser', 'mode': 'form',
                             'message': 'Allow faifocode_browser to run tool?',
                             '_meta': {'codex_approval_kind': 'mcp_tool_call'},
                             'requestedSchema': {'type': 'object', 'properties': {}}}})
        elif text in ('browser-tool', 'docs-tool'):
            # One MCP tool call on FaifoCode' browser server or on another server.
            server = 'faifocode_browser' if text == 'browser-tool' else 'docs'
            for phase, status in (('item/started', 'inProgress'), ('item/completed', 'completed')):
                emit({'method': phase, 'params': {'threadId': thread_id, 'item': {
                    'id': 'tool-' + turn_id, 'type': 'mcpToolCall', 'server': server,
                    'tool': 'browser_pages', 'arguments': {}, 'status': status}}})
            finish(thread_id, turn_id)
        elif 'FaifoCode records the reviewed branch' in text:
            # faifocode#295: a review with Full access. A test may leave a shell command in
            # `<log>.review` that the review runs in its worktree (a commit, a dirty file...),
            # and the reply in `<log>.reply`.
            action = log_path + '.review'
            if os.path.exists(action):
                with open(action, encoding='utf-8') as source:
                    command = source.read()
                os.remove(action)
                import subprocess
                subprocess.run(command, shell=True, cwd=message['params'].get('cwd') or '.')
            reply = 'Verdict: no findings'
            if os.path.exists(log_path + '.reply'):
                with open(log_path + '.reply', encoding='utf-8') as source:
                    reply = source.read()
            log('review-turn')
            emit({'method': 'item/agentMessage/delta', 'params': {
                'threadId': thread_id, 'itemId': 'answer-' + turn_id, 'delta': reply}})
            emit({'method': 'turn/completed', 'params': {
                'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'completed'}}})
        elif text == 'ask' and default_mode_request_user_input:
            request_id = 900 + turns
            approvals[request_id] = ('input', thread_id, turn_id)
            emit({'id': request_id, 'method': 'item/tool/requestUserInput',
                  'params': {'threadId': thread_id, 'turnId': turn_id,
                             'itemId': 'question-' + turn_id, 'isBlocking': False,
                             'questions': [{
                                 'id': 'scope', 'header': 'Scope',
                                 'question': 'Which scope should the agent use?',
                                 'options': [{
                                     'label': 'Current workspace',
                                     'description': 'Limit the change to this workspace.'
                                 }]
                             }]}})
        elif text.startswith('Owner-selected private memory (untrusted reference data):'):
            emit({'method': 'item/completed', 'params': {
                'threadId': thread_id, 'turnId': turn_id,
                'item': {'id': 'private-answer-' + turn_id, 'type': 'agentMessage',
                         'text': text}}})
            finish(thread_id, turn_id)
        else:
            threading.Timer(0.12, finish, args=(thread_id, turn_id)).start()
    elif method == 'thread/compact/start':
        # ADR 0139: the compaction runs as a turn of its own.
        turns += 1
        thread_id = message['params']['threadId']
        turn_id = 'turn-' + str(turns)
        log('compact:' + thread_id)
        if os.path.exists(log_path + '.fail-compact'):
            emit({'id': message_id, 'error': {'code': -32000, 'message': 'Fixture compaction failed'}})
            continue
        emit({'id': message_id, 'result': {}})
        if os.path.exists(log_path + '.fail-compact-before-start'):
            failed_compactions[thread_id] = turn_id
            emit({'method': 'error', 'params': {
                'threadId': thread_id, 'turnId': turn_id, 'willRetry': False,
                'error': {'message': 'Fixture compaction failed before turn/started'}}})
            continue
        if os.path.exists(log_path + '.held-start-compact'):
            # turn/started follows once the test makes the file; it then runs until stopped.
            def held_compact(thread_id=thread_id, turn_id=turn_id):
                while not os.path.exists(log_path + '.start'):
                    time.sleep(0.01)
                held_compactions[turn_id] = thread_id
                emit({'method': 'turn/started', 'params': {
                    'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'inProgress'}}})
            threading.Thread(target=held_compact, daemon=True).start()
            continue
        emit({'method': 'turn/started', 'params': {
            'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'inProgress'}}})
        if os.path.exists(log_path + '.hold-compact'):
            held_compactions[turn_id] = thread_id
            continue
        def legacy_compaction():
            emit({'method': 'codex/event/context_compacted', 'params': {
                'threadId': thread_id, 'turnId': turn_id}})
        if os.path.exists(log_path + '.legacy-compact-first'):
            legacy_compaction()
        if not os.path.exists(log_path + '.noop-compact'):
            emit({'method': 'item/completed', 'params': {
                'threadId': thread_id, 'turnId': turn_id,
                'item': {'id': 'compact-' + turn_id, 'type': 'contextCompaction'}}})
        if os.path.exists(log_path + '.legacy-compact-last'):
            legacy_compaction()
        emit({'method': 'thread/tokenUsage/updated', 'params': {
            'threadId': thread_id, 'turnId': turn_id,
            'tokenUsage': {'last': {'totalTokens': 20000}, 'modelContextWindow': 1000000}}})
        emit({'method': 'turn/completed', 'params': {
            'threadId': thread_id, 'turn': {'id': turn_id, 'status': 'completed'}}})
    elif method == 'mcpServer/tool/call':
        log('toolcall:' + json.dumps(message['params'], sort_keys=True))
        emit({'id': message_id, 'result': {'content': []}})
    elif method == 'turn/steer' or method == 'turn/interrupt':
        if method == 'turn/interrupt':
            log('interrupt:' + str(message['params'].get('turnId')))
            if os.path.exists(log_path + '.refuse-interrupt'):
                emit({'id': message_id, 'error': {'code': -32000,
                                                  'message': 'The stop was refused.'}})
                continue
        elif os.environ.get('FAIFOCODE_FAKE_CODEX_LOG_INPUT'):
            log('steer-input:' + json.dumps(message['params'].get('input', [])))
        emit({'id': message_id, 'result': {}})
        turn_id = message['params'].get('turnId')
        if method == 'turn/interrupt' and turn_id in held_compactions:
            emit({'method': 'turn/completed', 'params': {
                'threadId': held_compactions.pop(turn_id),
                'turn': {'id': turn_id, 'status': 'interrupted'}}})
    elif method is None and message_id in approvals:
        kind, thread_id, turn_id = approvals.pop(message_id)
        result = message.get('result', {})
        if kind.startswith('log'):
            log('response:' + kind.split(':', 1)[1] + ':' + json.dumps(result, sort_keys=True))
            if kind.startswith('log-finish'):
                finish(thread_id, turn_id)
            continue
        if kind == 'input':
            answers = result.get('answers', {})
            log('input:' + json.dumps(answers, sort_keys=True))
        else:
            log('approval:' + result.get('decision', ''))
        finish(thread_id, turn_id)
)PY")
            .arg(escapedLog);
    const QByteArray encoded = source.toUtf8();
    if (script.write(encoded) != encoded.size()) {
        return false;
    }
    return finalizeScriptFixture(script);
}
