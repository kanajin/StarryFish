// Read only startup evidence from the original helper UI and worker.
(async function helperReady(role, target, expected) {
  const held = document;
  const current = () => window === top && document === held && location.href === expected &&
    Number.isInteger(target) && target > 0 && target <= 2147483647 &&
    typeof globalThis.chrome?.runtime?.id === 'string' && /^[a-p]{32}$/.test(chrome.runtime.id) &&
    expected === `chrome-extension://${chrome.runtime.id}/` +
      (role === 0 ? `src/views/sidePanel/main.html?${target}` : role === 1 ? 'src/panel/index.html' : '');
  if ((role !== 0 && role !== 1) || !current()) return 'rejected';
  const deadline = performance.now() + 5000;
  try {
    for (let attempt = 0; attempt < 50; ++attempt) {
      if (!current()) return 'rejected';
      if (performance.now() >= deadline) return 'unknown';
      const root = held.getElementById(role === 0 ? 'app' : 'map');
      const content = held.getElementById(role === 0 ? 'content' : 'node-list');
      if (root?.isConnected && content?.isConnected && content.childElementCount > 0 &&
          (role === 1 || root.contains(content))) {
        if (role === 0) return 'ready';
        let timer;
        try {
          const status = await Promise.race([
            chrome.runtime.sendMessage({type: 'LISTEN_STATUS'}),
            new Promise(resolve => {timer = setTimeout(() => resolve(null), Math.max(0, deadline - performance.now()));}),
          ]);
          if (!current()) return 'rejected';
          return performance.now() < deadline && status?.ok === true && typeof status.listening === 'boolean' &&
            (status.tabId == null ? !status.listening : Number.isInteger(status.tabId) && status.tabId > 0 && status.tabId <= 2147483647)
            ? 'ready' : 'unknown';
        } finally {clearTimeout(timer);}
      }
      await new Promise(resolve => setTimeout(resolve, 100));
    }
    return 'unknown';
  } catch (_) {return 'unknown';}
})
