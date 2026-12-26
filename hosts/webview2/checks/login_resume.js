'use strict';
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const script=fs.readFileSync('app/src/login_channel_visible.js','utf8');
const expected='ログインするアカウントを選択してください。';
function node(change={}){return {children:[],textContent:expected,getBoundingClientRect:()=>({width:100,height:20}),style:{visibility:'visible',display:'block'},checkVisibility:()=>true,...change};}
function run(nodes,origin='https://game.granbluefantasy.jp',subframe=false){
  let reads=0;
  const state={location:{origin},document:{querySelectorAll:selector=>{assert.equal(selector,'div,p,span');++reads;return nodes;}},getComputedStyle:n=>n.style};
  state.window=state;state.top=subframe?{}:state;
  Object.defineProperty(state,'localStorage',{get(){throw Error('storage must not be read');}});
  return {value:vm.runInNewContext(script,state),reads};
}
let count=0;function test(name,work){work();++count;console.log('PASS '+name);}
test('only exact first-party top documents inspect public text',()=>{
  for(const origin of ['https://invalid.test','http://game.granbluefantasy.jp','https://game.granbluefantasy.jp.evil.invalid'])assert.deepEqual(run([node()],origin),{value:false,reads:0});
  assert.deepEqual(run([node()],undefined,true),{value:false,reads:0});
  assert.equal(run([node()],'https://gbf.game.mbga.jp').value,true);
});
test('only the exact visible leaf instruction returns true',()=>{
  assert.equal(run([node({textContent:' '+expected+' '})]).value,true);
  for(const change of [{textContent:expected+'x'},{textContent:'ログイン'},{children:[{}]},{getBoundingClientRect:()=>({width:0,height:10})},{checkVisibility:()=>false},{style:{visibility:'hidden',display:'block'}},{style:{visibility:'visible',display:'none'}}])assert.equal(run([node(change)]).value,false);
});
test('scan is bounded and does not inspect account storage',()=>{
  const nodes=Array.from({length:2048},()=>node({textContent:'synthetic public text'}));nodes.push(node());
  assert.equal(run(nodes).value,false);nodes[2047]=node();assert.equal(run(nodes).value,true);
});
console.log(`${count} login-resume script checks; real login NOT_EVALUATED`);
