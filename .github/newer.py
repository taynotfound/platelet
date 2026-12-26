#!/usr/bin/env python3
"""Tells whether an engine Platelet ships or fetches has a newer version, for .github/workflows/engines.yml.

  python3 .github/newer.py          prints the text of the issue, or nothing when all is current
  python3 .github/newer.py --test   tries the parts that decide, without the network
"""
import gzip, json, os, re, sys, urllib.request

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# What the last AppImage was packed with. Raise it when packing one with a newer package.
WEBKIT = '2.52.6-0ubuntu0.24.04.2'


def key(version):
    """Numbers compare as numbers; what is not a number only separates them."""
    return [int(n) for n in re.findall(r'\d+', version)]


def pinned(file, pattern):
    return re.search(pattern, open(os.path.join(HERE, file), encoding='utf8').read()).group(1)


def newest(releases):
    """The highest version among finished releases: castLabs also mends older lines, later than the newest."""
    return max((r['tag_name'].lstrip('v') for r in releases if not r['prerelease'] and not r['draft'] and not re.search('alpha|beta|nightly', r['tag_name'])), key=key)


def package(text, name):
    found = [re.search(r'^Version: (.+)$', p, re.M).group(1) for p in text.split('\n\n') if re.search(rf'^Package: {re.escape(name)}$', p, re.M)]
    return max(found, key=key, default='')


def mended(text):
    """The version an advisory asks for: the highest it names as the first without one of its holes."""
    return max(re.findall(r'before\s+(\d+\.\d+(?:\.\d+)?)', text), key=key, default='')


def get(url):
    head = {'User-Agent': 'curl/8'}
    if url.startswith('https://api.github.com/') and os.environ.get('GH_TOKEN'): head['Authorization'] = 'Bearer ' + os.environ['GH_TOKEN']
    with urllib.request.urlopen(urllib.request.Request(url, headers=head), timeout=60) as r: return r.read()


def report():
    said = []
    have = pinned('app/chores.blood', r'MEDIA_VERSION: str = "([^"]+)"')
    new = newest(json.loads(get('https://api.github.com/repos/castlabs/electron-releases/releases?per_page=50')))
    if key(new) > key(have):
        said.append(f'- **castLabs Electron {new}** is out; `app/chores.blood` fetches {have}. Change `MEDIA`, `MEDIA_SUM` and `MEDIA_VERSION`. '
                    f'[Release](https://github.com/castlabs/electron-releases/releases/tag/v{new.replace("+", "%2B")})')
    have = pinned('.github/workflows/ci.yml', r'wgpu-native/releases/download/v([^/]+)/')
    new = newest(json.loads(get('https://api.github.com/repos/gfx-rs/wgpu-native/releases?per_page=20')))
    if key(new) > key(have):
        said.append(f'- **wgpu-native {new}** is out; `.github/workflows/ci.yml` takes {have}. Change `WGPU_URL` and `WGPU_SHA256`. '
                    f'[Release](https://github.com/gfx-rs/wgpu-native/releases/tag/v{new})')
    lists = [gzip.decompress(get(f'http://archive.ubuntu.com/ubuntu/dists/{d}/main/binary-amd64/Packages.gz')).decode() for d in ('noble-updates', 'noble-security')]
    new = package('\n\n'.join(lists), 'libwebkit2gtk-4.1-0')
    if not new: sys.exit('Ubuntu lists no WebKitGTK any more.')
    if key(new) > key(WEBKIT): said.append(f'- **WebKitGTK {new}** is in Ubuntu 24.04; the last AppImage was packed with {WEBKIT}. Pack a new one and raise `WEBKIT` in `.github/newer.py`.')
    ids = sorted(set(re.findall(r'WSA-\d{4}-\d{4}', get('https://webkitgtk.org/security.html').decode())))[-6:]
    if not ids: sys.exit('No advisory was found on webkitgtk.org.')
    ours = WEBKIT.split('-')[0]
    for i in reversed(ids):
        want = mended(re.sub(r'<[^>]*>', ' ', get(f'https://webkitgtk.org/security/{i}.html').decode()))
        if want and key(want) > key(ours):
            said.append(f'- **[{i}](https://webkitgtk.org/security/{i}.html)** names holes in WebKitGTK before {want}; we ship {ours}. Ubuntu may have mended them in its {new} all the same: see its changelog.')
    return '\n'.join(said)


def test():
    assert key('2.52.10-0ubuntu0.24.04.1') > key('2.52.6-0ubuntu0.24.04.2')
    rel = lambda tag, pre=False: {'tag_name': tag, 'prerelease': pre, 'draft': False}
    assert newest([rel('v46.0.0-alpha.15+wvcus', True), rel('v44.11.6+wvcus'), rel('v45.10.0+wvcus'), rel('v45.5.0+wvcus')]) == '45.10.0+wvcus'
    listed = 'Package: a\nVersion: 9\n\nPackage: libx\nVersion: 2.9\n\nPackage: libx\nVersion: 2.10\n\nPackage: libx-dev\nVersion: 3'
    assert package(listed, 'libx') == '2.10' and package(listed, 'none') == ''
    assert mended('WebKitGTK and WPE WebKit before 2.54.3. more before\n 2.54.10. x') == '2.54.10' and mended('nothing') == ''
    assert pinned('app/chores.blood', r'MEDIA_VERSION: str = "([^"]+)"') in open(os.path.join(HERE, 'app/chores.blood')).read().split('MEDIA: str = "')[1].split('"')[0].replace('%2B', '+')
    assert pinned('.github/workflows/ci.yml', r'wgpu-native/releases/download/v([^/]+)/')
    print('ok')


if __name__ == '__main__':
    if '--test' in sys.argv: test()
    elif said := report(): print(said)
