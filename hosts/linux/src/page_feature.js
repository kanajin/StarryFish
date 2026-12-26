// Only bundled page code. Never expose a native message handler to the page.
(() => {
  if (window !== window.top ||
      !['https://game.granbluefantasy.jp', 'https://gbf.game.mbga.jp'].includes(location.origin)) return;
  const key = Symbol.for('StarryFish.page.' + /*FEATURE*/);
  if (window[key]) return;
  Object.defineProperty(window, key, {value: true});
  /*BODY*/
})();
