(() => {
  if (window !== top || !['https://game.granbluefantasy.jp', 'https://gbf.game.mbga.jp'].includes(location.origin)) return false;
  const nodes = document.querySelectorAll('div,p,span');
  const expected = 'ログインするアカウントを選択してください。';
  for (let i = 0; i < Math.min(nodes.length, 2048); ++i) {
    const node = nodes[i];
    if (node.children.length || node.textContent.trim() !== expected) continue;
    const rect = node.getBoundingClientRect(), style = getComputedStyle(node);
    if (typeof node.checkVisibility === 'function' && !node.checkVisibility({checkOpacity: true, checkVisibilityCSS: true})) continue;
    if (rect.width > 0 && rect.height > 0 && style.visibility !== 'hidden' && style.display !== 'none') return true;
  }
  return false;
})()
