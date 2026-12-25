#pragma once
#include "ScriptFixture.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

// A stand-in for `agy`: `agy --version` prints 1.6.4, or what a `version:<x.y.z>` mode names,
// `agy models` prints the model list, `agy usage --json` the account's
// limits, `agy acp` speaks ACP on stdio with
// the session/new shape the real CLI answers with (models, modes and configOptions).
inline bool writeFakeAntigravity(const QString& path, const QString& log,
                                 const QString& mode = {}) {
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
with open(log_path, 'a') as output:
    output.write(json.dumps({'pid':os.getpid(),'argv':sys.argv[1:],
        'auto_update_off':os.environ.get('AGY_CLI_DISABLE_AUTO_UPDATE'),
        'no_color':os.environ.get('NO_COLOR'),'term':os.environ.get('TERM')}) + '\n')

if sys.argv[1:] == ['--version']:
    print(mode.split(':', 1)[1] if mode.startswith('version:') else '1.6.4')
    sys.exit(0)

if sys.argv[1:] == ['usage', '--json']:
    if mode == 'usage-fails':
        sys.exit(1)
    bucket = lambda id, name, window, left, reset=None: dict(
        {'id':id,'name':name,'window':window,'remaining_fraction':left},
        **({'reset_time':reset} if reset else {}))
    print(json.dumps({'status':'SUCCESS','command':{'name':'usage','data':{'groups':[
        {'name':'Gemini Models','buckets':[
            bucket('gemini-weekly','Weekly Limit Remaining','weekly',0.75,'2099-01-08T00:00:00Z'),
            bucket('gemini-5h','Five Hour Limit Remaining','5h',0.4,'2099-01-01T05:00:00Z')]},
        {'name':'Claude and GPT models','buckets':[
            bucket('3p-weekly','Weekly Limit Remaining','weekly',1),
            bucket('3p-5h','Five Hour Limit Remaining','5h',1)]}]}}}))
    sys.exit(0)

if sys.argv[1:] == ['models']:
    print('Fetching available models...')
    for effort, name in (('high','High'),('xhigh','XHigh'),('medium','Medium'),('low','Low')):
        print('gemini-test-%s\tGemini Test (%s)' % (effort, name))
    sys.exit(0)

def emit(obj):
    print(json.dumps(obj), flush=True)

def reply(id, obj):
    emit({'jsonrpc':'2.0','id':id,'result':obj})

def error(id, message, code=-32000):
    emit({'jsonrpc':'2.0','id':id,'error':{'code':code,'message':message}})

# ACP v1 slash commands: 'commands' offers compact, 'commands-withdrawn' takes it back when the
# first turn ends, 'commands-other' never names it, 'commands-new-only' names it when it creates a
# session and not when it reopens one, 'commands-load-fail' fails the first reopening.
def commands(*names):
    emit({'jsonrpc':'2.0','method':'session/update','params':{
        'sessionId':'agy-session','update':{'sessionUpdate':'available_commands_update',
        'availableCommands':[{'name':name,'description':name} for name in names]}}})

def publish(loaded=False):
    if mode == 'commands-new-only' and not loaded: commands('help','compact')
    elif mode in ('commands','commands-withdrawn','commands-hold','commands-fail','commands-load-fail'): commands('help','compact')
    elif mode == 'commands-other': commands('help','compact-notes')

def update(text):
    emit({'jsonrpc':'2.0','method':'session/update','params':{
        'sessionId':'agy-session','update':{'sessionUpdate':'agent_message_chunk',
        'content':{'type':'text','text':text}}}})

def select(id, value, options):
    return {'id':id,'name':id,'type':'select','currentValue':value,
            'options':[{'value':option,'name':option} for option in options]}

session = {
    'sessionId':'agy-session',
    'models':{'availableModels':[{'modelId':'gemini-test-' + effort,'name':effort}
                                 for effort in ('high','xhigh','medium','low')],
              'currentModelId':'gemini-test-high'},
    'modes':{'currentModeId':'default','availableModes':[{'id':mode_id,'name':mode_id}
             for mode_id in ('default','accept-edits','auto','plan')]},
    'configOptions':[select('model','gemini-test',['gemini-test']),
                     select('thought_level','high',['low','medium','high','xhigh']),
                     select('mode','default',['default','accept-edits','auto','plan'])]}

for line in sys.stdin:
    msg = json.loads(line)
    with open(log_path, 'a') as output:
        output.write(json.dumps(msg) + '\n')
    method = msg.get('method')
    id = msg.get('id')
    if method == 'initialize':
        if mode == 'init-auth':
            error(id, 'Authentication required')
            continue
        reply(id, {'protocolVersion':1,'agentCapabilities':{'loadSession':True},
                   'agentInfo':{'name':'Antigravity ACP Server','version':'0.0.0'}})
    elif method == 'session/new':
        reply(id, session)
        publish()
    elif method == 'session/load' and mode == 'commands-load-fail' and not os.path.exists(log_path+'.load-failed'):
        open(log_path+'.load-failed','w').close()
        error(id, 'Session could not be loaded')
    elif method in ('session/load','session/set_mode','session/set_config_option'):
        reply(id, {})
        if method == 'session/load': publish(True)
    elif method == 'session/prompt':
        pending = id
        if mode.startswith('commands') and msg['params']['prompt'][-1]['text'] == '/compact':
            if mode == 'commands-hold': continue
            if mode == 'commands-fail':
                error(id, 'Compaction failed')
                continue
        if mode == 'prompt-auth': error(id, 'Authentication required')
        elif mode == 'quota': error(id, 'RESOURCE_EXHAUSTED: weekly quota exceeded', -32603)
        elif mode == 'secret': error(id, 'Network failed AIzaSyFixtureSecretValue0123456789abcdef ya29.fixture-token', -32603)
        else:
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
