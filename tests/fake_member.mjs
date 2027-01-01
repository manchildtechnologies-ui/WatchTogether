// A scripted member for trying the server and the page: node fake_member.mjs <action> [args]
const base = process.env.WT_URL || 'http://127.0.0.1:41780';
const call = async (path, body) => { const r = await fetch(base + path, body ? { method: 'POST', body: JSON.stringify(body) } : {}); return [r.status, await r.json().catch(() => null)]; };
const [, , action, ...args] = process.argv;
const ok = (name, good, extra = '') => { console.log(good ? 'ok  ' : 'FAIL', name, extra); if (!good) process.exitCode = 1; };
if (action === 'check') {
  ok('page', (await (await fetch(base + '/')).text()).includes('Watch Together'));
  ok('wrong key refused', (await call('/api/join', { key: 'AAAA', name: 'x' }))[0] === 403);
  ok('no token refused', (await call('/api/state?t=abc'))[0] === 401);
  const [s, j] = await call('/api/join', { key: '7k2m', name: 'Tester', kind: 'web' });
  ok('join', s === 200 && j.token.length === 32 && !j.state.members[0].token);
  const t = '?t=' + j.token;
  ok('guest is not host', j.state.members.find(m => m.id === j.state.you).host === false);
  const began = performance.now();
  const waiting = call('/api/state' + t + '&since=' + j.state.seq);
  setTimeout(() => call('/api/cmd' + t, { type: 'chat', text: 'héllo <b>' }), 500);
  const [, st] = await waiting; const took = performance.now() - began;
  ok('long poll wakes at once', took > 480 && took < 700, Math.round(took) + ' ms');
  ok('chat', st.chat.at(-1).text === 'héllo <b>' && st.chat.at(-1).from === 'Tester');
  const [ss, found] = await call('/api/search' + t + '&q=' + encodeURIComponent('big buck bunny'));
  ok('search', ss === 200 && found.results.length > 5, JSON.stringify(found?.results?.[0] ?? found));
  ok('bad command', (await call('/api/cmd' + t, { type: 'load', id: 'x' }))[0] === 409);
  ok('oversized refused', (await call('/api/cmd' + t, { type: 'chat', text: 'x'.repeat(60000) }).catch(() => [413]))[0] === 413);
  ok('leave', (await call('/api/leave' + t, {}))[0] === 200 && (await call('/api/state' + t))[0] === 401);
} else if (action === 'run') {
  // Joins, then runs "ms:json" steps while answering "ready"; prints what the room did.
  const [, j] = await call('/api/join', { key: '7K2M', name: 'PS5 Friend', kind: 'ps5' });
  const t = '?t=' + j.token; let s = j.state, ready = 0, stop = false;
  for (const a of args) { const i = a.indexOf(':'); setTimeout(() => call('/api/cmd' + t, JSON.parse(a.slice(i + 1))).then(r => console.log('sent', a.slice(i + 1), r[0])), +a.slice(0, i)); }
  setTimeout(() => { stop = true; }, +(process.env.WT_FOR || 20000));
  while (!stop) {
    if (s.load && ready !== s.load) { ready = s.load; await call('/api/cmd' + t, { type: 'ready', load: s.load, duration: 0 }); }
    [, s] = await call('/api/state' + t + '&since=' + s.seq);
    if (s) console.log(s.seq, s.phase, 'pos', s.pos, 'dur', s.duration, s.members.map(m => m.name + (m.ready ? '*' : '')).join(','));
  }
  await call('/api/leave' + t, {});
}
