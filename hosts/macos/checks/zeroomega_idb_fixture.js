'use strict';
const assert = require('node:assert/strict');
const {encode, decode, imageRows, restore} = require('../src/zeroomega_idb_fixture.js');
if (process.argv[2] === '--seed-sync') {
  const fs = require('node:fs'), info = fs.lstatSync(process.argv[3]);
  assert(info.isFile() && info.nlink === 1 && info.uid === process.getuid() && !(info.mode & 0o077) && info.size <= 16 * 1024 * 1024);
  const texts = JSON.parse(fs.readFileSync(process.argv[3], 'utf8'));
  const sample = {unicode: '中文🍀', surrogate: '\ud800', nul: 'a\0b', values: [true, false, null, -0, 1.5, Number.MIN_VALUE, Number.MAX_VALUE, [], {}]};
  Object.defineProperty(sample, '__proto__', {value: 'own synthetic data', enumerable: true});
  texts[2] = JSON.stringify(['sync-store', 'sync', [[encode('starryfish-synthetic-sync'), encode(sample)]]]);
  const image = JSON.stringify(texts); imageRows(image); process.stdout.write(image); process.exit(0);
}
const value = {empty: '', unicode: '中文🍀', nul: 'a\0b', surrogate: '\ud800', values: [true, false, null, -0, 1.5, Number.MIN_VALUE, Number.MAX_VALUE, [], {}]};
Object.defineProperty(value, '__proto__', {value: {safe: true}, enumerable: true});
assert.deepEqual(decode(encode(value)), value);
assert.equal(Object.getPrototypeOf(decode(encode(value))), Object.prototype);
const shared = {}; const cyclic = {}; cyclic.self = cyclic;
for (const v of [undefined, NaN, Infinity, 1n, new Date(), new Map(), cyclic, [shared, shared], Array(1), Object.assign([], {extra: true})]) assert.throws(() => encode(v));
for (const v of [[], ['null', 0], ['boolean', 1], ['string', null], ['number', '01'], ['number', 'NaN'], ['number', 'Infinity'], ['number', '1.0'], ['array', {}], ['object', [['x', ['null']], ['x', ['null']]]], ['object', [['z', ['null']], ['a', ['null']]]], ['unknown', []]]) assert.throws(() => decode(v));
let deep = null; for (let i = 0; i < 34; ++i) deep = [deep]; assert.throws(() => encode(deep));
assert.throws(() => encode(Array.from({length: 100001}, () => null)));
const state = {'omega.local.currentProfileName': '"direct"', 'omega.local.isSystemProfile': 'false', nul: 'a\0b'};
const image = JSON.stringify([JSON.stringify(['keyval-store', 'keyval', [[encode('localStorage'), encode(state)]]]), JSON.stringify(['log-store', 'log-store', []]), JSON.stringify(['sync-store', 'sync', []])]);
assert.deepEqual(imageRows(image)[0][0], ['localStorage', state]);
assert.throws(() => imageRows(' '+image));
for (const v of ['', '[]', JSON.stringify(['[]', '[]', '[]']), 'x'.repeat(16 * 1024 * 1024 + 1)]) assert.throws(() => imageRows(v));
(async () => {
  let opened = 0;
  global.indexedDB = {cmp: (a, b) => a < b ? -1 : a > b ? 1 : 0, databases: async () => [{name: 'occupied'}], open: () => { ++opened; throw Error('must not write'); }};
  await assert.rejects(restore(image));
  global.indexedDB.databases = async () => [];
  const repeated = JSON.stringify([JSON.parse(image)[0], JSON.stringify(['log-store', 'log-store', [[encode('a'), encode(1)], [encode('a'), encode(2)]]]), JSON.stringify(['sync-store', 'sync', []])]);
  await assert.rejects(restore(repeated));
  assert.equal(opened, 0);
  console.log('PASS synthetic ZeroOmega typed trees, exact strings/numbers, unsupported shapes, budgets and pre-write rejection');
})().catch(error => { console.error(error); process.exitCode = 1; });
