// Preserve the real Chrome API/Promise. Its explicit opener lets the host
// authenticate the creating target and frame without trusting a URL or DOM claim.
(function bindHelperWindows(expected, allowed) {
  const api=globalThis.chrome?.windows;
  const current=()=>window===window.top && location.href.split('#')[0]===expected &&
    expected.startsWith(`chrome-extension://${chrome.runtime.id}/`);
  if(!current() || !api || typeof api.create!=='function' || !Array.isArray(allowed) || allowed.length>12)return 'rejected';
  const prior=window.__starryfishHelperWindows;
  if(prior)return prior.expected===expected && api.create===prior.create?'ready':'unknown';
  const origin=`chrome-extension://${chrome.runtime.id}/`;
  if(!allowed.length || allowed.some(url=>typeof url!=='string' || !url.startsWith(origin) || url.length>512))return 'rejected';
  const original=api.create;
  const create=function(options,...rest){
    let url;
    if(current() && options && typeof options==='object' && !Array.isArray(options) && typeof options.url==='string'){
      try{url=new URL(options.url,origin).href;}catch(_){}
    }
    const owned=allowed.includes(url) && options.type==='popup' && !('tabId' in options) && !options.incognito;
    return Reflect.apply(original,api,[owned?{...options,setSelfAsOpener:true}:options,...rest]);
  };
  try{api.create=create;}catch(_){return 'unknown';}
  if(api.create!==create)return 'unknown';
  window.__starryfishHelperWindows={expected,create};return 'ready';
})
