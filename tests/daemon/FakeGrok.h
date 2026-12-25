#pragma once
#include "ScriptFixture.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

// A `grok` that answers `--version` and speaks ACP as Grok Build 1.0.116 does. `mode` changes one
// behavior; every launch and every message is appended to `log`, one JSON object a line.
inline bool writeFakeGrok(const QString& path, const QString& log, const QString& mode = {}) {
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

def record(obj):
    with open(log_path, 'a') as output:
        output.write(json.dumps(obj) + '\n')

if '--version' in sys.argv:
    if mode == 'refuses-flags': sys.exit(2)
    if mode == 'other-program': print('grok is a pattern matcher 2.1')
    elif mode == 'old': print('grok 1.0.100 (abc1234)')
    elif mode == 'newer': print('grok 1.0.130 (abc1234)')
    elif mode == 'unified': print('grok 2.0.25 (abc1234, public 1.0.116) [unified]')
    else: print('grok 1.0.116 (abc1234)')
    sys.exit(0)

record({'pid':os.getpid(), 'argv':sys.argv[1:], 'trust':os.environ.get('GROK_FOLDER_TRUST')})

def emit(obj):
    print(json.dumps(obj), flush=True)

def reply(id, obj):
    emit({'jsonrpc':'2.0','id':id,'result':obj})

def error(id, code, message, data=None):
    obj = {'code':code,'message':message}
    if data is not None: obj['data'] = data
    emit({'jsonrpc':'2.0','id':id,'error':obj})

def update(session, value):
    emit({'jsonrpc':'2.0','method':'session/update','params':{'sessionId':session,'update':value}})

def chunk(session, text):
    update(session, {'sessionUpdate':'agent_message_chunk','content':{'type':'text','text':text}})

def options(model, effort):
    return [{'id':'model','currentValue':model,
             'options':[{'value':'grok-4.6'},{'value':'grok-4.5'}]},
            {'id':'reasoning_effort','category':'thought_level','currentValue':effort,
             'options':[{'value':'high'},{'value':'medium'},{'value':'low'}]}]

def efforts(*values):
    return [{'id':value,'value':value} for value in values]

model = 'grok-4.6'
effort = 'high'
prompt = None
for line in sys.stdin:
    msg = json.loads(line)
    logged = json.loads(json.dumps(msg))
    for server in logged.get('params', {}).get('mcpServers', []):
        for entry in server.get('env', []):
            entry['value'] = '[redacted]'
    record(logged)
    method = msg.get('method')
    id = msg.get('id')
    params = msg.get('params', {})
    if method is None:
        # The answer to the permission request below.
        outcome = msg.get('result', {}).get('outcome', {})
        chunk('grok-session', 'ran' if outcome.get('optionId') == 'allow-once' else 'refused')
        # The real program ends the turn as cancelled when a request is rejected.
        stop = 'cancelled' if mode == 'reject-ends' else 'end_turn'
        reply(prompt, {'stopReason':stop})
    elif method == 'initialize':
        if mode == 'hang': continue
        meta = {'modelState':{'currentModelId':'grok-4.6','availableModels':[
            {'modelId':'grok-4.6','name':'Grok 4.6','_meta':{'reasoningEffort':'high',
             'reasoningEfforts':efforts('high','medium','low')}},
            {'modelId':'grok-4.5','name':'Grok 4.5'}]}}
        meta['defaultAuthMethodId'] = None if mode == 'signed-out' else \
            'xai.api_key' if mode == 'api-key' else 'cached_token'
        reply(id, {'protocolVersion':2 if mode == 'acp-2' else 1,
                   'agentCapabilities':{'loadSession':True,'promptCapabilities':{'image':True}},
                   '_meta':meta})
    elif method == 'authenticate':
        if mode == 'auth-refused': error(id, -32000, 'Authentication required')
        else:
            open(log_path + '.authenticated', 'w').close()
            reply(id, {})
    elif method == 'session/new':
        signed_in = os.path.exists(log_path + '.authenticated')
        if mode in ('signed-out', 'auth-refused') or (mode == 'cached-token' and not signed_in):
            error(id, -32000, 'Authentication required')
        else: reply(id, {'sessionId':'grok-session','configOptions':options(model, effort)})
    elif method == 'session/load':
        if mode == 'cached-token' and not os.path.exists(log_path + '.authenticated'):
            error(id, -32000, 'Authentication required')
        else: reply(id, {'configOptions':options(model, effort)})
    elif method == 'session/set_config_option':
        if params['configId'] == 'model': model = params['value']
        else: effort = params['value']
        reply(id, {'configOptions':options(model, effort)})
    elif method == 'session/prompt':
        session = params['sessionId']
        text = params['prompt'][-1]['text']
        prompt = id
        if mode == 'limit': error(id, -32003, 'Rate limited', 'Try again later xai-fixtureSecret123')
        elif mode == 'unauthorized': error(id, -32603, 'Internal error', {'http_status':401})
        elif mode == 'failure': error(id, -32603, 'Internal error', {'message':'upstream broke'})
        elif mode == 'exit': sys.exit(3)
        elif text == 'die':
            chunk(session, 'partial')
            sys.exit(3)
        elif mode == 'retry':
            emit({'jsonrpc':'2.0','method':'_x.ai/session_notification','params':{
                'sessionId':session,'update':{'sessionUpdate':'retry_state','type':'retrying',
                'attempt':2,'max_retries':25,'reason':'server overloaded'}}})
        elif text == 'hold': chunk(session, 'waiting')
        elif text == 'tool':
            update(session, {'sessionUpdate':'tool_call','toolCallId':'call-1','title':'Run tests',
                             'kind':'execute','status':'pending','rawInput':{'command':'make'}})
            emit({'jsonrpc':'2.0','id':77,'method':'session/request_permission','params':{
                'sessionId':session,
                'toolCall':{'toolCallId':'call-1','title':'Run tests','kind':'execute',
                            'rawInput':{'command':'make'}},
                'options':[{'optionId':'allow-once','name':'Allow','kind':'allow_once'},
                           {'optionId':'reject-once','name':'Reject','kind':'reject_once'}]}})
        else:
            chunk(session, 'hello ')
            chunk(session, 'world')
            reply(id, {'stopReason':'end_turn'})
    elif method == 'session/cancel':
        reply(prompt, {'stopReason':'cancelled'})
    elif id is not None:
        error(id, -32601, 'Method not found')
)PY")
                   .arg(quoted(log), quoted(mode))
                   .toUtf8());
    return finalizeScriptFixture(file);
}
