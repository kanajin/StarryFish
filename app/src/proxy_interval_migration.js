// Run once at startup in the pinned ZeroOmega controller, independently of
// profile selection. Zero schedules a repeating alarm. Only -1 disables it.
(async function migrateProxyInterval(expectedUrl) {
  const key = '-downloadInterval';
  const current = () => window === window.top && location.href.split('#')[0] === expectedUrl &&
    globalThis.chrome?.runtime && 'chrome-extension://' + chrome.runtime.id + '/options.html' === expectedUrl;
  const call = (method, args) => new Promise((resolve, reject) => {
    if (!current()) return reject();
    const timer = setTimeout(reject, 60000);
    try {
      chrome.runtime.sendMessage({method, args}, reply => {
        clearTimeout(timer);
        if (chrome.runtime.lastError || !current() || !reply || Object.hasOwn(reply, 'error')) return reject();
        resolve(reply.result);
      });
    } catch {
      clearTimeout(timer);
      reject();
    }
  });
  try {
    const options = await call('getAll', []);
    if (!options || !Object.hasOwn(options, key) || options[key] !== 0) return false;
    // The worker persists just this delta and cancels omega.updateProfile.
    // Never reset, reapply a profile, or replay a write on an ambiguous reply.
    await call('patch', [{[key]: [0, -1]}]);
    return (await call('getAll', []))?.[key] === -1;
  } catch {
    return false;
  }
})
