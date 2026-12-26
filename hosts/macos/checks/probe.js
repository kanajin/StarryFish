async function probe(origin, phase) {
  const result = {extension:false, worker:false, direct:false, http:false, pac:false, socks:false, restore:false, authentication:false, custom:false, profile_state:false, tls:false, cancellation:false};
  result.chromePresent = typeof chrome !== 'undefined';
  result.runtimePresent = result.chromePresent && !!chrome.runtime;
  result.proxyPresent = result.chromePresent && !!chrome.proxy;
  if (typeof chrome === 'undefined' || !chrome.runtime || !chrome.proxy) return result;
  result.extension = chrome.runtime.getManifest().version === '3.5.2';
  const call = (fn, arg) => new Promise((resolve, reject) => fn(arg, value => {
    const error = chrome.runtime.lastError;
    error ? reject(new Error('fixture API failed')) : resolve(value);
  }));
  const get = () => call(chrome.proxy.settings.get.bind(chrome.proxy.settings), {incognito:false});
  const set = value => call(chrome.proxy.settings.set.bind(chrome.proxy.settings), {value, scope:'regular'});
  const text = async route => (await fetch(origin + route, {cache:'no-store', signal:AbortSignal.timeout(5000)})).text();
  const worker = async (method, args) => {
    const response = await call(chrome.runtime.sendMessage.bind(chrome.runtime), {method, args});
    if (!response || Object.hasOwn(response, 'error')) throw new Error('worker rejected');
    return response.result;
  };
  const select = name => worker('applyProfile', [name, {update:false}]);
  const port = Number(new URL(origin).port);
  try {
    // Calls the fixed package's real MV3 worker, without modifying its source.
    const reply = await call(chrome.runtime.sendMessage.bind(chrome.runtime), {method:'getAll', args:[]});
    result.worker = !!reply && !reply.error;
    const stored = await call(chrome.storage.local.get.bind(chrome.storage.local), 'starryfishP0');
    const options = await worker('getAll', []);
    const name = 'starryfish-synthetic-auth';
    const profile = {name, profileType:'FixedProfile', color:'#99ccee', bypassList:[],
      fallbackProxy:{scheme:'http', host:'127.0.0.1', port:port+1},
      auth:{fallbackProxy:{username:'synthetic-user', password:'synthetic-password'}}};
    if (phase === 'fresh') {
      result.profile_state = stored.starryfishP0 === undefined && options['+'+name] === undefined;
      await worker('patch', [{['+'+name]:[profile]}]);
      await call(chrome.storage.local.set.bind(chrome.storage.local), {starryfishP0:'synthetic-sentinel'});
    } else {
      result.profile_state = stored.starryfishP0 === 'synthetic-sentinel' &&
        options['+'+name]?.fallbackProxy?.port === port+1 && (await get()).value.mode === 'direct';
    }
    await select('direct');
    result.direct = (await get()).value.mode === 'direct' && await text('/direct') === 'starryfish-synthetic-direct';
    await set({mode:'fixed_servers', rules:{singleProxy:{scheme:'http', host:'127.0.0.1', port:port+1}, bypassList:['<-loopback>']}});
    result.http = (await get()).value.mode === 'fixed_servers' && await text('/http') === 'starryfish-synthetic-proxy';
    await set({mode:'pac_script', pacScript:{mandatory:true, data:`function FindProxyForURL(url, host) { return "PROXY 127.0.0.1:${port+1}"; }`}});
    // The reserved .invalid host resolves only to our bound loopback fixture.
    result.pac = (await get()).value.mode === 'pac_script' && await text('/pac') === 'starryfish-synthetic-proxy';
    await set({mode:'fixed_servers', rules:{singleProxy:{scheme:'socks5', host:'127.0.0.1', port:port+2}, bypassList:['<-loopback>']}});
    result.socks = (await get()).value.rules.singleProxy.scheme === 'socks5' && await text('/socks') === 'starryfish-synthetic-socks';
    await select(name);
    const state = await worker('getState', [['currentProfileName', 'isSystemProfile']]);
    result.custom = state.currentProfileName === name && state.isSystemProfile === false &&
      (await get()).value.rules.singleProxy.port === port+1;
    result.authentication = await text('/auth') === 'starryfish-synthetic-proxy';
    await select('direct');
    try {
      await fetch(`https://fixture.starryfish.invalid:${port+3}/tls`, {signal:AbortSignal.timeout(5000)});
    } catch (_) { result.tls = true; }
    try {
      await fetch(origin+'/slow', {signal:AbortSignal.timeout(200), cache:'no-store'});
    } catch (_) { result.cancellation = true; }
  } catch (_) {
    // Diagnostics contain booleans only; no config, credentials or page data.
  } finally {
    await select('direct').catch(() => {});
    result.restore = (await get()).value.mode === 'direct';
  }
  return result;
}
