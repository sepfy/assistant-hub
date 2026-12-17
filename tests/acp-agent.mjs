#!/usr/bin/env node
import {createInterface} from 'node:readline';
const send = data => console.log(JSON.stringify({jsonrpc:'2.0', ...data}));
const sessionId = 'voice-test';
let prompt;
const chunk = (text, id=sessionId, sessionUpdate='agent_message_chunk') =>
  send({method:'session/update', params:{sessionId:id, update:{sessionUpdate, content:{type:'text', text}}}});
for await (const line of createInterface({input:process.stdin})) {
  const {method, id, params, result} = JSON.parse(line);
  if (method === 'initialize') send({id, result:{protocolVersion:1, agentCapabilities:{}}});
  if (method === 'session/new') send({id, result:{sessionId}});
  if (method === 'session/prompt') {
    prompt = id;
    const text = params.prompt.at(-1).text;
    if (text === 'permission') {
      send({method:'session/request_permission', id:99, params:{sessionId,
        toolCall:{toolCallId:'one', title:'Test permission'}, options:[
          {kind:'allow_always', optionId:'never', name:'Always'},
          {kind:'allow_once', optionId:'once', name:'Once'},
          {kind:'reject_once', optionId:'no', name:'No'}]}});
    } else if (text === 'wait') {
      const update = update=>send({method:'session/update',params:{sessionId,update}});
      update({sessionUpdate:'plan',entries:[{status:'completed'},{status:'in_progress'}]});
      update({sessionUpdate:'tool_call',kind:'search',toolCallId:'first',title:'websearch'});
      update({sessionUpdate:'tool_call_update',status:'completed',toolCallId:'first'});
      update({sessionUpdate:'tool_call_update',status:'completed',toolCallId:'first'});
      console.error('waiting for cancel');
    } else {
      chunk('ignore', 'other');
      chunk('private', sessionId, 'agent_thought_chunk');
      chunk('response ');
      chunk(text);
      send({id, result:{stopReason:'end_turn'}});
    }
  }
  if (method === 'session/cancel') send({id:prompt, result:{stopReason:'cancelled'}});
  if (!method && id === 99) {
    chunk(result.outcome.optionId ?? result.outcome.outcome);
    send({id:prompt, result:{stopReason:'end_turn'}});
  }
}
