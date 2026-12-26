"""What the guard promises, tried against sites on this computer that write down all they are sent.

    guard_test.py full|calls [NAME...]

See guard_run.py for what has to be set. Every check asks the server, not the engine.
"""
import json, os, re, shutil, sys, tempfile, time
from guard_run import BUILT, Engine, Sites, trusted

KIND = sys.argv[1] if len(sys.argv) > 1 else 'full'
PORT = 18741 if KIND == 'full' else 18751
HERE = f'localhost:{PORT}'
FILTER = '[{"trigger":{"url-filter":"^[a-z-]+://([^/]+\\\\.)?tracker\\\\.localhost[^a-z0-9_.%-]","resource-type":["image","script","fetch","ping","other"],"load-type":["third-party"]},"action":{"type":"block"}}]'


class World:
    def __init__(self, secure=False):
        self.home = tempfile.mkdtemp(prefix='guard-home', dir=os.environ.get('GUARD_TMP'))
        cert, self.env = trusted(self.home, KIND == 'calls') if secure else (None, None)
        self.sites = Sites(PORT, cert)
        self.start()
        if secure: self.e.say(f'proxy http://127.0.0.1:{PORT}')

    def start(self, level='1 1'):
        self.e = Engine(self.home, KIND == 'calls', self.env)
        self.e.say(f'guard-script {BUILT}/guard.js')
        self.e.say('signal 1')
        self.e.say(f'guard {level}')

    def end(self):
        self.e.close()
        self.sites.close()
        os.environ.get("GUARD_KEEP") or shutil.rmtree(self.home, ignore_errors=True)


def cookie(l): return l['headers'].get('Cookie', '')
def check(what, ok, more=''): 
    print(('ok    ' if ok else 'WRONG ') + what + ('' if ok else f'   {more}'))
    if not ok: check.bad += 1
check.bad = 0


def encryption(w):
    e, s = w.e, w.sites
    e.say(f'proxy http://127.0.0.1:{PORT}')
    e.say('load 1 http://shop.test/plain'); e.say('show 1')
    got = e.wait('stopped 1', 12)
    check('a page without encryption is tried with it, and the reader is told', got == 'stopped 1 plain http://shop.test/plain', got)
    check('nothing went out in the open', not s.seen(method='GET'), s.seen())
    e.say('decided http shop.test 1')
    e.open('http://shop.test/plain')
    check('it opens once the reader wants it', bool(s.at('/plain')), s.seen()[-3:])
    e.say('proxy ')
    e.wait(None, 0.5)
    s.clear()
    e.open(f'http://one.{HERE}/plain')
    check('sites on this computer are left alone', bool(s.at('/plain')))


def quiet(w):
    e, s = w.e, w.sites
    e.open(f'http://one.{HERE}/loud?secret=1', rest=2.5)
    far = [l for l in s.seen() if l['host'].startswith('tracker')]
    check('no connection ahead of a click', not s.seen(method='OPENED'))
    check('nothing fetched ahead of a click', not s.at('/pre'), s.at('/pre'))
    refs = {l['headers'].get('Referer', '') for l in far if '/report' not in l['path']}
    check('other sites learn the site at most, not the page', far and not any('secret' in r or 'loud' in r for r in refs), refs)
    check('they are told not to sell what they learn', all(l['headers'].get('Sec-GPC') == '1' for l in far), [l['path'] for l in far if 'Sec-GPC' not in l['headers']])
    s.clear()
    e.js("document.getElementById('link').click()")
    e.wait(None, 2.5)
    check('a click is not reported', not s.at('/ping'))
    land = s.at('/landing')
    check('the click itself works', bool(land))
    check('and names no more than the site', land and 'secret' not in land[0]['headers'].get('Referer', ''), land)


def cookies(w):
    e, s = w.e, w.sites
    e.open('https://tracker.test/plain')
    s.clear()
    e.open('https://one.test/page', rest=2)
    far = [l for l in s.seen() if l['host'].startswith('tracker')]
    check('others on the page get no cookies', far and not any(cookie(l) for l in far), [(l['path'], cookie(l)) for l in far])
    told = [json.loads(l['body']) for l in s.at('/report')]
    check('nor find them by script', told and not told[0]['cookie'] and not told[0]['local'], told)
    e.open('https://two.test/page', rest=2)
    told = [json.loads(l['body']) for l in s.at('/report')]
    check('what they store on one site is not there on the next', len(told) > 1 and not told[1]['local'], told)
    e.say('decided cross one.test 1')
    s.clear()
    e.open('https://one.test/page?again', rest=2)
    far = [l for l in s.seen() if l['host'].startswith('tracker') and l['path'].startswith('/f')]
    check('with the switch for this site they do', any('tracker-' in cookie(l) for l in far), [(l['path'], cookie(l)) for l in far])
    s.clear()
    e.open('https://two.test/page?again', rest=2)
    far = [l for l in s.seen() if l['host'].startswith('tracker')]
    check('and other sites are not affected', far and not any(cookie(l) for l in far), [(l['path'], cookie(l)) for l in far])


