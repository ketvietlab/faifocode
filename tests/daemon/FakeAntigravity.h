#pragma once
#include "ScriptFixture.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

// A stand-in for `agy`: `agy models` prints the model list, `agy acp` speaks ACP on stdio with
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
    output.write(json.dumps({'pid':os.getpid(),'argv':sys.argv[1:]}) + '\n')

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
    elif method in ('session/load','session/set_mode','session/set_config_option'):
        reply(id, {})
    elif method == 'session/prompt':
        pending = id
        if mode == 'prompt-auth': error(id, 'Authentication required')
        elif mode == 'quota': error(id, 'RESOURCE_EXHAUSTED: weekly quota exceeded', -32603)
        elif mode == 'secret': error(id, 'Network failed AIzaSyFixtureSecretValue0123456789abcdef ya29.fixture-token', -32603)
        else:
            update('hello ')
            update('world')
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
