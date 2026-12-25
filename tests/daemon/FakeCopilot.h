#pragma once
#include "ScriptFixture.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

inline bool writeFakeCopilot(const QString& path, const QString& log, const QString& mode = {}) {
    const auto quoted = [](const QString& value) {
        QByteArray json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(json.mid(1, json.size() - 2));
    };
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QString::fromUtf8(R"PY(#!/usr/bin/env python3
import json, os, sys
log_path = %1
mode = %2
pending = None
if sys.argv[1:] == ['--version']:
    # The daemon reads the version before a launch; a mode 'version=X' reports another one.
    if os.environ.get('COPILOT_AUTO_UPDATE') == 'false':
        print('GitHub Copilot CLI ' + (mode[8:] if mode.startswith('version=') else '1.0.112') + '.')
    sys.exit(0)
with open(log_path, 'a') as output:
    output.write(json.dumps({'pid':os.getpid(),'argv':sys.argv[1:],
        'auto_update':os.environ.get('COPILOT_AUTO_UPDATE')}) + '\n')

def emit(obj):
    print(json.dumps(obj), flush=True)

def reply(id, obj):
    emit({'jsonrpc':'2.0','id':id,'result':obj})

def error(id, message, data=None):
    obj = {'code':-32000,'message':message}
    if data: obj['data'] = data
    emit({'jsonrpc':'2.0','id':id,'error':obj})

# ACP v1 slash commands: 'commands' offers compact, 'commands-withdrawn' takes it back when the
# first turn ends, 'commands-other' never names it, 'commands-new-only' names it when it creates a
# session and not when it reopens one, 'commands-load-fail' fails the first reopening.
def commands(*names):
    emit({'jsonrpc':'2.0','method':'session/update','params':{
        'sessionId':'copilot-session','update':{'sessionUpdate':'available_commands_update',
        'availableCommands':[{'name':name,'description':name} for name in names]}}})

def publish(loaded=False):
    if mode == 'commands-new-only' and not loaded: commands('help','compact')
    elif mode in ('commands','commands-withdrawn','commands-hold','commands-fail','commands-load-fail'): commands('help','compact')
    elif mode == 'commands-other': commands('help','compact-notes')

def update(text):
    emit({'jsonrpc':'2.0','method':'session/update','params':{
        'sessionId':'copilot-session','update':{'sessionUpdate':'agent_message_chunk',
        'content':{'type':'text','text':text}}}})

for line in sys.stdin:
    msg = json.loads(line)
    logged = json.loads(json.dumps(msg))
    for server in logged.get('params', {}).get('mcpServers', []):
        for entry in server.get('env', []):
            entry['value'] = '[redacted]'
    with open(log_path, 'a') as output:
        output.write(json.dumps(logged) + '\n')
    method = msg.get('method')
    id = msg.get('id')
    if method == 'initialize':
        if mode == 'hang': continue
        if mode == 'exit-auth':
            print('Authentication required', file=sys.stderr, flush=True)
            sys.exit(1)
        if mode == 'init-auth':
            error(id, 'Authentication required')
            continue
        if mode == 'init-nested-auth':
            error(id, 'Initialization failed', {'message':'Authentication required'})
            continue
        if mode == 'auth-once' and not os.path.exists(log_path+'.authenticated'):
            open(log_path+'.authenticated','w').close()
            error(id, 'Authentication required')
            continue
        capabilities = {} if mode == 'no-load' else {'loadSession':True}
        reply(id, {'protocolVersion':2 if mode == 'unsupported' else 1,'agentCapabilities':capabilities})
    elif method == 'session/new':
        if mode == 'new-auth': error(id, 'Authentication required')
        else:
            reply(id, {'sessionId':'copilot-session'})
            publish()
    elif method == 'session/load' and mode == 'commands-load-fail' and not os.path.exists(log_path+'.load-failed'):
        open(log_path+'.load-failed','w').close()
        error(id, 'Session could not be loaded')
    elif method in ('session/load','session/set_mode'):
        reply(id, {})
        if method == 'session/load': publish(True)
    elif method == 'session/prompt':
        text = msg['params']['prompt'][-1]['text']
        pending = id
        if text == '/compact' and mode == 'commands-hold': continue
        if text == '/compact' and mode == 'commands-fail':
            error(id, 'Compaction failed')
            continue
        if text == 'hold': update('waiting')
        if mode == 'prompt-auth': error(id, 'Authentication required')
        elif mode == 'permission': error(id, 'Permission denied for this tool')
        elif mode == 'network': error(id, 'Network connection failed')
        elif mode == 'usage': error(id, 'Usage limit exceeded')
        elif mode == 'secret': error(id, 'Network failed ghp_fixtureSecret123 Authorization: Bearer fixture-bearer')
        elif text != 'hold':
            update('hello ')
            update('world')
            if mode == 'commands-withdrawn': commands('help')
            reply(id, {'stopReason':'end_turn'})
    elif method == 'session/cancel':
        reply(pending, {'stopReason':'cancelled'})
    else:
        reply(id, {})
)PY")
                   .arg(quoted(log), quoted(mode))
                   .toUtf8());
    return finalizeScriptFixture(file);
}
