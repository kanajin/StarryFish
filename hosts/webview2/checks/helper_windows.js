'use strict';
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync('app/src/helper_window_binding.js','utf8');
const id='a'.repeat(32),origin=`chrome-extension://${id}/`,expected=origin+'src/views/sidePanel/main.html?7';
const tool=origin+'src/views/popup/main.html?ExportRecord';
function fixture(){
 const calls=[],result=Promise.resolve({id:17});
 const api={create:function(...args){calls.push({receiver:this,args});return result;}};
 const context={URL,location:{href:expected},chrome:{runtime:{id},windows:api}};
 context.window=context;context.top=context;vm.createContext(context);
 const bind=vm.runInContext(source,context);return {context,api,calls,result,bind};
}
let count=0;function test(name,fn){fn();++count;console.log('PASS '+name);}
test('wrong source and foreign entry cannot patch the original API',()=>{
 for(const change of [f=>{f.context.location.href='https://invalid.test/';},f=>{f.context.top={};}]){
  const f=fixture(),original=f.api.create;change(f);assert.equal(f.bind(expected,[tool]),'rejected');assert.equal(f.api.create,original);
 }
 const f=fixture(),original=f.api.create;assert.equal(f.bind(expected,['https://invalid.test/']),'rejected');assert.equal(f.api.create,original);
});
test('allowed original entry calls the genuine API once and preserves its Promise and options',()=>{
 const f=fixture();assert.equal(f.bind(expected,[tool]),'ready');
 const options={url:'src/views/popup/main.html?ExportRecord',type:'popup',width:800,setSelfAsOpener:false};
 assert.equal(f.api.create(options),f.result);assert.equal(f.calls.length,1);assert.equal(f.calls[0].receiver,f.api);
 assert.equal(f.calls[0].args[0].setSelfAsOpener,true);assert.equal(options.setSelfAsOpener,false);assert.equal(f.calls[0].args[0].width,800);
});
test('callback form keeps native arguments and return value',()=>{
 const f=fixture(),callback=()=>{};f.bind(expected,[tool]);assert.equal(f.api.create({url:tool,type:'popup'},callback),f.result);
 assert.equal(f.calls[0].args[1],callback);
});
test('unknown, multi-tab, moved-tab and incognito requests acquire no added opener',()=>{
 const f=fixture();f.bind(expected,[tool]);
 for(const options of [{url:tool+'#extra',type:'popup'},{url:[tool],type:'popup'},{url:tool,type:'popup',tabId:3},{url:tool,type:'popup',incognito:true},{url:tool,type:'normal'},null]){
  f.api.create(options);assert.equal(f.calls.at(-1).args[0],options);
 }
});
test('navigation revokes the added opener without replay or API substitution',()=>{
 const f=fixture();f.bind(expected,[tool]);f.context.location.href=origin+'other.html';
 const options={url:tool,type:'popup'};f.api.create(options);assert.equal(f.calls[0].args[0],options);assert.equal(f.calls.length,1);
});
test('repeat installation is stable and a replaced binding is not silently overwritten',()=>{
 const f=fixture();f.bind(expected,[tool]);const installed=f.api.create;
 assert.equal(f.bind(expected,[tool]),'ready');assert.equal(f.api.create,installed);
 f.api.create=()=>{};assert.equal(f.bind(expected,[tool]),'unknown');assert.equal(f.calls.length,0);
});
test('read-only API refuses installation rather than claiming success',()=>{
 const f=fixture();Object.defineProperty(f.api,'create',{writable:false});assert.equal(f.bind(expected,[tool]),'unknown');assert.equal(f.calls.length,0);
});
console.log(`${count} helper-window boundary checks; browser runtime NOT_EVALUATED`);
