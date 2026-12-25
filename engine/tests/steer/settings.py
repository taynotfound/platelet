from lab import *
P=Proxy('plain','http'); L=Proxy('login','http','u:p w'); T=Proxy('tls','http','tina:secret',tls=True); S=Proxy('socks','socks')
# A page of the extension does what the test says, by its address.
pop='<script src="pop.js"></script>'
popjs='''(async()=>{ const c=new URLSearchParams(location.search).get("c"); const b=globalThis.browser||chrome; const go=v=>b.proxy.settings.set({value:v,scope:"regular"});
 const H=(host,port,scheme)=>({host,port,scheme}); try { const r=await eval("(async()=>{"+c+"})()"); document.title="R "+JSON.stringify(r); } catch(e){ document.title="E "+e; } })()'''
n=100
def do(ext,code,t=6):
    global n; n+=1
    from urllib.parse import quote
    k=len(d.log); d.cmd(f'load {n} platelet-ext://{ext}/pop.html?c={quote(code)}'); end=time.time()+t
    while time.time()<end:
        d.pump(.2); r=[x.split(' ',2)[2] for x in d.log[k:] if x.startswith((f'title {n} R',f'title {n} E'))]
        if r: d.cmd(f'close {n}'); return r[-1]
    return 'none'
d=Lab('t2')
d.add('chromy',pack('chromy',CR,bg_js='''globalThis.done=[];chrome.webRequest.onAuthRequired.addListener((d,cb)=>{ setTimeout(()=>cb({authCredentials:d.challenger.port===%d?{username:"tina",password:"secret"}:{username:"u",password:"p w"}}),50); },{urls:["<all_urls>"]},["asyncBlocking"]);
chrome.proxy.onProxyError.addListener(e=>done.push(e.error)); chrome.runtime.onMessage.addListener((m,s,r)=>{r(done)});'''%T.port,pop_html=pop,pop_js=popjs))
def via(name,host,want,safe=True,i=1,verb='load'):
    k=len(seen); r=d.load(('https' if safe else 'http')+f'://{host}/',i,verb=verb); new=seen[k:]; check(name,host in r and want in str(new) and 'fail' not in r and 'LEAKED' not in r,(r,new))
def fails(name,host,t=9,safe=True):
    k=len(seen); r=d.load(('https' if safe else 'http')+f'://{host}/',t=t); check(name,r.startswith('fail') and not any(x[0]=='site' for x in seen[k:]),(r,seen[k:])); return r
