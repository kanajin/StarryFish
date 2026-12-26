// A CEF observer marks getTargets().attached even when Tarou does not own a
// debugger session. Establish only Tarou's passive Network subscription.
(async function bindTarouDebugger(target, expected) {
  const current = () => location.href === expected && Number.isInteger(target) && target > 0 && target <= 2147483647 &&
    expected === `chrome-extension://${chrome.runtime.id}/src/views/sidePanel/main.html?${target}`;
  if (!current()) return 'rejected';
  const prior = window.__starryfishTarouDebugger;
  if (prior) {
    if (prior.target !== target || prior.expected !== expected) return 'rejected';
    if (prior.pending) return await prior.pending;
    if (prior.state !== 'ready') return prior.state;
    try {
      const tab = await chrome.tabs.get(target);
      return current() && tab?.url?.startsWith('https://game.granbluefantasy.jp/') ? 'ready' : 'rejected';
    } catch (_) {return 'unknown';}
  }
  const state = {target, expected, pending: null, state: 'unknown', detached: false};
  window.__starryfishTarouDebugger = state;
  chrome.debugger.onDetach.addListener(source => {
    if (source.tabId === target) {state.detached = true; state.state = 'unknown';}
  });
  const game = async () => {
    const tab = await chrome.tabs.get(target);
    return current() && typeof tab?.url === 'string' && tab.url.startsWith('https://game.granbluefantasy.jp/');
  };
  state.pending = (async () => {
    try {
      if (!await game()) return 'rejected';
      let owned = false;
      try {
        const isolate = await chrome.debugger.sendCommand({tabId: target}, 'Runtime.getIsolateId');
        if (typeof isolate?.id !== 'string' || !isolate.id.length || isolate.id.length > 128) return 'unknown';
        owned = true;
      } catch (error) {
        // This exact pinned Chromium reply proves absence of our extension's
        // session. Unknown errors/timeouts must never cause another attach.
        if (error?.message !== `Debugger is not attached to the tab with id: ${target}.`) return 'unknown';
      }
      if (!await game() || state.detached) return 'rejected';
      if (!owned) await chrome.debugger.attach({tabId: target}, '1.3');
      if (!current() || state.detached) return 'unknown';
      await chrome.debugger.sendCommand({tabId: target}, 'Network.enable');
      return current() && !state.detached ? 'ready' : 'unknown';
    } catch (_) { return 'unknown'; }
  })();
  const result = await state.pending;
  state.state = state.detached ? 'unknown' : result;
  state.pending = null;
  return state.state;
})
