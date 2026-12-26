(() => {
  'use strict';
  const key = 'starryfishScriptSettings';
  const features = ['bookmarks', 'translation'];
  const matches = ['https://game.granbluefantasy.jp/*', 'https://gbf.game.mbga.jp/*'];
  const api = chrome.scripting;
  if (!api) return; // CEF uses the static content_scripts manifest, without scripting permission.
  let groups;
  let queue = Promise.resolve();

  async function read() {
    const value = (await chrome.storage.local.get(key))[key];
    if (value === undefined) return {bookmarks: true, translation: true};
    if (!value || features.some(name => typeof value[name] !== 'boolean')) throw Error('Invalid script preferences');
    return {bookmarks: value.bookmarks, translation: value.translation};
  }
  function same(actual, wanted) {
    return actual.id === wanted.id && actual.runAt === wanted.runAt && (actual.world || 'ISOLATED') === wanted.world &&
      !actual.allFrames && !actual.matchOriginAsFallback && actual.persistAcrossSessions !== false &&
      !(actual.css?.length || actual.excludeMatches?.length) &&
      actual.js?.length === wanted.js.length && wanted.js.every((file, i) => actual.js[i] === file) &&
      actual.matches?.length === matches.length && matches.every(pattern => actual.matches.includes(pattern));
  }
  async function reconcile(settings) {
    if (!groups) {
      const response = await fetch(chrome.runtime.getURL('script_groups.json'));
      if (!response.ok) throw Error('Script definitions unavailable');
      groups = await response.json();
    }
    const desired = features.filter(name => settings[name]).flatMap(name => groups[name])
      .map(group => ({...group, matches, allFrames: false, persistAcrossSessions: true}));
    const current = await api.getRegisteredContentScripts();
    const remove = current.filter(old => !desired.some(group => group.id === old.id)).map(old => old.id);
    if (remove.length) await api.unregisterContentScripts({ids: remove});
    const update = desired.filter(group => current.some(old => old.id === group.id && !same(old, group)));
    if (update.length) await api.updateContentScripts(update);
    const add = desired.filter(group => !current.some(old => old.id === group.id));
    if (add.length) await api.registerContentScripts(add);
    const checked = await api.getRegisteredContentScripts();
    if (checked.length !== desired.length || !desired.every(group => checked.some(old => same(old, group))))
      throw Error('Script registration mismatch');
  }
  async function handle(message) {
    const previous = await read();
    if (message.type === 'read' || previous[message.name] === message.enabled) {
      await reconcile(previous);
      return {settings: previous, changed: false};
    }
    const next = {...previous, [message.name]: message.enabled};
    try {
      // On interruption the next startup reconciles the stored preference
      // before the host opens a game document.
      await reconcile(next);
      await chrome.storage.local.set({[key]: next});
      const stored = await read();
      if (features.some(name => stored[name] !== next[name])) throw Error('Script preference mismatch');
      return {settings: next, changed: true};
    } catch (error) {
      // A failed write might still have committed. Reconcile the durable value.
      await reconcile(await read());
      throw error;
    }
  }
  chrome.runtime.onMessage.addListener((message, sender, reply) => {
    if (sender.id !== chrome.runtime.id || sender.url !== chrome.runtime.getURL('status.html') ||
        !message || message.channel !== 'starryfish-script-settings' ||
        !(message.type === 'read' || (message.type === 'set' && features.includes(message.name) &&
          typeof message.enabled === 'boolean'))) return false;
    // Chrome only includes frameId for tab-backed senders. Require a verified
    // top-level extension context as well for WebViews that omit it.
    async function run() {
      if (sender.frameId !== 0) {
        if (sender.frameId !== undefined || !sender.documentId ||
            !(await chrome.runtime.getContexts({documentIds: [sender.documentId], documentUrls: [sender.url], frameIds: [0]})).length)
          throw Error('Invalid settings frame');
      }
      return handle(message);
    }
    const result = queue.then(run);
    queue = result.catch(() => {});
    result.then(reply, () => reply({error: true}));
    return true;
  });
})();
