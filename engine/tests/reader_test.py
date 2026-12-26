#!/usr/bin/env python3
# The window for screen readers (pkg/ui/linux/a11y_linux.c), read back as a screen reader would, on a session bus
# of its own. Needs a C compiler, dbus-daemon, at-spi2-core and Python's gi with Atspi.
import os, shutil, subprocess, sys, tempfile, time
here = os.path.dirname(os.path.abspath(__file__))
top = os.path.join(here, '..', '..')
tmp = tempfile.mkdtemp()
procs = []

def stop():
    for p in reversed(procs):
        p.kill(); p.wait()
    shutil.rmtree(tmp, ignore_errors=True)

def main():
    prog = tmp + '/window'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu2x', '-g', '-Wall', '-Wextra', '-DUI_LINUX_HAS_SHELL=1', '-I' + top + '/pkg/ui/linux',
                    here + '/reader/window.c', top + '/pkg/ui/linux/a11y_linux.c', '-o', prog, '-lpthread', '-ldl'], check=True)
    launcher = next(p for p in ('/usr/libexec/at-spi-bus-launcher', '/usr/lib/at-spi2-core/at-spi-bus-launcher') if os.path.exists(p))
    os.mkdir(tmp + '/services')
    open(tmp + '/services/a.service', 'w').write('[D-BUS Service]\nName=org.a11y.Bus\nExec=%s\n' % launcher)
    open(tmp + '/conf', 'w').write('<busconfig><type>session</type><listen>unix:path=%s/bus</listen><servicedir>%s/services</servicedir>'
        '<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>' % (tmp, tmp))
    os.makedirs(tmp + '/run', mode=0o700)
    for k in ('DISPLAY', 'WAYLAND_DISPLAY', 'AT_SPI_BUS_ADDRESS'): os.environ.pop(k, None)
    os.environ.update(HOME=tmp, XDG_RUNTIME_DIR=tmp + '/run', XDG_CONFIG_HOME=tmp + '/c', XDG_CACHE_HOME=tmp + '/k', GSETTINGS_BACKEND='memory',
                      DBUS_SESSION_BUS_ADDRESS='unix:path=%s/bus' % tmp)
    procs.append(subprocess.Popen(['dbus-daemon', '--config-file=' + tmp + '/conf', '--nofork']))
    while not os.path.exists(tmp + '/bus'): time.sleep(0.05)

    win = subprocess.Popen([prog], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    procs.append(win)
    os.set_blocking(win.stdout.fileno(), False)
    def said(word, wait=5):
        end = time.time() + wait; got = b''
        while time.time() < end:
            got += win.stdout.read() or b''
            if word.encode() in got: return True
            time.sleep(0.02)
        return False
    time.sleep(0.5)
    # Nobody listens: one thread, no libdbus, and asking has not started the service.
    assert len(os.listdir('/proc/%d/task' % win.pid)) == 1
    assert 'libdbus' not in open('/proc/%d/maps' % win.pid).read()
    names = subprocess.run(['dbus-send', '--session', '--print-reply', '--dest=org.freedesktop.DBus', '/', 'org.freedesktop.DBus.ListNames'], capture_output=True, text=True).stdout
    assert 'org.freedesktop.DBus' in names and 'org.a11y.Bus' not in names

    import gi
    gi.require_version('Atspi', '2.0')
    from gi.repository import Atspi as A, Gio, GLib
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    def reader(on):
        # The service turns IsEnabled on along with the other, but not off again.
        for what in ('ScreenReaderEnabled', 'IsEnabled'):
            bus.call_sync('org.a11y.Bus', '/org/a11y/bus', 'org.freedesktop.DBus.Properties', 'Set',
                          GLib.Variant('(ssv)', ('org.a11y.Status', what, GLib.Variant('b', on))), None, 0, 5000, None)
    reader(True)
    assert said('on')
    app = None
    for _ in range(100):
        d = A.get_desktop(0)
        app = next((c for c in (d.get_child_at_index(i) for i in range(d.get_child_count())) if c and c.get_name() == 'Platelet'), None)
        if app and app.get_child_count() and app.get_child_at_index(0).get_child_count(): break
        time.sleep(0.05)
    frame = app.get_child_at_index(0)
    assert (frame.get_role_name(), frame.get_name()) == ('frame', 'A page')
    assert frame.get_state_set().contains(A.StateType.ACTIVE)
    group = frame.get_child_at_index(0)
    kids = [group.get_child_at_index(i) for i in range(group.get_child_count())]
    assert [(k.get_role_name(), k.get_name()) for k in kids] == [('push button', 'Back'), ('check box', 'Dark'), ('entry', 'Address'), ('password text', 'Password')]
    back, dark, field, secret = kids
    assert back.get_state_set().contains(A.StateType.FOCUSED) and not field.get_state_set().contains(A.StateType.FOCUSED)
    e = A.Component.get_extents(back, A.CoordType.WINDOW)
    assert (e.x, e.y, e.width, e.height) == (20, 20, 100, 20)
    assert A.Action.do_action(back, 0) and said('act 7 1 2')
    assert A.Component.grab_focus(field) and said('act 7 2 4')
    # Not what a password field holds, nor how long it is.
    assert A.Text.get_character_count(secret) == 0 and A.Text.get_text(secret, 0, -1) == '' and secret.get_description() == ''

    seen = []
    ear = A.EventListener.new(lambda e: seen.append((e.type, e.detail1, e.source.get_name(), e.any_data if isinstance(e.any_data, str) else None)))
    for t in ('object:state-changed', 'object:text-changed', 'object:text-caret-moved', 'object:children-changed', 'object:announcement'): ear.register(t)
    win.stdin.write(b'1\n'); win.stdin.flush()
    GLib.timeout_add(700, lambda: (win.stdin.write(b's\n'), win.stdin.flush()) and False)
    GLib.timeout_add(1500, A.event_quit)
    A.event_main()
    for want in (('object:state-changed:checked', 1, 'Dark', None), ('object:state-changed:focused', 0, 'Back', None), ('object:state-changed:focused', 1, 'Address', None),
                 ('object:text-changed:insert', 1, 'Address', '\u00e9llo'), ('object:text-caret-moved', 5, 'Address', None), ('object:announcement', 1, 'A page', 'Saved')):
        assert want in seen, (want, seen)
    assert any(t == 'object:children-changed:add' for t, *_ in seen)
    group.clear_cache()
    assert 'bad ' in group.get_child_at_index(4).get_name()
    assert A.Text.get_text(field, 0, -1) == 'h\u00e9llo' and A.Text.get_caret_offset(field) == 5

    reader(False)
    assert said('off')
    for _ in range(100):
        if len(os.listdir('/proc/%d/task' % win.pid)) == 1: break
        time.sleep(0.05)
    else: raise AssertionError('the thread stayed')
    print('reader: ok')

try: main()
finally: stop()
