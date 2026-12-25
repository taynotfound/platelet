# A small world on this computer: sites called *.test that only exist behind proxies, and proxies of all kinds.
import socket,threading,ssl,base64,select,http.server,struct,os,time
D=os.environ['STEER_OUT']; seen=[]  # what came through which proxy
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(s,*a): pass
    def do_GET(s):
        seen.append(('site',s.headers.get('Host'),s.path)); bad=[k for k in s.headers if k.lower().startswith('proxy')]
        b=(b'/'*300000 if s.path=='/big' else ('<!doctype html><title>%s%s</title><p>hello'%(s.headers.get('Host'),' LEAKED '+str(bad) if bad else '')).encode())
        s.send_response(200); s.send_header('Content-Type','application/octet-stream' if s.path=='/file.bin' else 'text/html'); s.send_header('Access-Control-Allow-Origin','*'); s.send_header('Content-Length',str(len(b))); s.end_headers(); s.wfile.write(b)
    def do_POST(s):
        n=int(s.headers.get('Content-Length',0)); b=s.rfile.read(n); s.send_response(200); s.send_header('Content-Length',str(len(b))); s.send_header('Access-Control-Allow-Origin','*'); s.end_headers(); s.wfile.write(b)
def site(tls):
    v=http.server.ThreadingHTTPServer(('127.0.0.1',0),H); v.daemon_threads=True
    if tls: c=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(D+'/site.pem',D+'/site.key'); v.socket=c.wrap_socket(v.socket,server_side=True)
    threading.Thread(target=v.serve_forever,daemon=True).start(); return v.server_port
PLAIN,SAFE=site(False),site(True)
def dial(h,p):
    if not h.endswith('.test'): raise OSError('no such host '+h)
    return socket.create_connection(('127.0.0.1',PLAIN if p==80 else SAFE if p==443 else p),5)
def pipe(a,b):
    try:
        def one(x,y):
            try:
                while True:
                    d=x.recv(65536)
                    if not d: break
                    y.sendall(d)
            except OSError: pass
            for z in(x,y):
                try: z.shutdown(socket.SHUT_RDWR)
                except OSError: pass
        t=threading.Thread(target=one,args=(a,b),daemon=True); t.start(); one(b,a); t.join()
    finally: a.close(); b.close()
def head(c):
    h=b''
    while b'\r\n\r\n' not in h:
        d=c.recv(1)
        if not d: raise OSError('gone')
        h+=d
    return h
class Proxy:
    def __init__(s,name,kind,login=None,tls=False,only443=False):
        s.name,s.kind,s.login,s.only443=name,kind,login,only443; s.live=[]; s.auth=[]
        s.l=socket.socket(); s.l.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); s.l.bind(('127.0.0.1',0)); s.l.listen(100); s.port=s.l.getsockname()[1]; s.ctx=None
        if tls: s.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); s.ctx.load_cert_chain(D+'/proxy.pem',D+'/proxy.key')
        threading.Thread(target=s.run,daemon=True).start()
    def run(s):
        while True:
            try: c,_=s.l.accept()
            except OSError: return
            threading.Thread(target=s.one,args=(c,),daemon=True).start()
    def stop(s):
        s.l.shutdown(socket.SHUT_RDWR); s.l.close()
        for c in s.live:
            try: c.shutdown(socket.SHUT_RDWR)
            except OSError: pass
    def one(s,c):
        try:
            c.settimeout(60)
            if s.ctx: c=s.ctx.wrap_socket(c,server_side=True)
            s.live.append(c); getattr(s,s.kind)(c)
        except Exception as e: seen.append((s.name,'error',repr(e)[:80]))
        finally:
            try: c.close()
            except OSError: pass
    def http(s,c):
        h=head(c).decode('latin1'); L=h.split('\r\n'); m,u,_=L[0].split(' ',2); hd={k.lower():v.strip() for k,_,v in(x.partition(':') for x in L[1:] if x)}
        a=hd.get('proxy-authorization'); s.auth.append(a)
        host,_,port=(u if m=='CONNECT' else u.split('/')[2]).rpartition(':') if m=='CONNECT' or ':' in u.split('/')[2] else (u.split('/')[2],'','80')
        if m=='CONNECT' and s.only443 and port!='443': seen.append((s.name,'403',u)); c.sendall(b'HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n'); return
        if s.login and a!='Basic '+base64.b64encode(s.login.encode()).decode(): seen.append((s.name,'407',u)); c.sendall(b'HTTP/1.1 407 Who\r\nProxy-Authenticate: Basic realm="test realm"\r\nContent-Length: 0\r\nConnection: close\r\n\r\n'); return
        seen.append((s.name,m,u)); o=dial(host.strip('[]'),int(port))
        if m=='CONNECT': c.sendall(b'HTTP/1.1 200 OK\r\n\r\n')
        else: o.sendall(h.encode('latin1').replace(('http://'+u.split('/')[2]).encode(),b'',1).replace(('Proxy-Authorization: '+(a or '')+'\r\n').encode(),b''))
        pipe(c,o)
    def socks(s,c):
        def r(n):
            b=b''
            while len(b)<n:
                d=c.recv(n-len(b))
                if not d: raise OSError('gone')
                b+=d
            return b
        v=r(1)[0]
        if v==4:
            _,p,ip=struct.unpack('>BH4s',r(7)); 
            while r(1)!=b'\0': pass
            n=b''
            while True:
                x=r(1)
                if x==b'\0': break
                n+=x
            seen.append((s.name,'socks4a',f'{n.decode()}:{p}')); o=dial(n.decode(),p); c.sendall(b'\0\x5a'+b'\0'*6); pipe(c,o); return
        ms=r(r(1)[0])
        if s.login:
            if 2 not in ms: c.sendall(b'\5\xff'); seen.append((s.name,'nologin','')); return
            c.sendall(b'\5\2'); r(1); u=r(r(1)[0]); p=r(r(1)[0]); ok=(u+b':'+p).decode()==s.login; c.sendall(b'\1'+(b'\0' if ok else b'\1'))
            if not ok: seen.append((s.name,'badlogin','')); return
        else: c.sendall(b'\5\0')
        _,_,_,t=r(4); h=r(r(1)[0]).decode() if t==3 else '.'.join(map(str,r(4))) if t==1 else r(16).hex(); p=struct.unpack('>H',r(2))[0]
        seen.append((s.name,'socks5',f'{h}:{p}')); 
        try: o=dial(h,p)
        except OSError: c.sendall(b'\5\4\0\1'+b'\0'*6); raise
        c.sendall(b'\5\0\0\1'+b'\0'*6); pipe(c,o)
