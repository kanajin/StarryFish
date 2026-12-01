'use strict';

// Synthetic fixed-package migration experiment, never a product backup codec.
const ZeroOmegaIdb = (() => {
  const expected = [['keyval-store', 'keyval'], ['log-store', 'log-store'], ['sync-store', 'sync']];
  const limit = 16 * 1024 * 1024;
  const need = value => { if (!value) throw Error('invalid synthetic IDB image'); };
  const request = r => new Promise((resolve, reject) => {
    r.onsuccess = () => resolve(r.result);
    r.onerror = () => reject(Error('synthetic IDB request failed'));
  });
  const context = () => ({nodes: 0, seen: new WeakSet()});
  function encode(value, state = context(), depth = 0) {
    need(depth <= 32 && ++state.nodes <= 100000);
    if (value === null) return ['null'];
    if (typeof value === 'string' || typeof value === 'boolean') return [typeof value, value];
    if (typeof value === 'number' && Number.isFinite(value)) return ['number', Object.is(value, -0) ? '-0' : String(value)];
    need(typeof value === 'object' && !state.seen.has(value));
    state.seen.add(value);
    if (Array.isArray(value)) {
      need(Object.keys(value).length === value.length && Array.from({length: value.length}, (_, i) => Object.hasOwn(value, i)).every(Boolean));
      return ['array', value.map(v => encode(v, state, depth + 1))];
    }
    need(Object.getPrototypeOf(value) === Object.prototype);
    return ['object', Object.keys(value).sort().map(key => [key, encode(value[key], state, depth + 1)])];
  }
  function decode(tree, state = context(), depth = 0) {
    need(depth <= 32 && ++state.nodes <= 100000 && Array.isArray(tree));
    const [type, value] = tree;
    if (type === 'null') { need(tree.length === 1); return null; }
    need(tree.length === 2);
    if (type === 'string' || type === 'boolean') { need(typeof value === type); return value; }
    if (type === 'number') {
      need(typeof value === 'string'); const number = Number(value);
      need(Number.isFinite(number) && (value === '-0' ? Object.is(number, -0) : String(number) === value));
      return number;
    }
    need(Array.isArray(value));
    if (type === 'array') return value.map(v => decode(v, state, depth + 1));
    need(type === 'object'); const result = {}; let previous;
    for (const pair of value) {
      need(Array.isArray(pair) && pair.length === 2 && typeof pair[0] === 'string' && (previous === undefined || previous < pair[0]));
      previous = pair[0]; Object.defineProperty(result, pair[0], {value: decode(pair[1], state, depth + 1), enumerable: true, writable: true, configurable: true});
    }
    return result;
  }
  function imageRows(image) {
    need(typeof image === 'string' && new TextEncoder().encode(image).length <= limit);
    const texts = JSON.parse(image); need(Array.isArray(texts) && texts.length === expected.length);
    const state = context();
    const groups = texts.map((text, i) => {
      need(typeof text === 'string'); const doc = JSON.parse(text);
      need(Array.isArray(doc) && doc.length === 3 && doc[0] === expected[i][0] && doc[1] === expected[i][1] && Array.isArray(doc[2]) && doc[2].length <= 65536);
      return doc[2].map(row => {
        need(Array.isArray(row) && row.length === 2);
        const key = decode(row[0], state), value = decode(row[1], state);
        need(typeof key === 'string' || (typeof key === 'number' && Number.isFinite(key)));
        return [key, value];
      });
    });
    const local = groups[0];
    need(local.length === 1 && local[0][0] === 'localStorage' && local[0][1] && Object.getPrototypeOf(local[0][1]) === Object.prototype);
    need(Object.values(local[0][1]).every(v => typeof v === 'string') && JSON.parse(local[0][1]['omega.local.currentProfileName']) === 'direct' && JSON.parse(local[0][1]['omega.local.isSystemProfile']) === false);
    const canonicalState = context();
    need(JSON.stringify(groups.map((rows, i) => JSON.stringify([expected[i][0], expected[i][1], rows.map(([key, value]) => [encode(key, canonicalState), encode(value, canonicalState)])]))) === image);
    return groups;
  }
  async function read() {
    const images = [], schema = [], state = context(); let direct = false, stringValues = false, total = 0;
    for (const [name, storeName] of expected) {
      const opening = indexedDB.open(name, 1); opening.onupgradeneeded = () => opening.transaction.abort();
      const db = await request(opening);
      try {
        need(db.version === 1 && db.objectStoreNames.length === 1 && db.objectStoreNames[0] === storeName);
        const tx = db.transaction(storeName, 'readonly');
        const done = new Promise((resolve, reject) => { tx.oncomplete = resolve; tx.onabort = () => reject(Error('synthetic read aborted')); });
        const store = tx.objectStore(storeName); need(store.keyPath === null && !store.autoIncrement && !store.indexNames.length);
        const [keys, values] = await Promise.all([request(store.getAllKeys(undefined, 65537)), request(store.getAll(undefined, 65537))]);
        await done; need(keys.length === values.length && keys.length <= 65536);
        if (name === 'keyval-store') {
          need(keys.length === 1 && keys[0] === 'localStorage' && Object.getPrototypeOf(values[0]) === Object.prototype);
          stringValues = Object.values(values[0]).every(v => typeof v === 'string');
          direct = JSON.parse(values[0]['omega.local.currentProfileName']) === 'direct' && JSON.parse(values[0]['omega.local.isSystemProfile']) === false;
        }
        const rows = keys.map((key, i) => [encode(key, state), encode(values[i], state)]);
        const text = JSON.stringify([name, storeName, rows]); total += new TextEncoder().encode(text).length; need(total <= limit);
        images.push(text); schema.push({name, store: storeName, rows: keys.length});
      } finally { db.close(); }
    }
    const image = JSON.stringify(images); need(new TextEncoder().encode(image).length <= limit);
    const hash = Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(image))), x => x.toString(16).padStart(2, '0')).join('');
    return {schema, direct, stringValues, hash, image};
  }
  async function restore(image) {
    const groups = imageRows(image);
    for (const rows of groups) for (let i = 0; i < rows.length; ++i) {
      need(indexedDB.cmp(rows[i][0], rows[i][0]) === 0 && (!i || indexedDB.cmp(rows[i - 1][0], rows[i][0]) < 0));
    }
    need((await indexedDB.databases()).length === 0);
    for (let i = 0; i < expected.length; ++i) {
      const [name, store] = expected[i], opening = indexedDB.open(name, 1);
      opening.onupgradeneeded = event => { if (event.oldVersion !== 0) opening.transaction.abort(); else opening.result.createObjectStore(store); };
      const db = await request(opening);
      try {
        const tx = db.transaction(store, 'readwrite', {durability: 'strict'});
        const done = new Promise((resolve, reject) => { tx.oncomplete = resolve; tx.onabort = () => reject(Error('synthetic restore aborted')); });
        for (const [key, value] of groups[i]) tx.objectStore(store).add(value, key);
        await done;
      } finally { db.close(); }
    }
    return {restored: true};
  }
  async function component(expectedPort) {
    const call = (fn, argument) => new Promise((resolve, reject) => fn(argument, value => {
      chrome.runtime.lastError ? reject(Error('synthetic component unavailable')) : resolve(value);
    }));
    const worker = async (method, args) => {
      const response = await call(chrome.runtime.sendMessage.bind(chrome.runtime), {method, args});
      need(response && !response.error); return response.result;
    };
    let version = false, storage = false, configuration = false, state = false;
    try {
      version = chrome.runtime.getManifest().version === '3.5.2';
      const local = await call(chrome.storage.local.get.bind(chrome.storage.local), 'starryfishP0');
      storage = local.starryfishP0 === 'synthetic-sentinel';
      const options = await worker('getAll', []), profile = options['+starryfish-synthetic-auth'];
      configuration = !!profile && profile.name === 'starryfish-synthetic-auth' && profile.profileType === 'FixedProfile' &&
        profile.color === '#99ccee' && Array.isArray(profile.bypassList) && profile.bypassList.length === 0 &&
        profile.fallbackProxy?.scheme === 'http' && profile.fallbackProxy.host === '127.0.0.1' && profile.fallbackProxy.port === expectedPort &&
        profile.auth?.fallbackProxy?.username === 'synthetic-user' && profile.auth.fallbackProxy.password === 'synthetic-password';
      const current = await worker('getState', [['currentProfileName', 'isSystemProfile']]);
      state = current.currentProfileName === 'direct' && current.isSystemProfile === false;
    } catch (_) { return {ready: false, version, storage, configuration, state}; }
    if (!version || !storage || !configuration || !state) return {ready: false, version, storage, configuration, state};
    let applied = false, directRestored = false;
    try {
      await worker('applyProfile', ['starryfish-synthetic-auth', {update: false}]);
      const actual = (await call(chrome.proxy.settings.get.bind(chrome.proxy.settings), {incognito: false})).value;
      applied = actual.mode === 'fixed_servers' && actual.rules?.singleProxy?.scheme === 'http' &&
        actual.rules.singleProxy.host === '127.0.0.1' && actual.rules.singleProxy.port === expectedPort;
    } finally {
      await worker('applyProfile', ['direct', {update: false}]);
      directRestored = (await call(chrome.proxy.settings.get.bind(chrome.proxy.settings), {incognito: false})).value.mode === 'direct';
    }
    return {ready: true, version, storage, configuration, state, applied, directRestored};
  }
  return Object.freeze({encode, decode, imageRows, read, restore, component});
})();
if (typeof module !== 'undefined') module.exports = ZeroOmegaIdb;
