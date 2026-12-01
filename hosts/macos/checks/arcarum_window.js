'use strict';
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync('hosts/macos/src/arcarum_window.js','utf8');
const expected=`chrome-extension://${'a'.repeat(32)}/src/panel/index.html`;
function fixture(){
  const f={time:0,calls:[],tab:{id:7,windowId:9,url:expected},win:{id:9,incognito:false},
    storage:{panelWindowId:17,spellbookCatalog:{synthetic:true}},hook:()=>{}};
  const call=(name,fn)=>async(...args)=>{f.calls.push(name);const value=fn(...args);await f.hook(name);return value;};
  const c={document:{},location:{href:expected},performance:{now:()=>f.time},chrome:{runtime:{id:'a'.repeat(32)},
    tabs:{getCurrent:call('tab',()=>f.tab)},windows:{getCurrent:call('window',()=>f.win)},storage:{local:{
      get:call('read',key=>({[key]:f.storage[key]})),set:call('write',value=>{Object.assign(f.storage,value);})}}}};
  c.window=c;c.top=c;vm.createContext(c);f.context=c;f.run=()=>vm.runInContext(source,c)(expected);return f;
}
let count=0;async function test(name,fn){await fn();++count;console.log('PASS '+name);}
(async()=>{
  await test('register only the current panel and preserve map data',async()=>{
    const f=fixture();assert.equal(await f.run(),'ready');assert.deepEqual(f.storage,{panelWindowId:9,spellbookCatalog:{synthetic:true}});
    assert.deepEqual(f.calls,['tab','window','read','write','read']);
    f.calls=[];assert.equal(await f.run(),'ready');assert.deepEqual(f.calls,['tab','window','read','read']);
  });
  await test('wrong document, frame and extension identity perform no API calls',async()=>{
    for(const change of [f=>{f.context.location.href='https://invalid.test/';},f=>{f.context.top={};},
      f=>{f.context.chrome.runtime.id='b'.repeat(32);},f=>{delete f.context.chrome;}]){
      const f=fixture();change(f);assert.equal(await f.run(),'unknown');assert.deepEqual(f.calls,[]);
    }
  });
  await test('invalid or foreign Chrome tab/window references cannot write',async()=>{
    for(const change of [f=>{f.tab=null;},f=>{f.tab.id=0;},f=>{f.tab.windowId=2147483648;},f=>{f.tab.url=expected+'?other';},
      f=>{f.win.id=11;},f=>{f.win.incognito=true;},f=>{delete f.win.incognito;}]){
      const f=fixture();change(f);assert.equal(await f.run(),'unknown');assert.ok(!f.calls.includes('write'));
    }
  });
  await test('navigation, Document replacement and deadlines stop pre-write continuations',async()=>{
    for(const phase of ['tab','window','read'])for(const change of [f=>{f.context.location.href+='?other';},
      f=>{f.context.document={};},f=>{f.time=2000;}]){
      const f=fixture();f.hook=async name=>{if(name===phase)change(f);};assert.equal(await f.run(),'unknown');assert.ok(!f.calls.includes('write'));
    }
  });
  await test('late, rejected or conflicting writes are unknown without replay or rollback',async()=>{
    for(const mode of ['navigate','timeout','reject','conflict']){
      const f=fixture();f.hook=async name=>{if(name!=='write')return;
        if(mode==='navigate')f.context.location.href+='?other';else if(mode==='timeout')f.time=2000;
        else if(mode==='reject')throw Error('synthetic unknown write');else f.storage.panelWindowId=12;};
      assert.equal(await f.run(),'unknown');assert.equal(f.calls.filter(name=>name==='write').length,1);
      assert.deepEqual(f.storage.spellbookCatalog,{synthetic:true});assert.equal(f.storage.panelWindowId,mode==='conflict'?12:9);
    }
  });
  console.log(`PASS ${count} Arcarum window binding groups`);
})().catch(error=>{console.error(error);process.exitCode=1;});
