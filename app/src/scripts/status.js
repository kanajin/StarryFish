(() => {
  'use strict';
  if (window !== window.top) return;
  const inputs = ['bookmarks', 'translation'].map(id => document.getElementById(id));
  const status = document.getElementById('status'), retry = document.getElementById('retry');
  let busy = false, ready = false, readAgain = false;
  function notify(message) { window.chrome.webview?.postMessage('gbrowser:scripts-' + message); }
  async function request(change) {
    if (busy) { if (!change) readAgain = true; return; }
    busy = true;
    inputs.forEach(input => { input.disabled = true; });
    retry.hidden = true;
    try {
      const reply = await chrome.runtime.sendMessage({channel: 'starryfish-script-settings', type: 'read', ...change});
      if (!reply?.settings || inputs.some(input => typeof reply.settings[input.id] !== 'boolean'))
        throw Error('No verified settings');
      for (const input of inputs) {
        input.checked = reply.settings[input.id];
        input.disabled = false;
      }
      status.textContent = change ? '已保存。' : '';
      if (!ready) { ready = true; notify('ready'); }
      if (change && reply.changed) notify('changed');
    } catch (_) {
      status.textContent = change ? '未能确认更改，请重新读取当前设置。' : '无法读取或应用脚本设置。';
      retry.hidden = false;
      if (!ready) notify('unavailable');
    } finally {
      busy = false;
      if (readAgain) { readAgain = false; void request(); }
    }
  }
  for (const input of inputs) input.addEventListener('change', () => {
    void request({type: 'set', name: input.id, enabled: input.checked});
  });
  retry.addEventListener('click', () => { void request(); });
  chrome.storage.onChanged.addListener((changes, area) => {
    if (area === 'local' && Object.hasOwn(changes, 'starryfishScriptSettings')) void request();
  });
  void request();
})();
