// Runs the page's own script against pretend YouTube players and counts how often the video stops.
// node tests/test_web_sync.mjs [page.html]
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
const page = readFileSync(process.argv[2] || 'assets/web/index.html', 'utf8');
const script = page.slice(page.indexOf('<script>') + 8, page.lastIndexOf('</script>'));
const S = { UNSTARTED: -1, ENDED: 0, PLAYING: 1, PAUSED: 2, BUFFERING: 3, CUED: 5 };

function run(kind, scene) {
  let now = 1000;
  const els = {};
  const element = () => ({ hidden: false, value: '', textContent: '', children: [], style: { setProperty() {} }, classList: { add() {} }, getAttribute: () => null, load() {}, pause() {}, dataset: {}, append() {}, replaceChildren() {}, setAttribute() {}, addEventListener() {}, querySelector: () => element(), focus() {} });
  const player = {
    state: S.UNSTARTED, place: 0, rate: 1, waitUntil: 0, told: 0, toldAt: 0, muted: false, wants: false, stops: 0, silent: 0,
    getPlayerState() { return this.state; }, getCurrentTime() { return this.told / 1000; }, getDuration: () => 600, getVideoData: () => ({ title: 'x' }),
    getPlaybackRate() { return this.rate; }, setVolume() {}, stopVideo() {},
    hold(ms) { if (this.state === S.PLAYING) this.stops++; this.state = S.BUFFERING; this.waitUntil = Math.max(this.waitUntil, now + ms); },
    setPlaybackRate(r) { if (r === this.rate) return; this.rate = r; if (kind.speed) this.hold(kind.speed); },
    seekTo(sec) { this.place = this.told = sec * 1000; if (this.wants) this.hold(kind.seek); },
    loadVideoById(id, sec) { this.place = this.told = sec * 1000; this.wants = true; this.hold(1500); },
    playVideo() { if (kind.strict && !this.muted && !this.tapped) return; if (!this.wants) { this.wants = true; this.hold(kind.play); } },
    pauseVideo() { this.wants = false; this.state = S.PAUSED; },
    mute() { this.muted = true; },
    unMute() { if (this.muted && kind.strict && !this.tapped) { this.stops++; this.pauseVideo(); } this.muted = false; },
    step(ms) {
      if (this.muted) this.silent += ms;
      if (this.state === S.BUFFERING && now >= this.waitUntil && this.wants) this.state = S.PLAYING;
      if (this.state === S.PLAYING) this.place += ms * this.rate * (kind.drift || 1);
      if (now - this.toldAt >= kind.report) { this.told = this.place; this.toldAt = now; }
    }
  };
  const box = {
    document: { getElementById: id => els[id] ||= element(), createElement: element, head: element() }, navigator: { userAgent: kind.agent, maxTouchPoints: 5, sendBeacon() {} },
    performance: { now: () => now }, location: { hash: '#ABCD', origin: '', pathname: '/', reload() {} }, history: { replaceState() {} }, localStorage: { getItem: () => '', setItem() {} },
    addEventListener() {}, setInterval() {}, setTimeout: () => 0, clearTimeout() {}, AbortSignal, YT: { PlayerState: S }, fetch: async () => ({ ok: true, json: async () => ({}) }), console
  };
  vm.createContext(box);
  vm.runInContext(script + ';globalThis.T = { state(s) { state = s; }, start(p) { tube = p; ytReady = true; sync(); }, sync, get target() { return position(); } };', box);
  const base = { seq: 1, load: 1, phase: 'loading', pos: 0, at: 0, duration: 600000, video: { id: 'x', title: 'x' }, members: [], queue: [], chat: [] };
  let room = { ...base };
  const set = change => { room = { ...room, ...change }; box.T.state(room); };
  set({}); box.T.start(player);
  let stopsAtTen = 0, worst = 0, apart = 0, n = 0;
  for (let i = 0; i < 180000 / 50; i++) {
    now += 50; player.step(50);
    const t = i * 50;
    if (t === 4000) set({ phase: 'playing', pos: 0, at: now });
    scene?.(t, set, now, player, els);
    if (t % 250 === 0) box.T.sync();
    if (t === 15000) stopsAtTen = player.stops;
    if (t > 150000 && player.state === S.PLAYING) { const d = Math.abs(box.T.target - player.place); worst = Math.max(worst, d); apart += d; n++; }
  }
  return { stops: player.stops - stopsAtTen, apart: Math.round(apart / n), worst: Math.round(worst), silent: player.silent, state: player.state, sound: els.sound && !els.sound.hidden };
}
const phone = 'Mozilla/5.0 (iPhone; CPU iPhone OS 26_1 like Mac OS X) Safari', pc = 'Mozilla/5.0 (Windows NT 10.0) Chrome';
const iphone = { agent: phone, speed: 500, seek: 900, play: 300, report: 500 };
let bad = 0;
const check = (name, r, good) => { bad += !good; console.log(good ? 'ok  ' : 'FAIL', name.padEnd(46), JSON.stringify(r)); };
let r = run(iphone); check('iPhone, stops after the first 15 s', r, r.stops <= 1 && r.apart < 700);
r = run({ ...iphone, seek: 2600, report: 1000 }); check('iPhone, slow internet', r, r.stops <= 3 && r.apart < 900);
r = run({ ...iphone, drift: 0.999 }); check('iPhone, clock a little slow', r, r.stops <= 2 && r.apart < 800);
r = run({ ...iphone, strict: true }); check('iPhone, no sound without a tap', r, r.stops <= 1 && r.state === S.PLAYING && r.sound);
r = run({ ...iphone, strict: true }, (t, set, now, p, els) => { if (t === 30000) { p.tapped = true; els.sound.onclick(); } }); check('iPhone, sound button tapped', r, r.stops <= 1 && r.state === S.PLAYING && !r.sound && r.silent < 32000);
r = run(iphone, (t, set, now) => { if (t === 60000) set({ pos: 300000, at: now }); }); check('iPhone, host skips ahead', r, r.stops <= 3 && r.apart < 700);
r = run(iphone, (t, set, now) => { if (t === 60000) set({ phase: 'paused', pos: 56000, at: now }); if (t === 80000) set({ phase: 'playing', pos: 56000, at: now }); }); check('iPhone, pause and play', r, r.stops <= 3 && r.apart < 700);
r = run({ agent: pc, speed: 0, seek: 300, play: 100, report: 250 }); check('computer', r, r.stops <= 1 && r.apart < 260);
r = run({ agent: pc, speed: 0, seek: 300, play: 100, report: 250, drift: 0.999 }); check('computer, clock a little slow', r, r.stops <= 1 && r.apart < 300);
r = run({ agent: 'Mozilla/5.0 (Linux; Android 16) Chrome', speed: 500, seek: 700, play: 300, report: 250 }); check('phone that stops at speed changes', r, r.stops <= 6 && r.apart < 700);
process.exitCode = bad ? 1 : 0;