def passing(w):
    e, s = w.e, w.sites
    # One the reader has used, and one that only passes them on.
    e.open(f'http://login.{HERE}/plain')
    e.say('down 1 200 200 0 1 1'); e.say('up 1 200 200 0 1 1')
    e.wait(None, 0.5)
    for name in ('login', 'hop'): e.open(f'http://{name}.{HERE}/bounce?to=http://shop.{HERE}/plain')
    e.wait(None, 4)
    s.clear()
    for name in ('login', 'hop'): e.open(f'http://{name}.{HERE}/plain')
    got = {l['host'].split('.')[0]: cookie(l) for l in s.at('/plain')}
    check('a site that only passed the reader on is forgotten', 'hop' in got and 'hop-' not in got['hop'], got)
    check('one the reader uses is not', 'login-' in got.get('login', ''), got)


def counted(w):
    e, s = w.e, w.sites
    # The folder of the socket is one both engines may read.
    rules = e.dir + '/rules.json'
    open(rules, 'w').write(FILTER)
    e.say(f'{"filter" if KIND == "full" else "hosts"} {rules}')
    e.wait('filter-ready', 4)
    e.open(f'http://one.{HERE}/page', rest=2)
    e.say('shield 1')
    got = e.wait('shield 1', 3)
    check('what is blocked is counted', bool(got) and int(got.split()[2]) >= 3 and 'tracker.localhost' in got, got)
    check('and was not sent', not s.at('/pixel') and not s.at('/script'), s.seen())


def traits(w):
    e, s = w.e, w.sites
    page = '/file/guard_traits.html'
    for name in ('one', 'two', 'one'): e.open(f'http://{name}.{HERE}{page}', secs=15, rest=3.5)
    a, b, c = [json.loads(l['body']) for l in s.at('/report')][:3]
    check('a drawing reads differently on another site', a['canvas']['url'] != b['canvas']['url'] and a['canvas']['data'] != b['canvas']['data'])
    check('and the same on the same one', a['canvas'] == c['canvas'] and a['canvas']['url'] == a['canvas']['again'])
    check('plain colours are exact', a['canvas']['flat'] == '18,52,86,255', a['canvas'])
    check('nothing of ours shows', not a['marks']['odd'] and not a['marks']['globals'], a['marks'])
    check('the graphics card is not named', not a['gl'] or not re.search('NVIDIA|Radeon|llvmpipe|SwiftShader', str(a['gl'])), a['gl'])
    check('nor the battery', not a['rest'].get('battery'))
    check('no address of the home network', a['net'] == 'none' or not re.search(r' (10|192\.168|172)\.', str(a['net'])), a['net'])
    e.say('decided traits one.localhost 0')
    e.open(f'http://one.{HERE}{page}?free', secs=15, rest=3.5)
    d = json.loads(s.at('/report')[-1]['body'])
    check('with the switch for a site it is itself again', d['canvas']['url'] != a['canvas']['url'] and d['rest']['gpc'] is True, d['rest'])
    e.say('guard 2 1')
    e.open(f'http://two.{HERE}{page}?strict', secs=15, rest=3.5)
    f = json.loads(s.at('/report')[-1]['body'])
    check('strict: sound reads differently too', f['sound'] != b['sound'], f['sound'])
    print('      strict gives', f['rest'].get('cores'), f['rest'].get('memory'), f['fonts'])


def forgetting(w):
    e, s = w.e, w.sites
    keep = f'http://keep.{HERE}/plain'
    store = "localStorage.setItem('mark', 'platelet-was-here'); caches.open('x').then(c => c.put('/x', new Response('platelet-was-here'))); indexedDB.open('platelet-was-here'); 1"
    e.open(keep); e.js(store); e.open(f'http://gone.{HERE}/plain'); e.js(store); e.wait(None, 1)
    e.say('forget-site gone.localhost')
    check('the engine says it is done', e.wait('cleared', 6) == 'cleared 1')
    s.clear()
    e.open(f'http://gone.{HERE}/plain'); left = e.js("localStorage.getItem('mark')")
    e.open(keep); still = e.js("localStorage.getItem('mark')")
    got = {l['host'].split('.')[0]: cookie(l) for l in s.at('/plain')}
    check('its cookies are gone', 'gone-' not in got.get('gone', ''), got)
    check('its storage too', left in ('null', ''), left)
    check('other sites keep theirs', 'keep-' in got.get('keep', '') and still == 'platelet-was-here', (got, still))
    # The engine may keep the file of a site's sign open; closing settles it.
    e.open(keep); e.say('forget-site gone.localhost'); e.wait('cleared', 6)
    e.close()
    found = found_in(w.home, b'gone.localhost')
    # Chromium lets the words stay in its files until it tidies up.
    KIND == 'full' and check('the forgotten site is named nowhere on the disk', not found, found)
    w.start(); e = w.e
    # A private tab leaves nothing on the disk.
    e.open(f'http://secret-place.{HERE}/plain', tab=2, private=True)
    e.js(store, tab=2); e.wait(None, 1)
    e.close()
    found = found_in(w.home, b'secret-place')
    check('a private tab leaves nothing on the disk', not found, found)
    w.start()
    e = w.e
    if KIND == 'full': e.say('clear-data'); check('clearing everything works', e.wait('cleared', 8) == 'cleared 1'); e.wait(None, 1)
    else: e.say('quit-sweep ')
    e.close()
    found = found_in(w.home, b'keep.localhost')
    check('after clearing nothing names a site', not found, found)
    w.start()


