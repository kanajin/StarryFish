"""Pure byte assembly for the fixed Windows/macOS bookmark/translation extension.

Hosts read and publish through their platform file adapters. No profile access,
network, downloaded code or installed-extension updates occur here.
"""
import hashlib
import json
from bookmark_config import strict_json, validate_config

ASSET_HASHES = {
    'gbf-bookmark-0.2.8.user.js': 'd4ffe05127f6c16542f6a762b3223fa94543582bc8c75732b1b1e876133a4bf7',
    'gbf-translation-2.9.5.user.js': '28f54d61fe176238df1d6eec61344287937e9b2b62a4e5a6f794cc0bf95bc985',
    'GBF-Bookmark-Config.json': 'a3ccc704034302836636561e4008c639065819e700ceb64e0976cdaffcd1bc0f',
}


def assemble(raw, adapters):
    if set(raw) != set(ASSET_HASHES) or any(type(raw[name]) is not bytes or
            hashlib.sha256(raw[name]).hexdigest() != digest for name, digest in ASSET_HASHES.items()):
        raise ValueError('fixed user script identity changed')
    if any(type(name) is not str or not name or '/' in name or '\\' in name or name.startswith('.') or
           type(value) is not bytes or len(value) > 1024*1024 for name, value in adapters.items()):
        raise ValueError('invalid user script adapter member')
    initial = strict_json(raw['GBF-Bookmark-Config.json'])
    validate_config(initial)
    members = dict(adapters)
    seed = members['bookmark_seed.js'].decode('utf-8')
    members['bookmark_seed.js'] = (seed + '(' + json.dumps(initial, ensure_ascii=True, separators=(',', ':')) + ');\n').encode('utf-8')
    members['gbf-bookmark.js'] = raw['gbf-bookmark-0.2.8.user.js']
    members['gbf-translation.js'] = raw['gbf-translation-2.9.5.user.js']
    manifest = strict_json(members['manifest.json'])
    references = [manifest['background']['service_worker'], 'request_policy.js',
                  *[name for group in manifest['content_scripts'] for name in group['js']]]
    if not all(name in members for name in references):
        raise ValueError('script manifest references an absent file')
    return members
