// Register the host-owned panel with the original worker's singleton window
// mechanism. This never authorizes an unverified newly created browser.
(async function bindArcarumWindow(expected) {
  const page = document;
  // Readiness may already have spent 5 s of the host's 8 s operation budget.
  const deadline = performance.now() + 2000;
  const current = () => document === page && window === window.top && performance.now() < deadline &&
    location.href.split('#')[0] === expected &&
    expected === `chrome-extension://${chrome.runtime.id}/src/panel/index.html`;
  const id = value => Number.isInteger(value) && value > 0 && value <= 2147483647;
  try {
    if (!current()) return 'unknown';
    const tab = await chrome.tabs.getCurrent();
    if (!current() || !id(tab?.id) || !id(tab.windowId) || tab.url?.split('#')[0] !== expected) return 'unknown';
    const win = await chrome.windows.getCurrent();
    if (!current() || win?.id !== tab.windowId || win.incognito !== false) return 'unknown';
    const before = await chrome.storage.local.get('panelWindowId');
    if (!current()) return 'unknown';
    if (before?.panelWindowId !== win.id) {
      // Only replace this component's runtime window reference. No replay or
      // rollback after an unknown write, and no map/listener/session reset.
      await chrome.storage.local.set({panelWindowId: win.id});
      if (!current()) return 'unknown';
    }
    const after = await chrome.storage.local.get('panelWindowId');
    return current() && after?.panelWindowId === win.id ? 'ready' : 'unknown';
  } catch (_) {
    return 'unknown';
  }
})
