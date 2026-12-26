'use strict';
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync('hosts/macos/src/helper_ready.js','utf8');
const id='a'.repeat(32),origin=`chrome-extension://${id}/`;
function fixture(role=0){
  let now=0,next=0;const timers=new Map(),messages=[];
  const content={isConnected:true,childElementCount:1};
  const root={isConnected:true,contains:item=>item===content};
  const expected=origin+(role===0?'src/views/sidePanel/main.html?7':'src/panel/index.html');
  const f={role,expected,root,content,messages,waits:0,reads:0,onWait:null,status:{ok:true,listening:false,tabId:null}};
  const context={location:{href:expected},performance:{now:()=>now},
    document:{getElementById(name){++f.reads;return ['app','map'].includes(name)?root:content;}},
    chrome:{runtime:{id,sendMessage(message){messages.push(message);return f.status;}}},
    setTimeout(callback,delay){const token=++next;timers.set(token,{callback,delay});return token;},
    clearTimeout(token){timers.delete(token);},
  };
  context.window=context;context.top=context;vm.createContext(context);
  f.context=context;f.run=async (target=7,url=expected,selectedRole=role)=>{
    let done=false,value,error;vm.runInContext(source,context)(selectedRole,target,url).then(v=>{done=true;value=v;},e=>{done=true;error=e;});
    for(let i=0;i<110 && !done;++i){
      // Drain settled Promise continuations before advancing virtual timers.
      for(let n=0;n<8;++n)await Promise.resolve();
      if(done)break;
      assert.ok(timers.size,'unexpected unresolved operation');
      const [token,timer]=timers.entries().next().value;timers.delete(token);now+=timer.delay;++f.waits;if(f.onWait)f.onWait();timer.callback();
    }
    assert.ok(done,'readiness exceeded its bound');if(error)throw error;return value;
  };return f;
}
let count=0;async function test(name,fn){await fn();++count;console.log('PASS '+name);}
(async()=>{
  await test('wrong document, role, target and extension identity read nothing',async()=>{
    for(const mutate of [f=>{f.context.top={};},f=>{f.context.location.href='https://invalid.test/';},f=>{delete f.context.chrome;},f=>{f.context.chrome.runtime.id='invalid';}]){
      const f=fixture();mutate(f);assert.equal(await f.run(),'rejected');assert.equal(f.reads,0);assert.equal(f.messages.length,0);
    }
    for(const target of [0,-1,1.5,2147483648]){const f=fixture();assert.equal(await f.run(target),'rejected');assert.equal(f.reads,0);}
    const f=fixture();assert.equal(await f.run(7,f.expected,2),'rejected');assert.equal(f.reads,0);
  });
  await test('mounted Tarou UI needs no worker or game request',async()=>{
    const f=fixture();assert.equal(await f.run(),'ready');assert.equal(f.messages.length,0);assert.equal(f.waits,0);
  });
  await test('empty, detached and unrelated UI never become ready',async()=>{
    for(const mutate of [f=>{f.content.childElementCount=0;},f=>{f.content.isConnected=false;},f=>{f.root.contains=()=>false;}]){
      const f=fixture();mutate(f);assert.equal(await f.run(),'unknown');assert.equal(f.waits,50);assert.equal(f.messages.length,0);
    }
  });
  await test('delayed mount is accepted within the read-only budget',async()=>{
    const f=fixture();f.content.childElementCount=0;f.onWait=()=>{if(f.waits===3)f.content.childElementCount=1;};
    assert.equal(await f.run(),'ready');assert.equal(f.waits,3);
  });
  await test('navigation or Document replacement revokes a waiting check',async()=>{
    for(const mutate of [f=>{f.context.location.href=origin+'other.html';},f=>{f.context.document={};}]){
      const f=fixture();f.content.childElementCount=0;f.onWait=()=>mutate(f);assert.equal(await f.run(),'rejected');assert.equal(f.waits,1);
    }
  });
  await test('Arcarum uses exactly one original read-only status request',async()=>{
    for(const status of [{ok:true,listening:false,tabId:null},{ok:true,listening:true,tabId:7},{ok:true,listening:false,tabId:7}]){
      const f=fixture(1);f.status=status;assert.equal(await f.run(),'ready');assert.equal(JSON.stringify(f.messages),'[{"type":"LISTEN_STATUS"}]');
    }
  });
  await test('static Arcarum HTML alone cannot request or claim worker readiness',async()=>{
    const f=fixture(1);f.content.childElementCount=0;assert.equal(await f.run(),'unknown');assert.equal(f.messages.length,0);
  });
  await test('invalid, rejected and never-returning worker results remain unknown without retry',async()=>{
    for(const status of [null,{}, {ok:true,listening:true,tabId:null},{ok:true,listening:1,tabId:7},{ok:true,listening:true,tabId:2147483648},new Promise(()=>{})]){
      const f=fixture(1);f.status=status;assert.equal(await f.run(),'unknown');assert.equal(f.messages.length,1);
    }
    const f=fixture(1);f.context.chrome.runtime.sendMessage=()=>{throw Error('synthetic');};assert.equal(await f.run(),'unknown');
  });
  await test('late worker reply cannot authorize the changed document',async()=>{
    const f=fixture(1);f.context.chrome.runtime.sendMessage=()=>{f.context.location.href=origin+'other.html';return {ok:true,listening:false};};assert.equal(await f.run(),'rejected');
  });
  console.log(`${count} helper startup readiness checks; browser runtime NOT_EVALUATED`);
})().catch(error=>{console.error(error);process.exitCode=1;});