check('Nobody steers before anything is set',not [x for x in d.log if x.startswith('steering')],d.log[-5:])
r=do('chromy','return [typeof chrome.proxy.onRequest,(await chrome.proxy.settings.get({incognito:false}))]'); check('Chrome form, untouched','"undefined",{"value":{"mode":"system"},"levelOfControl":"controllable' in r,r)
r=do('chromy',f'await go({{mode:"fixed_servers",rules:{{singleProxy:H("127.0.0.1",{L.port},"http"),bypassList:["skip.test","<local>"]}}}}); return chrome.proxy.settings.get({{}})'); check('fixed_servers taken','controlled_by_this_extension' in r and 'singleProxy' in r,r)
via('fixed_servers, login over a callback','a.test',"'login', 'CONNECT'"); fails('A host on the bypass list goes directly (and is nowhere)','skip.test')
check('  and its name was asked for here',any('name skip.test' in x for x in d.names()),d.names())
do('chromy',f'await go({{mode:"fixed_servers",rules:{{proxyForHttp:H("127.0.0.1",{P.port}),proxyForHttps:H("localhost",{T.port},"https")}}}})')
via('Its own proxy for safe pages','b.test',"'tls', 'CONNECT'"); via('and for open ones','b1.test',"'plain', 'CONNECT'",False)
pac='''function FindProxyForURL(url,host){ if(shExpMatch(host,"*x.test")) return "PROXY 127.0.0.1:1; DIRECT"; if(host==="loop.test"||host==="slow.test") for(;;); if(host==="throws.test") throw 1; if (dnsResolve(host)) return "DIRECT"; if (typeof fetch!=="undefined"||typeof document!=="undefined") return "PROXY 127.0.0.1:2"; if (url.substring(0,6)==="https:") return "SOCKS5 127.0.0.1:%d"; return "PROXY 127.0.0.1:1; PROXY 127.0.0.1:%d"; }'''%(S.port,P.port)
r=do('chromy','await go({mode:"pac_script",pacScript:{data:%s}}); return 1'%json.dumps(pac)); via('PAC script','s.test',"'socks', 'socks5'"); via('PAC, second proxy when the first is down','s1.test',"'plain', 'CONNECT'",False)
print(fails('PAC, DIRECT after a proxy that is down is not taken','x.test')); fails('PAC throws','throws.test')
t=time.time(); print(fails('PAC never ends','slow.test')); print('  after %.1f s'%(time.time()-t)); via('and works on after it','s2.test',"'socks', 'socks5'")
r=do('chromy','return chrome.runtime.sendMessage(1)'); check('onProxyError heard','ERR_PROXY' in r,r)
# A second one, in Firefox's form.
d.add('foxy',pack('foxy',{**FF,'permissions':FF['permissions']+['privacy','management']},bg_js='globalThis.ch=[];browser.proxy.settings.onChange.addListener(d=>ch.push(d.levelOfControl));browser.runtime.onMessage.addListener(async()=>ch)',pop_html=pop,pop_js=popjs))
r=do('foxy',f'await go({{proxyType:"manual",http:"127.0.0.1:{P.port}",httpProxyAll:true,passthrough:"skip.test"}}); return browser.proxy.settings.get({{}})'); check('The second is told who is in charge','controlled_by_other_extensions' in r,r)
via('and changes nothing','s3.test',"'socks', 'socks5'")
do('chromy','await chrome.proxy.settings.clear({scope:"regular"})'); d.pump(.5); check('It takes over once the first lets go',[x for x in d.log if x.startswith('steering')][-1].startswith('steering foxy on'),d.log[-4:]); via('Firefox form, manual','a1.test',"'plain', 'CONNECT'")
r=do('foxy','return browser.runtime.sendMessage(1)'); print('changes heard',r)
r=do('foxy','await go({proxyType:"autoConfig",autoConfigUrl:"data:,"+encodeURIComponent(%s)}); return 1'%json.dumps(pac)); via('Firefox form, autoConfigUrl','a2.test',"'socks', 'socks5'")
r=do('foxy',f'await go({{proxyType:"manual",socks:"127.0.0.1:{S.port}",socksVersion:5}}); return 1'); via('Firefox form, manual SOCKS','a3.test',"'socks', 'socks5'",False)
r=do('foxy','await browser.privacy.network.webRTCIPHandlingPolicy.set({value:"disable_non_proxied_udp"}); return [await browser.privacy.network.webRTCIPHandlingPolicy.get({}),(await browser.management.getAll()).length,await browser.extension.isAllowedIncognitoAccess()]'); check('privacy and management','disable_non_proxied_udp","levelOfControl":"controlled_by_this' in r and ',1,true' in r,r)
# The reader's own proxy.
d.cmd(f'proxy http://127.0.0.1:{P.port}'); d.pump(.5); check("The reader's proxy wins",d.log[-1]=='steering -' or 'steering -' in d.log[-4:],d.log[-4:]); via('and is used','b2.test',"'plain', 'CONNECT'")
r=do('foxy','return browser.proxy.settings.get({})'); check('and extensions are told','not_controllable' in r,r)
d.cmd('proxy '); d.pump(.5); via('Without it the extension steers again','b3.test',"'socks', 'socks5'")
d.cmd('ext-off foxy'); d.pump(.5); check('Turned off','steering -' in d.log[-3:],d.log[-3:])
out=[x for x in d.outside(P.port,L.port,T.port,S.port,1,2) if 'skip.test' not in x]; check('Nothing went around the relay',not out,out)
d.end(); print(tally); sys.exit(bad_any())
