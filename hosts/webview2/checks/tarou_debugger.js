'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const script = fs.readFileSync(path.join(__dirname, '../../../app/src/tarou_debugger_binding.js'), 'utf8');
const id = 'abcdefghijklmnopabcdefghijklmnop';
const expected = `chrome-extension://${id}/src/views/sidePanel/main.html?47`;
function fixture({owned = false, failure = '', failAt = '', mutate = () => {}} = {}) {
  const calls = [], detach = [];
  const state = {window: {}, location: {href: expected}, chrome: {runtime: {id},
    tabs: {get: async target => {calls.push('tab');return {id: target, url: state.game};}},
    debugger: {
      onDetach: {addListener: callback => detach.push(callback)},
      attach: async (target, version) => {calls.push('attach');assert.equal(target.tabId, 47);assert.equal(version, '1.3');mutate(state, 'attach');if (failAt === 'attach') throw Error('unknown');owned = true;},
      sendCommand: async (target, method) => {
        calls.push(method);assert.equal(target.tabId, 47);mutate(state, method);
        if (method === failAt) throw Error('unknown');
        if (!owned) throw Error(failure || 'Debugger is not attached to the tab with id: 47.');
        return method === 'Runtime.getIsolateId' ? {id: 'synthetic-isolate'} : {};
      },
    }}, game: 'https://game.granbluefantasy.jp/#mypage'};
  vm.createContext(state);
  return {state, calls, detach, run: (target = 47) => vm.runInContext(script + `(${target},${JSON.stringify(expected)})`, state)};
}
let count = 0;
async function check(name, work) {await work();++count;console.log('PASS ' + name);}
(async () => {
  await check('wrong helper document and invalid target never call extension APIs', async () => {
    for (const url of ['https://game.granbluefantasy.jp/', expected + '#changed', expected.replace('?47', '?48')]) {
      const f = fixture();f.state.location.href = url;assert.equal(await f.run(), 'rejected');assert.deepEqual(f.calls, []);
    }
    for (const target of [0, -1, 2147483648, 1.5]) {const f = fixture();assert.equal(await f.run(target), 'rejected');assert.deepEqual(f.calls, []);}
  });
  await check('only exact owned-session absence permits one passive attachment', async () => {
    const f = fixture();assert.equal(await f.run(), 'ready');
    assert.deepEqual(f.calls, ['tab', 'Runtime.getIsolateId', 'tab', 'attach', 'Network.enable']);
    assert.equal(await f.run(), 'ready');assert.equal(f.calls.filter(x => x === 'attach').length, 1);
  });
  await check('existing Tarou ownership is reused without attaching or detaching', async () => {
    const f = fixture({owned: true});assert.equal(await f.run(), 'ready');assert.ok(!f.calls.includes('attach'));
    assert.deepEqual(f.calls.filter(x => x !== 'tab'), ['Runtime.getIsolateId', 'Network.enable']);
  });
  await check('unknown read, attach and enable failures are never replayed', async () => {
    for (const options of [{failure: 'Detached while handling command.'}, {failAt: 'attach'}, {failAt: 'Network.enable'}]) {
      const f = fixture(options);assert.equal(await f.run(), 'unknown');const calls = f.calls.slice();
      assert.equal(await f.run(), 'unknown');assert.deepEqual(f.calls, calls);
    }
  });
  await check('spoofed or changed game origins do not gain an attachment', async () => {
    for (const game of ['https://game.granbluefantasy.jp.evil/', 'https://game.granbluefantasy.jp@evil/', 'http://game.granbluefantasy.jp/', 'about:blank']) {
      const f = fixture();f.state.game = game;assert.equal(await f.run(), 'rejected');assert.deepEqual(f.calls, ['tab']);
    }
    const f = fixture({mutate: (state, method) => {if (method === 'Runtime.getIsolateId') state.game = 'https://example.test/';}});
    assert.equal(await f.run(), 'rejected');assert.ok(!f.calls.includes('attach'));
  });
  await check('navigation during attach cannot enable Network in a replacement document', async () => {
    const f = fixture({mutate: (state, method) => {if (method === 'attach') state.location.href += '#changed';}});
    assert.equal(await f.run(), 'unknown');assert.ok(!f.calls.includes('Network.enable'));
  });
  await check('concurrent requests share one in-flight operation', async () => {
    const f = fixture();assert.deepEqual(await Promise.all([f.run(), f.run()]), ['ready', 'ready']);
    assert.equal(f.calls.filter(x => x === 'attach').length, 1);
  });
  await check('detach invalidates ready state without an automatic reattach', async () => {
    const f = fixture();assert.equal(await f.run(), 'ready');f.detach[0]({tabId: 47});const before = f.calls.length;
    assert.equal(await f.run(), 'unknown');assert.equal(f.calls.length, before);
  });
  await check('cached readiness still checks the game origin', async () => {
    const f = fixture();assert.equal(await f.run(), 'ready');f.state.game = 'https://example.test/';
    assert.equal(await f.run(), 'rejected');assert.equal(f.calls.filter(x => x === 'attach').length, 1);
  });
  console.log(`${count} Tarou debugger boundary checks; browser runtime NOT_EVALUATED`);
})().catch(error => {console.error(error);process.exitCode = 1;});
