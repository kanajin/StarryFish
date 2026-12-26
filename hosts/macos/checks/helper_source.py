"""Synthetic upstream metadata and archives; no network or browser accounts."""
from pathlib import Path
import copy
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from component_package import archive, members

EXE, STORE = map(lambda value: Path(value).resolve(), sys.argv[1:3])
REPOS = {'tarou': 'Waaatanuki/Chrome-Extension-Tarou', 'arcarum-dungeon': 'Aureth/arcarumDungeon'}
COMMIT = 'a' * 40
API_LIMIT, ZIP_LIMIT = 1024 * 1024, 64 * 1024 * 1024


def api(role):
    return 'https://api.github.com/repos/' + REPOS[role]


def step(url, body=None, status=200, **extra):
    return {'url': url, 'status': status, 'limit': API_LIMIT,
            'body': json.dumps(body) if body is not None else '', **extra}


def release(role='tarou'):
    name = 'Chrome-Extension-Tarou.v1.2.3.zip' if role == 'tarou' else 'arcarumDungeon.zip'
    return {'id': 1, 'draft': False, 'prerelease': False, 'tag_name': 'v1.2.3',
            'html_url': 'https://github.com/' + REPOS[role] + '/releases/tag/v1.2.3',
            'assets': [{'id': 2, 'name': name, 'size': 1024, 'state': 'uploaded',
                        'browser_download_url': 'https://github.com/' + REPOS[role] + '/releases/download/v1.2.3/' + name,
                        'digest': 'sha256:' + 'b' * 64}]}


def snapshot_steps(first=None):
    role = 'arcarum-dungeon'
    return [first or step(api(role) + '/releases/latest', status=404),
            step(api(role), {'full_name': REPOS[role], 'default_branch': 'feature/next'}),
            step(api(role) + '/commits/feature%2Fnext', {'sha': COMMIT, 'url': api(role) + '/commits/' + COMMIT})]


