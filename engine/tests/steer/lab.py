# Tests of the relay for VPN and proxy extensions, with a real engine, small extensions and proxies of its own.
#   python3 ways.py | settings.py | failures.py
# PLATELET_ENGINE is the folder with the built engine; WEBKIT_ROOT as for run.sh. It needs gcc, openssl and an
# X display. Nothing leaves this computer: sites called *.test exist only behind the proxies in world.py.
import sys,os,json,zipfile,shutil,time,socket,tempfile,subprocess,select,atexit
HERE=os.path.dirname(os.path.abspath(__file__)); ENGINE=os.path.dirname(os.path.dirname(HERE)); BUILT=os.environ.get('PLATELET_ENGINE',ENGINE)
OUT=os.environ['STEER_OUT']=tempfile.mkdtemp(prefix='steer'); atexit.register(shutil.rmtree,OUT,True); os.chdir(OUT)
def sh(c): subprocess.run(c,shell=True,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
# GnuTLS takes no wildcard right below the top, so every test name stands in the certificate.
names=','.join('DNS:'+x+'.test' for x in [a+b for a in 'abtshfqxwpgm' for b in ['',*'0123456789']]+['slow','throws','bad','none','skip'])
sh('openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.pem -days 2 -subj "/CN=Platelet test CA"')
for n,alt in(('site',names),('proxy','DNS:localhost,IP:127.0.0.1')):
    open(n+'.ext','w').write(f'subjectAltName={alt}\nbasicConstraints=CA:FALSE'); sh(f'openssl req -newkey rsa:2048 -nodes -keyout {n}.key -out {n}.csr -subj "/CN={n}" && openssl x509 -req -in {n}.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -out {n}.pem -extfile {n}.ext')
sh(f'gcc -shared -fPIC -O1 -o spy.so {HERE}/spy.c -ldl')
os.environ.update(TESTCA=OUT+'/ca.pem',PLATELET_MUTE='1',DBUS_SESSION_BUS_ADDRESS='unix:path=/nonexistent'); os.environ.pop('WAYLAND_DISPLAY',None)
from world import *
def start(home):
    os.makedirs(home,exist_ok=True); dr=tempfile.mkdtemp(prefix='pl',dir=os.environ.get('XDG_RUNTIME_DIR','/tmp')); atexit.register(shutil.rmtree,dr,True)
    l=socket.socket(socket.AF_UNIX); l.bind(dr+'/s'); l.listen(1)
    env=dict(os.environ,LD_PRELOAD=OUT+'/spy.so',XDG_CONFIG_HOME=OUT+'/conf',XDG_DATA_HOME=home,XDG_CACHE_HOME=home+'/cache')
    p=subprocess.Popen([BUILT+'/run.sh',dr],stderr=subprocess.DEVNULL,env=env); l.settimeout(45); c,_=l.accept(); p.stdin=c.makefile('wb'); p.stdout=c.makefile('rb',0); return p
def pack(name,manifest,**files):
    p=f'{OUT}/{name}.xpi'
    with zipfile.ZipFile(p,'w') as z:
        z.writestr('manifest.json',json.dumps({'manifest_version':2,'name':name,'version':'1',**manifest}))
        for k,v in files.items(): z.writestr(k.replace('_','.'),v)
    return p
FF={'permissions':['proxy','webRequest','webRequestBlocking','storage','<all_urls>'],'background':{'scripts':['bg.js']},'browser_action':{'default_popup':'pop.html'}}
CR={'manifest_version':3,'permissions':['proxy','webRequest','webRequestAuthProvider','storage'],'host_permissions':['<all_urls>'],'background':{'service_worker':'bg.js'},'action':{'default_popup':'pop.html'},'update_url':'https://clients2.google.com/service/update2/crx'}
class Lab:
    def cmd(s,c): s.p.stdin.write((c+'\n').encode()); s.p.stdin.flush()
    def pump(s,secs,until=None):
        end=time.time()+secs
        while time.time()<end:
            if not select.select([s.p.stdout],[],[],max(0,end-time.time()))[0]: break
            d=os.read(s.p.stdout.fileno(),65536)
            if not d: s.log.append('EOF'); break
            s.buf+=d
            while b'\n' in s.buf:
                l,s.buf=s.buf.split(b'\n',1); l=l.decode()
                if l.startswith('frame'): s.cmd('ack'); continue
                s.log.append(l)
                if until and l.startswith(until): return True
        return False
    def __init__(s,home,fresh=True,first=()):
        atexit.register(lambda: s.p.poll() is None and s.p.kill())
        s.home=OUT+'/home-'+home; s.leak=OUT+'/'+home+'.leak'; os.environ['LEAK']=s.leak
        if fresh: shutil.rmtree(s.home,ignore_errors=True)
        if os.path.exists(s.leak): os.unlink(s.leak)
        s.p=start(s.home); s.buf=b''; s.log=[]
        for c in first: s.cmd(c)
        s.cmd('ext-shim '+ENGINE+'/ext.js')
    def add(s,name,path,t=8): s.cmd(f'ext-add {name} {path}'); s.pump(t,'ext-on'); s.pump(1.2)
    def load(s,url,id=1,t=9,verb='load'):
        k=len(s.log); s.cmd(f'{verb} {id} {url}'); s.cmd(f'show {id}'); end=time.time()+t
        while time.time()<end:
            s.pump(.3)
            new=s.log[k:]
            if any(x.startswith((f'done {id}',f'fail {id}')) for x in new): break
        s.pump(.3); new=s.log[k:]; f=[x for x in new if x.startswith(f'fail {id}')]; tt=[x for x in new if x.startswith(f'title {id}')]
        return f[-1] if f else tt[-1] if tt else 'NOTHING '+str(new[-3:])
    def js(s,code,id=1,t=4):
        k=len(s.log); s.cmd(f'js {id} {code}'); s.pump(t,f'js {id}'); r=[x for x in s.log[k:] if x.startswith(f'js {id}')]; return r[-1].split(' ',3)[3] if r and len(r[-1].split(' ',3))>3 else 'none'
    def names(s): return sorted({l.strip() for l in open(s.leak)}) if os.path.exists(s.leak) else []
    def outside(s,*ok): # what went anywhere but to these ports
        relay=[x.split(' ')[3].rsplit(':',1)[1] for x in s.log if x.startswith('steering ') and x!='steering -']
        ports={str(p) for p in ok}|set(relay[-1:]); return [l for l in s.names() if not (l.split(' ')[1]=='connect' and l.rsplit(':',1)[1] in ports and ('127.0.0.1' in l or '[::1]' in l)) and not l.endswith((':0','name 127.0.0.1','name localhost'))]
    def end(s): s.cmd('quit'); s.p.wait(8)
good=0;bad=0
def check(what,ok,more=''):
    global good,bad
    if ok: good+=1
    else: bad+=1
    import builtins; builtins.tally=f'{good} good {bad} bad'
    print(('ok   ' if ok else 'BAD  ')+what+('' if ok else ' :: '+str(more)[:500]),flush=True)
def bad_any(): return 1 if bad else 0
