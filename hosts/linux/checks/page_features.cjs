// Compile the reviewed page code, execute only an inert counter fixture.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const {scripts, wrapper} = JSON.parse(fs.readFileSync(0, 'utf8'));
for (const [filename, source] of Object.entries(scripts)) {
  new vm.Script(source, {filename});
}
for (const [origin, top, allowed] of [
  ['https://game.granbluefantasy.jp', true, true],
  ['https://gbf.game.mbga.jp', true, true],
  ['https://game.granbluefantasy.jp', false, false],
  ['https://game.granbluefantasy.jp.invalid', true, false],
  ['http://game.granbluefantasy.jp', true, false],
  ['https://game.granbluefantasy.jp:8443', true, false],
  ['null', true, false],
]) {
  const window = {runs: 0};
  window.top = top ? window : {};
  const context = vm.createContext({window, location: {origin}});
  for (const feature of ['bookmarks', 'translation', 'bookmarks', 'translation']) {
    const source = wrapper.replace('/*FEATURE*/', JSON.stringify(feature))
      .replace('/*BODY*/', 'window.runs++;');
    vm.runInContext(source, context, {timeout: 500});
  }
  assert.equal(window.runs, allowed ? 2 : 0);
  assert.equal(window.chrome, undefined);
}