def main():
    os.umask(0o077)
    count = 0
    with tempfile.TemporaryDirectory(prefix='helper-source-') as temporary:
        work = Path(temporary).resolve()

        def run(steps, mode='tarou', state=None, reject=False):
            nonlocal count
            path = work / 'steps.json'
            path.write_text(json.dumps(steps))
            result = subprocess.run([str(EXE), str(path), mode, *([str(state)] if state else [])],
                                    capture_output=True, text=True, timeout=15)
            count += 1
            assert result.returncode == int(reject), (count, result.stdout, result.stderr)
            if reject:
                assert result.stdout == 'REJECTED\n'
                return None
            return json.loads(result.stdout)

        def preview(stamp):
            tag = 'macos-preview-' + stamp
            page = 'https://github.com/kanajin/StarryFish/releases'
            names = ['StarryFish-macOS-arm64-preview.' + stamp + '.zip', 'SHA256SUMS.txt']
            return {'tag_name': tag, 'draft': False, 'html_url': page + '/tag/' + tag,
                    'assets': [{'name': name, 'state': 'uploaded', 'size': 120, 'digest': 'sha256:' + 'a' * 64,
                                'browser_download_url': page + '/download/' + tag + '/' + name} for name in names]}

        feed = 'https://api.github.com/repos/kanajin/StarryFish/releases?per_page=30'
        valid = preview('20261226')
        mixed = [preview('20261227') | {'draft': True}, preview('20260101'), release(), valid]
        assert run([step(feed, mixed)], 'preview') == {'stamp': '20261226', 'page': valid['html_url']}
        later = preview('20261226.02')
        revisions = [preview('20261226.01'), later, valid, preview('20261226.3'), preview('20261231.00')]
        assert run([step(feed, revisions)], 'preview') == {'stamp': '20261226.02', 'page': later['html_url']}
        assert run([step(feed, [preview('20261227'), later])], 'preview')['stamp'] == '20261227'
        for issue in [{'size': 512 * 1024 * 1024 + 1}, {'digest': 'sha256:' + 'A' * 64},
                      {'digest': 'sha1:' + 'a' * 40}, {'digest': 1}]:
            bad = valid | {'assets': [valid['assets'][0] | issue, valid['assets'][1]]}
            run([step(feed, [bad])], 'preview', reject=True)
        for bad in [release(), valid | {'assets': valid['assets'][:1]}, valid | {'assets': valid['assets'] * 2},
                    valid | {'html_url': 'https://example.invalid/'},
                    valid | {'assets': [valid['assets'][0] | {'browser_download_url': 'https://example.invalid/'},
                                       valid['assets'][1]]}]:
            run([step(feed, [bad])], 'preview', reject=True)

        for role in REPOS:
            meta = release(role)
            result = run([step(api(role) + '/releases/latest', meta)], role)
            assert result['kind'] == 'RELEASE_ASSET' and result['tag'] == 'v1.2.3' and result['sha256'] == 'b' * 64
            for key in ('draft', 'prerelease', 'id', 'tag_name', 'html_url', 'assets'):
                bad = copy.deepcopy(meta)
                bad[key] = {'draft': True, 'prerelease': 0, 'id': True, 'tag_name': '../../other',
                            'html_url': 'https://github.com/other/repo/releases/tag/v1.2.3', 'assets': [meta['assets'][0]] * 2}[key]
                run([step(api(role) + '/releases/latest', bad)], role, reject=True)
            for key, value in [('id', 0), ('id', 2.5), ('name', 'unknown.zip'), ('state', 'new'), ('size', True),
                               ('size', 21), ('size', ZIP_LIMIT + 1), ('browser_download_url', 'https://github.com/other/file.zip'),
                               ('digest', 'sha256:' + 'A' * 64), ('digest', 1)]:
                bad = copy.deepcopy(meta);bad['assets'][0][key] = value
                run([step(api(role) + '/releases/latest', bad)], role, reject=True)
            for status in (403, 429, 500):
                run([step(api(role) + '/releases/latest', status=status)], role, reject=True)
        no_digest = release();no_digest['assets'][0]['digest'] = None
        assert run([step(api('tarou') + '/releases/latest', no_digest)])['sha256'] == ''
        run([step(api('tarou') + '/releases/latest', status=404)], reject=True)
        run([step(api('tarou') + '/releases/latest', {})], reject=True)
        for body in ('{"id":1,"\\u0069d":2}', '{"draft":false,"draft":true}', '{"name":"\\ud800"}',
                     '[' * 34 + '0' + ']' * 34, '{} {}', '{"id":01}'):
            run([step(api('tarou') + '/releases/latest') | {'body': body}], reject=True)
        run([step(api('tarou') + '/releases/latest', repeat=API_LIMIT + 1)], reject=True)
        result = run(snapshot_steps(), 'arcarum-dungeon')
        assert result['kind'] == 'DEVELOPMENT_CODE_SNAPSHOT' and result['commit'] == COMMIT
        assert result['url'] == 'https://codeload.github.com/Aureth/arcarumDungeon/zip/' + COMMIT
        empty = release('arcarum-dungeon');empty['assets'] = []
        run(snapshot_steps(step(api('arcarum-dungeon') + '/releases/latest', empty)), 'arcarum-dungeon')
        for index, field, value in [(1, 'full_name', 'other/repo'), (1, 'default_branch', ''),
                                    (2, 'sha', 'a' * 39), (2, 'url', api('tarou') + '/commits/' + COMMIT)]:
            steps = snapshot_steps();meta = json.loads(steps[index]['body']);meta[field] = value;steps[index]['body'] = json.dumps(meta)
            run(steps, 'arcarum-dungeon', reject=True)

        files = {}
        for role in REPOS:
            root = 'Chrome-Extension-Tarou/' if role == 'tarou' else 'arcarumDungeon-' + COMMIT + '/'
            values = members(role)
            meta = json.loads(values['manifest.json']);meta['version'] = '1.2.3';values['manifest.json'] = json.dumps(meta).encode()
            file = work / (role + '.zip');file.write_bytes(archive({root + k: v for k, v in values.items()}));files[role] = file
        meta = release();meta['assets'][0]['size'] = files['tarou'].stat().st_size
        meta['assets'][0]['digest'] = 'sha256:' + hashlib.sha256(files['tarou'].read_bytes()).hexdigest()
        steps = [step(api('tarou') + '/releases/latest', meta),
                 step(meta['assets'][0]['browser_download_url'], file=str(files['tarou']), limit=ZIP_LIMIT),
                 *snapshot_steps(), step(result['url'], file=str(files['arcarum-dungeon']), limit=ZIP_LIMIT)]
        state = work / 'state';state.mkdir(mode=0o700)
        def store(command, *args, reject=False):
            outcome = subprocess.run([str(STORE), str(state), command, *map(str, args)], capture_output=True, timeout=15)
            assert outcome.returncode == int(reject), outcome.stdout
        # Existing local v1 generation survives a failed online operation and is
        # retained when a successful v2 provenance-bearing update is committed.
        store('prepare', files['tarou'], files['arcarum-dungeon']);store('apply')
        before = {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        for change in ('digest', 'size', 'version', 'root', 'second-failure'):
            bad = copy.deepcopy(steps)
            if change in ('digest', 'size', 'version'):
                wrong = json.loads(bad[0]['body'])
                if change == 'digest': wrong['assets'][0]['digest'] = 'sha256:' + '0' * 64
                if change == 'size': wrong['assets'][0]['size'] += 1
                if change == 'version':
                    wrong['tag_name'] = 'v2.0.0';wrong['html_url'] = wrong['html_url'].replace('v1.2.3', 'v2.0.0')
                    wrong['assets'][0]['name'] = wrong['assets'][0]['name'].replace('v1.2.3', 'v2.0.0')
                    wrong['assets'][0]['browser_download_url'] = wrong['assets'][0]['browser_download_url'].replace('v1.2.3', 'v2.0.0')
                    bad[1]['url'] = wrong['assets'][0]['browser_download_url']
                bad[0]['body'] = json.dumps(wrong)
            elif change == 'root':
                wrong_file = work / 'wrong-root.zip';wrong_file.write_bytes(archive({'other/' + k:v for k,v in members('arcarum-dungeon').items()}));bad[-1]['file'] = str(wrong_file)
            else: bad[-1]['status'] = 500
            run(bad, 'download', state, reject=True)
            assert before == {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        record = run(steps, 'download', state)
        current = state / 'Components/Current'
        assert record['identity'] == 'PUBLIC_HTTPS_NOT_AUTHOR_SIGNATURE'
        assert json.loads((current / 'source.json').read_text()) == record
        assert (current / 'generation.state').read_text().startswith('SF-MAC-HELPER-PAIR-2\n')
        assert list((state / 'Components').glob('stage-*/generation.state'))
        before = {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        assert run(steps, 'download', state) == record
        assert before == {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        store('inspect')
        # A version check against the current release must not request a ZIP.
        assert run(steps[:1], 'update', state) == {'current': True}
        assert before == {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        tarou_next = members('tarou')
        manifest = json.loads(tarou_next['manifest.json'])
        manifest['version'] = '1.10.0'
        tarou_next['manifest.json'] = json.dumps(manifest).encode()
        upgrade = work / 'tarou-next.zip'
        upgrade.write_bytes(archive({'Chrome-Extension-Tarou/' + k: v for k, v in tarou_next.items()}))
        newer = json.loads(json.dumps(meta).replace('v1.2.3', 'v1.10.0'))
        asset = newer['assets'][0]
        asset['size'] = upgrade.stat().st_size
        asset['digest'] = 'sha256:' + hashlib.sha256(upgrade.read_bytes()).hexdigest()
        update = [step(api('tarou') + '/releases/latest', newer),
                  step(asset['browser_download_url'], file=str(upgrade), limit=ZIP_LIMIT)]
        run([update[0], steps[1] | {'url': update[1]['url']}], 'update', state, reject=True)
        assert before == {str(p.relative_to(state)):p.read_bytes() for p in state.rglob('*') if p.is_file()}
        record = run(update, 'update', state)
        assert [entry['role'] for entry in record['helpers']] == ['tarou']
        assert (current / 'tarou.zip').read_bytes() == files['tarou'].read_bytes()
        run(update, 'update', state, reject=True)
        store('apply')
        assert (current / 'tarou.zip').read_bytes() == upgrade.read_bytes()
        assert (current / 'arcarum-dungeon.zip').read_bytes() == files['arcarum-dungeon'].read_bytes()
        assert run(steps[:1], 'update', state) == {'current': True}
        store('restore')
        store('apply')
        for role in files:
            assert (current / (role + '.zip')).read_bytes() == files[role].read_bytes()
        (current / 'source.json').write_text('{}')
        store('inspect', reject=True)
    print(f'PASS {count} upstream selection, metadata, archive identity and retained-generation cases')


if __name__ == '__main__':
    main()
