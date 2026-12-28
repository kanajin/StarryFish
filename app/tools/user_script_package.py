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


# Shared script sources for the two extension-capable hosts. Do not load
# these as extensions in the Linux baseline, where extensions are disabled.
PAGE_SCRIPTS = {
    'kProxyScript': 'proxy_initialization.js',
    'kProxyIntervalMigration': 'proxy_interval_migration.js',
    'kProxyBridge': 'proxy_bridge.js',
    'kProxyProfilesScript': 'proxy_profiles.js',
    'kProxyMenuScript': 'proxy_menu.js',
    'kGameRoleScript': 'game_role.js',
    'kCharacterShortcutScript': 'character_shortcuts.js',
    'kGameUiScript': 'game_ui.js',
    'kTargetScript': 'target_binding.js',
    'kArcarumBindingScript': 'arcarum_binding.js',
    'kLoginChannelVisibleScript': 'login_channel_visible.js',
}


def assemble(raw, adapters, *, static_registration=False, only=None):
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
    groups = strict_json(members['script_groups.json'])
    if 'content_scripts' in manifest or set(groups) != {'bookmarks', 'translation'}:
        raise ValueError('expected one source of content script registrations')
    scripts = []
    ids = set()
    for feature in ('bookmarks', 'translation'):
        if not isinstance(groups[feature], list) or not groups[feature]:
            raise ValueError('empty script group')
        for group in groups[feature]:
            if (set(group) != {'id', 'world', 'runAt', 'js'} or not group['id'] or group['id'] in ids
                    or group['world'] not in ('MAIN', 'ISOLATED')
                    or group['runAt'] not in ('document_start', 'document_end')
                    or not isinstance(group['js'], list) or not group['js']):
                raise ValueError('invalid script group')
            scripts.append(group)
            ids.add(group['id'])
    references = [manifest['background']['service_worker'], 'request_policy.js', 'script_settings.js',
                  'status.html', 'status.js', *[name for group in scripts for name in group['js']]]
    if not all(name in members for name in references):
        raise ValueError('script manifest references an absent file')
    if only is not None:
        # Always validate the complete source before choosing a static subset.
        # Empty selection is handled by the host by omitting the extension.
        if not static_registration or only not in groups:
            raise ValueError('invalid fixed script selection')
        scripts = groups[only]
    if static_registration:
        # macOS CEF has no WebView2 settings/registration handshake. Keep
        # document_start registration and the previous permissions, using
        # the exact same feature definitions and script bytes as Windows.
        matches = ['https://game.granbluefantasy.jp/*', 'https://gbf.game.mbga.jp/*']
        manifest['permissions'] = ['declarativeNetRequestWithHostAccess']
        manifest['host_permissions'] = [p for p in manifest['host_permissions'] if p not in matches]
        if only is not None:
            files = {name for group in scripts for name in group['js']}
            if only == 'translation':
                files.update((manifest['background']['service_worker'], 'request_policy.js', 'script_settings.js'))
            else:
                # Bookmarks alone require neither a worker nor network access.
                for field in ('background', 'permissions', 'host_permissions'):
                    del manifest[field]
            members = {name: members[name] for name in sorted(files)}
        manifest['content_scripts'] = [
            {'matches': matches, 'js': group['js'], 'run_at': group['runAt'], 'world': group['world']}
            for group in sorted(scripts, key=lambda g: (g['runAt'] != 'document_start', g['world'] != 'ISOLATED'))]
        members['manifest.json'] = (json.dumps(manifest, ensure_ascii=False, indent=2) + '\n').encode('utf-8')
    return members
