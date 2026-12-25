from lab import *
import subprocess,socket as so
P=Proxy('plain','http'); S=Proxy('socks','socks')
bg='''browser.proxy.onRequest.addListener(d=>{ if (globalThis.way) return globalThis.way; return {type:"http",host:"127.0.0.1",port:%d}; },{urls:["<all_urls>"]});
browser.runtime.onMessage.addListener(async m=>{ if(m==="crash"){ const l=[]; for(;;) l.push(new Uint8Array(1e8).fill(7)); } if(m==="socks") way={type:"socks",host:"127.0.0.1",port:%d}; if(m==="fetch") return (await fetch("https://a9.test/")).status; });'''%(P.port,S.port)
pop='<script src="pop.js"></script>'; popjs='const m=new URLSearchParams(location.search).get("m"); browser.runtime.sendMessage(m).then(r=>document.title="R "+r,e=>document.title="E "+e)'
xpi=pack('late',FF,bg_js=bg,pop_html=pop,pop_js=popjs)
d=Lab('t3',first=['steer late']); d.pump(.5); print([x for x in d.log if x.startswith('steer')])
k=len(seen); d.cmd('load 1 https://a.test/'); d.cmd('show 1'); d.pump(2.5); check('Before the extension is there nothing is sent',len(seen)==k and not any('a.test' in x for x in d.names()),(seen[k:],d.names()))
d.add('late',xpi); d.pump(3); r=[x for x in d.log if x.startswith(('title 1','fail 1'))]; check('and the page waits for it','a.test' in str(r) and "'plain'" in str(seen),(r,seen))
relay=int([x.split(' ')[3].rsplit(':',1)[1] for x in d.log if x.startswith('steering late')][-1])
# Others at the door
def door(data):
    c=so.create_connection(('127.0.0.1',relay),5); c.settimeout(5); c.sendall(data); o=b''
    try:
        while True:
            x=c.recv(999)
            if not x: break
            o+=x
            if o==b'\5\2': c.sendall(b'\1\3web\5wrong'); 
    except OSError: pass
    c.close(); return o
k=len(seen); a=door(b'\5\1\0'); b=door(b'\5\1\2'); c=door(b'CONNECT a.test:443 HTTP/1.1\r\n\r\n'); e=door(b'GET http://a.test/ HTTP/1.1\r\nHost: a.test\r\nProxy-Authorization: Basic d2ViOng=\r\n\r\n'); check('Strangers are turned away',a==b'\5\xff' and b==b'\5\2\1\1' and b'407' in c and b'407' in e and len(seen)==k,(a,b,c,e,seen[k:]))
r=d.load(f'http://127.0.0.1:{relay}/'); check('Web pages too','407' not in r and len(seen)==k,(r,seen[k:]))
# Things a page does besides loading
page='https://a.test/'; d.load(page); k=len(seen)
d.js('''(()=>{for(const [r,h] of [["dns-prefetch","https://b1.test"],["preconnect","https://b2.test"],["prefetch","https://b3.test/x"]]){const l=document.createElement("link");l.rel=r;l.href=h;document.head.append(l);} new Image().src="https://b4.test/i.png"; fetch("https://b5.test/f"); navigator.sendBeacon("https://b6.test/b","x"); try{new WebSocket("wss://b7.test/w")}catch(e){} const f=document.createElement("iframe");f.src="https://b8.test/";document.body.append(f); new EventSource("https://b9.test/e"); const w=new Worker(URL.createObjectURL(new Blob(["fetch('https://s1.test/')"])));return 1})()''')
d.pump(4); s=str(seen[k:]); check('Images, scripts, sockets, frames, workers through the proxy',all(f"'plain', 'CONNECT', '{h}.test:443'" in s for h in('b4','b5','b6','b7','b8','b9','s1')),s)
k=len(seen); d.cmd('js 1 location.href="https://a4.test/file.bin"'); d.pump(3); print('  download:',[x for x in d.log[-12:] if 'down' in x or 'a4' in x][:4]); check('Downloads through the proxy',"'plain', 'CONNECT', 'a4.test:443'" in str(seen[k:]),seen[k:])
# The way changes: old lines are not used again
d.load('https://a6.test/'); d.load('platelet-ext://late/pop.html?m=socks',id=5,t=2); d.pump(2.3); k=len(seen); d.js('fetch("/again").then(r=>document.title="F "+r.status,e=>document.title="FE "+e)'); d.pump(3); check('An old connection is not used once the way changed',"'socks', 'socks5', 'a6.test:443'" in str(seen[k:]) and 'F 200' in str(d.log[-8:]),(seen[k:],d.log[-5:]))
d.load('platelet-ext://late/pop.html?m=fetch',id=6,t=6); check('Its own requests are steered as well','a9.test' in str(seen),seen[-4:])
P.stop(); S.stop(); k=len(seen); r=d.load('https://a7.test/'); check('Proxies gone: nothing works',r.startswith('fail') and len(seen)==k,(r,seen[k:]))
# Crash
import signal
def kids(p): return [int(x) for x in subprocess.run(['ps','--ppid',str(p),'-o','pid=','-C','x'],capture_output=True,text=True).stdout.split()]
allp=subprocess.run(['ps','-eo','pid,ppid,args'],capture_output=True,text=True).stdout.splitlines(); tree={d.p.pid}
for _ in range(5): tree|={int(l.split()[0]) for l in allp[1:] if int(l.split()[1]) in tree}
webs=[int(l.split()[0]) for l in allp[1:] if int(l.split()[0]) in tree and 'WebKitWebProcess' in l and 'bwrap' not in l]
for w in webs: os.kill(w,signal.SIGKILL)   # all page processes of this engine, the extension's among them
d.pump(.6); st=[x for x in d.log if x.startswith('steering')][-1]; check('A crash puts everything on hold',' waits ' in st,st)
d.pump(6); st=[x for x in d.log if x.startswith('steering')][-1]; check('and the extension comes back',' on ' in st,st)
d.cmd('ext-off late'); d.pump(.5); check('Off',[x for x in d.log if x.startswith('steering')][-1]=='steering -')
out=d.outside(P.port,S.port); check('Nothing went around the relay',not out,out); d.end()
# Never comes back
d=Lab('t3',fresh=False,first=['steer gone']); k=len(seen); r=d.load('https://a.test/',t=25); check('It never comes: fail',r.startswith('fail') and not any('a.test' in x for x in d.names()),(r,d.names())); print(r)
d.cmd('steer-not'); d.pump(.5); d.load('https://a.test/'); check("Going on without it, at the reader's word",any('name a.test' in x for x in d.names()),d.names()); d.end(); print(tally); sys.exit(bad_any())
