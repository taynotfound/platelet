// ads.js in a stand-in for YouTube: what is cut out of its answers, what its probe hears, and the notice.
const fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.join(__dirname, '..', 'ads.js'), 'utf8');
let failed = 0;
const check = (name, ok, got) => { if (!ok) failed++; console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : JSON.stringify(got)); };

const ears = {}, later = [], shown = new Set();
class Event { constructor(type) { this.type = type; } stopImmediatePropagation() { this.stopped = true; } }
const element = (name, more) => ({ localName: name, heard: [], dispatchEvent(e) { this.heard.push(e.type); }, remove() { shown.delete(this); }, ...more });
const document = {
  querySelector: q => [...shown].find(e => e.localName === q) || null,
  querySelectorAll: q => [...shown].filter(e => e.localName === q),
};
// Made inside, so that JSON and Response are the page's own.
const box = vm.createContext({ document, Event, addEventListener: (t, f) => (ears[t] ||= []).push(f), setTimeout: (f, ms, ...a) => later.push(() => f(...a)) });
vm.runInContext('var window = globalThis; class Response { json() { return Promise.resolve({ playerAds: [1], ok: 1 }); } }; globalThis.Response = Response;', box);
vm.runInContext(source, box);
const happen = (type, target) => { const e = new Event(type); e.target = target; for (const f of ears[type] || []) f(e); if (!e.stopped) target.heard?.push(type); return e; };

(async () => {
  const got = vm.runInContext(`JSON.parse('{"playerResponse":{"adPlacements":[1],"videoDetails":{},"auxiliaryUi":{"messageRenderers":{"bkaEnforcementMessageViewModel":{},"other":{}}}}}')`, box).playerResponse;
  check('ads are cut out', !('adPlacements' in got) && 'videoDetails' in got, got);
  check('and the notice, but no other message', Object.keys(got.auxiliaryUi.messageRenderers).join() === 'other', got.auxiliaryUi);
  const answer = await vm.runInContext('new Response().json()', box);
  check('also from answers that are fetched', !answer.playerAds && answer.ok === 1, answer);

  const probe = element('script', { src: 'https://static.doubleclick.net/instream/ad_status.js' });
  happen('error', probe);
  check('a blocked probe counts as loaded', probe.heard.join() === 'load' && vm.runInContext('google_ad_status', box) === 1, probe.heard);
  const other = element('script', { src: 'https://www.youtube.com/s/player/base.js' });
  happen('error', other);
  check('other scripts may fail', other.heard.join() === 'error', other.heard);

  let plays = 0;
  const film = element('video', { play() { plays++; return Promise.resolve(); } });
  happen('pause', film);
  later.splice(0).forEach(f => f());
  check('a video that is stopped stays so', plays === 0, plays);
  const dialog = element('tp-yt-paper-dialog'), notice = element('ytd-enforcement-message-view-model', { closest: () => dialog }), veil = element('tp-yt-iron-overlay-backdrop');
  dialog.remove = () => { shown.delete(dialog); shown.delete(notice); };
  happen('pause', film);
  [dialog, notice, veil].forEach(e => shown.add(e));
  later.splice(0).forEach(f => f());
  check('the notice goes, and the video goes on', plays === 1 && shown.size === 0, [plays, shown.size]);
  // Asked for without ads
  const ask = o => JSON.parse(vm.runInContext(`JSON.stringify(${JSON.stringify(o)})`, box));
  const wish = id => ({ videoId: id, playbackContext: { contentPlaybackContext: {} } }), context = { client: { clientName: 'WEB' } };
  check('a film is asked for without ads', ask({ context, ...wish('a') }).params === 'eAFgAQ');
  check('also together with what stands around it', ask({ context, playerRequest: wish('a') }).playerRequest.params === 'eAFgAQ');
  check('what has settings of its own keeps them', ask({ context, ...wish('a'), params: 'x' }).params === 'x');
  const text = '{"videoId":"a","context":{"client":{}}}';
  check('nothing else is changed', JSON.stringify(ask(JSON.parse(text))) === text && ask([1, null]).length === 2);

  const loads = [];
  let wrong = false;
  const player = { id: 'a', getVideoData() { return { video_id: this.id }; }, getCurrentTime: () => 7.9, loadVideoById: (id, at) => loads.push([id, at]), querySelector: () => wrong };
  const video = element('video', { closest: () => player });
  const heard = (id, ads) => vm.runInContext(`JSON.parse('${JSON.stringify({ videoDetails: { videoId: id }, streamingData: {}, adSlots: ads ? [1] : [] })}')`, box);
  heard('a', true); happen('play', video); happen('play', video);
  check('one that came with ads is asked for anew, once', JSON.stringify(loads) === '[["a",7]]', loads);
  heard('a', true); happen('play', video);
  check('and not again and again', loads.length === 1, loads);
  player.id = 'b'; heard('b', false); happen('play', video);
  check('one without ads just plays', loads.length === 1, loads);
  process.exit(failed ? 1 : 0);
})();
