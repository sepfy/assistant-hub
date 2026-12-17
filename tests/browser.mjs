// Optional acceptance test. Use a dedicated Assistant Hub process and synthetic audio only.
// Each recognized utterance can incur a real Responses API charge.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {mkdtemp,rm,access} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,resolve} from 'node:path';
import {setTimeout as wait} from 'node:timers/promises';

const base='http://127.0.0.1:'+(process.env.ASSISTANT_HUB_PORT||41792);
const sample=resolve(process.argv[2]||'mic.wav');
const count=Number(process.argv[3]||1);
await access(sample);
const status=()=>fetch(base+'/test/status').then(r=>r.json());
const old=await status();
assert.equal(old.backend,'assistant-hub');
assert.ok(!old.callID,'Use a separate idle server');
const profile=await mkdtemp(join(tmpdir(),'assistant-hub-chrome-'));
const chrome=spawn('google-chrome',['--headless','--disable-gpu','--no-first-run',
  '--user-data-dir='+profile,'--remote-debugging-port=0','--use-fake-device-for-media-stream',
  '--use-fake-ui-for-media-stream','--use-file-for-fake-audio-capture='+sample,base],
  {stdio:['ignore','ignore','pipe']});
const closed=once(chrome,'close');
let ws;
try {
  let log='';
  const devtools=await new Promise((resolve,reject)=>{
    const timeout=setTimeout(()=>reject(Error('Chrome did not start')),8000);
    chrome.stderr.on('data',data=>{
      log+=data;
      const match=log.match(/DevTools listening on ws:\/\/127\.0\.0\.1:(\d+)\//);
      if(match){clearTimeout(timeout);resolve('http://127.0.0.1:'+match[1]);}
    });
  });
  await wait(1500);
  const tabs=await fetch(devtools+'/json').then(r=>r.json());
  ws=new WebSocket(tabs.find(x=>x.url.startsWith(base)).webSocketDebuggerUrl);
  await new Promise((resolve,reject)=>{ws.onopen=resolve;ws.onerror=reject;});
  let id=0;
  const evaluate=expression=>new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>reject(Error('Chrome timed out')),6000);
    ws.onmessage=m=>{
      const a=JSON.parse(m.data);
      if(a.id!==id)return;
      clearTimeout(timer);
      if(a.error||a.result.exceptionDetails)reject(Error('Browser evaluation failed'));
      else resolve(a.result.result.value);
    };
    ws.send(JSON.stringify({id:++id,method:'Runtime.evaluate',params:{expression,awaitPromise:true,returnByValue:true}}));
  });
  const toggle=()=>evaluate('document.getElementById("power").click()');
  await toggle();
  let cursor=old.events.at(-1)?.id||0,completed=0;
  const results=[];
  for(let i=0;i<40+count*20&&completed<count;i++){
    await wait(500);
    const s=await status();
    for(const e of s.events.filter(x=>x.id>cursor)){
      cursor=e.id;
      if(e.state.endsWith('_ms'))console.log(e.state,e.text);
      if(e.state==='stop_to_first_rtp_ms')results.push(Number(e.text));
      if(e.state==='speech_done')completed++;
      assert.ok(!e.state.endsWith('error'),e.state);
    }
  }
  await wait(500);
  const stats=await evaluate('(async()=>[...(await pc.getStats()).values()].filter(x=>x.type==="inbound-rtp").map(x=>[x.packetsReceived,x.totalAudioEnergy]))()');
  await toggle();
  await wait(400);
  assert.ok(stats.some(([packets,energy])=>packets>0&&energy>0));
  assert.equal(completed,count);
  assert.equal(results.length,count);
  console.log('Inbound audio',stats,'VAD stop to first RTP (ms)',results);
} finally {
  ws?.close();
  chrome.kill();
  await closed;
  await rm(profile,{recursive:true,force:true,maxRetries:3});
}
