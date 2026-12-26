"""What the reader wrote and fetches must not get lost: pages sent to sleep, with either engine's own part of it.

  PLATELET_ENGINE=... python3 engine/tests/keep_test.py [WORD]     only tests with WORD in their name
See guard_run.py for what has to be set.
"""
import http.server, os, shutil, sys, tempfile, threading, time
from guard_run import Engine

FORM = b"""<title>form</title><form><input id=f><textarea id=t></textarea><input type=file id=up style=display:none></form>
<div id=e contenteditable style="min-height:30px"></div><p style="height:3000px">long"""


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.end_headers()
        self.wfile.write(FORM)

    def log_message(self, *a): pass


def typed(e, at, text):
    """Presses keys in the element with that id, as only those count as writing."""
    e.js(f'document.getElementById("{at}").focus()')
    e.say('focus 1 1')
    e.say(f'text 1 {text}')
    e.wait(None, 0.6)


def behind(e, how=''):
    """Asks page 1 to sleep while another one is in front."""
    e.open(e.site + '/other', 2)
    e.say(f'nap 1{how}')
    return e.wait('napped 1')


def test_an_untouched_page_sleeps(e):
    e.open(e.site + '/')
    assert behind(e) == 'napped 1 1'


def test_written_text_keeps_a_page_awake(e):
    e.open(e.site + '/')
    typed(e, 't', 'half a letter')
    assert behind(e) == 'napped 1 0'
    assert e.js('document.getElementById("t").value') == 'half a letter'


def test_a_private_page_sleeps_without_a_file(e):
    e.open(e.site + '/', private=True)
    e.js('scrollTo(0, 900)')
    e.wait(None, 1)
    assert behind(e) == 'napped 1 1'
    naps = os.path.dirname(e.dir) + f'/platelet-{os.getpid()}-naps'
    assert not os.path.exists(naps + '/1')
    e.open(e.site + '/', private=True)
    assert e.js('scrollY') == '900'


def test_text_stays_even_where_the_page_must_sleep(e):
    e.open(e.site + '/')
    typed(e, 'e', 'half a letter')
    assert behind(e, ' must') == 'napped 1 0'


def test_a_picked_file_keeps_a_page_awake(e):
    e.open(e.site + '/')
    e.js('{ const d = new DataTransfer(); d.items.add(new File(["x"], "x.txt")); document.getElementById("up").files = d.files }')
    assert behind(e) == 'napped 1 0'
    e.say('nap 1 must')
    assert e.wait('napped 1') == 'napped 1 1'


if __name__ == '__main__':
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    bad = 0
    for name, run in list(globals().items()):
        if not name.startswith('test_') or (len(sys.argv) > 1 and sys.argv[1] not in name): continue
        home = tempfile.mkdtemp(prefix='keep')
        e = Engine(home)
        e.site = f'http://127.0.0.1:{server.server_port}'
        try:
            run(e)
            print('ok  ', name)
        except AssertionError as x:
            bad += 1
            print('FAIL', name, x, [l for l in e.lines if l.startswith(('nap', 'fail', 'dl', 'log'))][-5:])
        finally:
            e.close()
            shutil.rmtree(home, ignore_errors=True)
    sys.exit(bad > 0)
