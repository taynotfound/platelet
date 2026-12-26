from lab import *
P=Proxy('plain','http'); L=Proxy('login','http','u:p w'); T=Proxy('tls','http','tina:secret',tls=True); S=Proxy('socks','socks','sam:sesame'); S4=Proxy('socks4','socks'); Q=Proxy('squid','http','u:p w',only443=True)
bg='''
const W={a:{type:"http",host:"127.0.0.1",port:%d},b:{type:"http",host:"127.0.0.1",port:%d},t:{type:"https",host:"localhost",port:"%d"},s:{type:"socks",host:"127.0.0.1",port:%d,username:"sam",password:"sesame",proxyDNS:true},
 w:{type:"socks",host:"127.0.0.1",port:%d,username:"sam",password:"wrong"},f:{type:"socks4",host:"127.0.0.1",port:%d},h:{type:"https",host:"localhost",port:%d,proxyAuthorizationHeader:"Basic "+btoa("tina:secret")},q:{type:"http",host:"127.0.0.1",port:%d},
 x:[{type:"http",host:"127.0.0.1",port:1},{type:"direct"}],bad:{type:"weird",host:"q",port:1}};
globalThis.seen=[]; globalThis.auth=[];
browser.proxy.onRequest.addListener(async d=>{seen.push(d.url+(d.incognito?"!":"")); const n=new URL(d.url).hostname.split(".")[0].replace(/[0-9]/g,""); if(n==="throws") throw new Error("no"); if(n==="slow") await new Promise(r=>setTimeout(r,60000)); if (n==="none") return null; return W[n]||W.a;},{urls:["<all_urls>"]});
browser.webRequest.onAuthRequired.addListener(d=>{auth.push(d.isProxy+" "+d.challenger.host+":"+d.challenger.port+" "+d.realm); if(d.challenger.port===%d) return {authCredentials:{username:"tina",password:"secret"}}; return Promise.resolve({authCredentials:{username:"u",password:"p w"}});},{urls:["<all_urls>"]},["blocking"]);
'''%(P.port,L.port,T.port,S.port,S.port,S4.port,T.port,Q.port,T.port)
d=Lab('t1'); d.add('foxy',pack('foxy',FF,bg_js=bg,pop_html='<title>pop</title>'))
def via(name,host,want,safe=True):
    k=len(seen); r=d.load(('https' if safe else 'http')+f'://{host}/'); new=seen[k:]; check(name,host in r and want in str(new) and 'fail' not in r and 'LEAKED' not in r,(r,new))
via('HTTP proxy, safe page','a.test',"'plain', 'CONNECT', 'a.test:443'")
via('HTTP proxy with a login asked for','b.test',"'login', 'CONNECT'"); via('HTTPS proxy with a login asked for','t.test',"'tls', 'CONNECT'")
via('HTTPS proxy with a login sent along','h.test',"'tls', 'CONNECT'"); via('SOCKS5 with a login','s.test',"'socks', 'socks5', 's.test:443'"); via('SOCKS4','f.test',"'socks4', 'socks4a', 'f.test:443'")
via('and its safe pages','q1.test',"'squid', 'CONNECT', 'q1.test:443'")
# Encryption is tried first. Such a proxy lets it through, so the page never has to be fetched in the open.
k=len(seen); r=d.load('http://q2.test/'); check('An open address is opened safely where the proxy can',"'squid', 'CONNECT', 'q2.test:443'" in str(seen[k:]) and 'GET' not in str(seen[k:]) and 'q2.test' in r,(r,seen[k:]))
# Without that, open pages stay open, and this proxy has to be asked for them in the old manner.
d.cmd('guard 1 0'); d.pump(1)
via('HTTP proxy, open page','a1.test',"'plain', 'CONNECT', 'a1.test:80'",False); via('Proxy that tunnels to safe pages only','q.test',"'squid', 'GET'",False)
d.cmd('guard 1 1'); d.pump(1)
def fails(name,host,t=9):
    k=len(seen); r=d.load(f'https://{host}/',t=t); check(name,r.startswith('fail') and not any(x[0]=='site' for x in seen[k:]),(r,seen[k:])); return r
print(fails('Proxy is down, a direct way named last','x.test')); print(fails('Wrong SOCKS login','w.test')); fails('Listener throws','throws.test'); fails('Kind of proxy unknown','bad.test')
t=time.time(); print(fails('Listener never answers','slow.test',26)); print('  after %.0f s'%(time.time()-t))
k=len(seen); r=d.load('https://a5.test/',id=2,verb='load-private'); check('Private tab goes the same way','a5.test' in r and "'plain'" in str(seen[k:]),(r,seen[k:]))
d.cmd('ext-page foxy'); d.pump(1,'ext-open'); u=[x.split(' ',1)[1] for x in d.log if x.startswith('ext-open')][-1]; d.load(u,id=7)
print('levels',d.js('browser.proxy.settings.get({}).then(r=>document.title="L "+JSON.stringify(r))',7),[x for x in d.log if 'title 7 L' in x] or d.pump(1) or [x for x in d.log if 'title 7 L' in x])
out=d.outside(P.port,L.port,T.port,S.port,S4.port,Q.port,1); check('Nothing went around the relay',not out,out)
check('Nothing about logins in the log',not any(w in x for x in d.log for w in('sesame','p w','secret')))
import subprocess; check('or on the disk',not subprocess.run(['grep','-rlE','sesame|secret',d.home],capture_output=True,text=True).stdout.replace('foxy.xpi',''),'found')
d.end(); print(tally); sys.exit(bad_any())