def sweeping(w):
    e, s = w.e, w.sites
    for n in ('keep', 'gone'):
        e.open(f'http://{n}.{HERE}/plain'); e.js("localStorage.setItem('mark', 'x'); 1")
        e.say('down 1 200 200 0 1 1'); e.say('up 1 200 200 0 1 1'); e.wait(None, 1)
    e.say('quit-sweep keep.localhost')
    e.close()
    found = found_in(w.home, b'gone.localhost')
    found = [f for f in found if 'leveldb' not in f]
    check('leaving can forget all sites but some', not found, found)
    w.start(); s.clear()
    w.e.open(f'http://keep.{HERE}/plain')
    check('those stay', 'keep-' in cookie(s.at('/plain')[0]), s.seen())


def found_in(home, what):
    out = []
    for at, _, files in os.walk(home):
        for f in files:
            if f == 'err': continue
            try:
                if what in open(f'{at}/{f}', 'rb').read() or what in f.encode(): out.append(f'{at}/{f}'[len(home):])
            except OSError: pass
    return out


def modes(w):
    w.e.open(f'http://one.{HERE}/plain')
    loose = []
    for at, dirs, files in os.walk(w.home):
        for f in files:
            m = os.lstat(f'{at}/{f}').st_mode
            if m & 0o077 and f not in ('err', 'rules.json'):
                # A file others may read is still safe in a folder they may not enter.
                p, shut = at, False
                while len(p) >= len(w.home): shut |= p != w.home and not os.stat(p).st_mode & 0o011; p = os.path.dirname(p)
                if not shut: loose.append(f'{at}/{f}'[len(w.home):])
    check('no file can be read by others', not loose, loose[:8])


def warned(w):
    e, s = w.e, w.sites
    bad = e.dir + '/bad.txt'
    open(bad, 'w').write('bad.test\nworse.test\n')
    e.say(f'proxy http://127.0.0.1:{PORT}')
    e.say(f'bad-hosts {bad}')
    e.say('load 1 https://sub.worse.test/plain'); e.say('show 1')
    got = e.wait('stopped 1', 6)
    check('a page on the list of bad sites is not opened', got == 'stopped 1 danger https://sub.worse.test/plain', got)
    e.wait(None, 1)
    check('and nobody hears of it', not [l for l in s.seen() if 'worse' in l['host']], s.seen())
    e.open('http://notbad.test:81/plain')
    check('a name that only ends alike is opened', bool(s.at('/plain')), s.seen())
    e.say('decided danger worse.test 1'); s.clear()
    e.say('load 1 https://worse.test/plain'); e.wait(None, 3)
    check('the reader can open it all the same', bool([l for l in s.seen() if 'worse' in l['host']]), s.seen())


def calling(w):
    # The engine for calls needs no other.
    if KIND == 'calls': return
    e = w.e
    e.say(f'gpu-script {BUILT}/gpu.js')
    said = {}
    for way in ('looks', 'chat', 'camera', 'says'):
        n = len(e.lines)
        e.open(f'http://localhost:{PORT}/file/calls.html?{way}', rest=3)
        said[way] = [l for l in e.lines[n:] if l.startswith('calls ')]
        print('     ', way, said[way], e.js("document.getElementById('t').textContent"))
    check('a page that is refused the camera for want of one is told of', said['camera'] == ['calls 1 localhost'], said)
    check('so is one that says this browser cannot call', said['says'] == ['calls 1 localhost'], said)
    check('one that only looks around, or talks of browsers, is not', not said['looks'] and not said['chat'], said)


cookies.secure = True


ALL = [encryption, quiet, cookies, passing, counted, traits, forgetting, sweeping, modes, warned, calling]
for t in ALL:
    if sys.argv[2:] and t.__name__ not in sys.argv[2:]: continue
    print(t.__name__)
    w = World(getattr(t, 'secure', False))
    try: t(w)
    except Exception as x: check(f'{t.__name__} ran', False, repr(x) + str(w.e.lines[-4:]))
    finally: w.end()
print('all well' if not check.bad else f'{check.bad} wrong')
sys.exit(1 if check.bad else 0)
