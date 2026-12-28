// sharp.js beside a stand-in for YouTube's player: which quality is asked for, and when it is left alone.
const fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.join(__dirname, '..', 'sharp.js'), 'utf8');
let failed = 0;
const check = (name, got, want) => { const ok = JSON.stringify(got) === JSON.stringify(want); if (!ok) failed++; console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : `${JSON.stringify(got)}, not ${JSON.stringify(want)}`); };
const ALL = ['hd2160', 'hd1440', 'hd1080', 'hd720', 'large', 'medium', 'small', 'tiny', 'auto'];

function page({ tall = 1080, ratio = 1, speed = '20000 Kbps', has = ALL, now = 480, own = null, ad = false } = {}) {
  const asked = [], ears = {}, timers = [];
  const video = { tagName: 'VIDEO', paused: false, readyState: 4, videoHeight: now };
  const player = {
    clientHeight: tall, querySelector: () => video, classList: { contains: c => ad && c === 'ad-showing' }, id: 'a',
    setPlaybackQualityRange: a => asked.push(a), getAvailableQualityLevels: () => has,
    getStatsForNerds: () => ({ bandwidth_kbps: speed }), getVideoData() { return { video_id: this.id }; },
  };
  let tick;
  vm.runInNewContext(source, {
    document: { hidden: false, querySelector: () => player, addEventListener: (n, f) => ears[n] = f },
    localStorage: { getItem: () => own }, devicePixelRatio: ratio, parseInt,
    setInterval: f => { tick = f; }, setTimeout: f => timers.push(f), clearTimeout: n => { if (n) timers[n - 1] = null; },
  });
  return { asked, video, player, tick, tell: n => ears[n]({ target: video }), later: () => timers.splice(0).forEach(f => f && f()) };
}
const asks = o => { const p = page(o); p.tick(); p.tick(); return p.asked; };

check('full screen gets 1080p, once', asks(), ['hd1080']);
check('a small player keeps what it has', asks({ tall: 412 }), []);
check('a small player on a sharp screen gets 720p', asks({ tall: 412, ratio: 2 }), ['hd720']);
check('a slow line is not overloaded', asks({ speed: '2000 Kbps' }), []);
check('a middling line gets 720p', asks({ speed: '5000 Kbps' }), ['hd720']);
check('an unknown speed changes nothing', asks({ speed: '' }), []);
check('no more than the film has', asks({ has: ['large', 'medium', 'auto'] }), []);
check('4K screens get 1080p', asks({ tall: 2160 }), ['hd1080']);
check('a choice made on YouTube stays', asks({ own: '{"data":"x"}' }), []);
check('films that are sharp already are left alone', asks({ now: 1080 }), []);
check('advertisements are left alone', asks({ ad: true }), []);

let p = page({ tall: 720 });
p.tick(); p.player.clientHeight = 1080; p.tell('fullscreenchange'); p.later();
check('going to full screen asks for more', p.asked, ['hd720', 'hd1080']);

p = page();
p.tick(); p.video.videoHeight = 1080; p.player.clientHeight = 403; p.tell('fullscreenchange'); p.later(); p.tick();
check('back in a small window the choice is YouTube\'s again', p.asked, ['hd1080', 'auto']);
p.player.clientHeight = 1080; p.video.videoHeight = 480; p.tick();
check('and full screen gets 1080p once more', p.asked, ['hd1080', 'auto', 'hd1080']);
p = page();
p.tick(); p.video.videoHeight = 1080; p.player.clientHeight = 800; p.tick(); p.tick();
check('a somewhat smaller player gets 720p', p.asked, ['hd1080', 'hd720']);

p = page();
p.tick(); p.video.readyState = 2; p.tell('waiting'); p.later(); p.video.readyState = 4; p.tick();
check('a film that stalls goes back to YouTube\'s choice', p.asked, ['hd1080', 'auto']);
p.player.id = 'b'; p.tick();
check('the next film is tried again', p.asked, ['hd1080', 'auto', 'hd1080']);

p = page();
p.tick(); p.tell('waiting'); p.tell('playing'); p.later();
check('a short wait changes nothing', p.asked, ['hd1080']);
process.exit(failed ? 1 : 0);
