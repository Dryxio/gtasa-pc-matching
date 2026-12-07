// The launcher's page. It draws and asks; what is done is done by the program (../src/main.rs), which answers in
// the core's words: `say` puts them in the player's language. Everything that comes from the directory is somebody
// else's text: it goes through `esc` before it is put in the page, always.

const { invoke } = window.__TAURI__.core;
const { listen } = window.__TAURI__.event;
const $ = id => document.getElementById(id);
const esc = text => String(text ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

const S = {
  st: null,            // what the program says of this machine (state)
  games: null,         // the catalogue, or null while it isn't known
  down: false,         // the directory can't be reached
  view: 'home', genre: 'all', q: '',
  join: null,          // { id, step } while a game is being joined
  update: null,        // { what, done, total } while something is downloaded
  launcherOut: null,   // the launcher's package that is out
  busy: false,
};

const IC = {
  home: '<path d="M3 11l9-8 9 8v9a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z"/>',
  favourites: '<path d="M12 21s-7-4.6-9.3-9A5.2 5.2 0 0 1 12 6.6 5.2 5.2 0 0 1 21.3 12C19 16.4 12 21 12 21z"/>',
  create: '<path d="M14.7 6.3a4 4 0 0 0-5.4 5.4L3 18v3h3l6.3-6.3a4 4 0 0 0 5.4-5.4l-2.6 2.6-2.4-.6-.6-2.4z"/>',
  settings: '<circle cx="12" cy="12" r="3"/><path d="M19 12a7 7 0 0 0-.1-1.3l2-1.5-2-3.4-2.3.9a7 7 0 0 0-2.2-1.3L14 3h-4l-.4 2.4a7 7 0 0 0-2.2 1.3l-2.3-.9-2 3.4 2 1.5a7 7 0 0 0 0 2.6l-2 1.5 2 3.4 2.3-.9a7 7 0 0 0 2.2 1.3L10 21h4l.4-2.4a7 7 0 0 0 2.2-1.3l2.3.9 2-3.4-2-1.5c.1-.4.1-.9.1-1.3z"/>',
  search: '<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3"/>',
  play: '<path d="M7 4v16l13-8z" fill="currentColor" stroke="none"/>',
};
const svg = (k, s = 18) => `<svg viewBox="0 0 24 24" width="${s}" height="${s}" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">${IC[k]}</svg>`;

// A game with no picture of its own gets one drawn from its id: always the same, in its genre's colours.
const PAL = { race: ['#1b2a6b', '#ff5f6d', '#ffc371'], chase: ['#2b0a3d', '#c2185b', '#ff8a1f'], roleplay: ['#0b3d4a', '#1f8a70', '#f9d56e'], combat: ['#1a1a2e', '#7a1f1f', '#e94560'], fun: ['#3a1c71', '#d76d77', '#ffaf7b'], freeroam: ['#0f2027', '#2c5364', '#8fd3f4'] };
let uid = 0;
function drawn(game) {
  let s = 0;
  for (const ch of String(game.id)) s = (s * 31 + ch.charCodeAt(0)) >>> 0;
  const r = () => (s = (s * 1664525 + 1013904223) >>> 0) / 4294967296;
  const [a, b, c] = PAL[game.genre] || PAL.freeroam;
  const id = 'g' + (uid++);
  const sx = 80 + r() * 480, sy = 90 + r() * 70;
  let hills = 'M0 230';
  for (let x = 0; x <= 640; x += 64) hills += ` L${x} ${190 + r() * 50}`;
  hills += ' L640 360 L0 360Z';
  let sky = '';
  for (let x = 0; x < 640;) {
    const w = 22 + r() * 46, h = 30 + r() * 110;
    sky += `<rect x="${x}" y="${250 - h}" width="${w}" height="${h}" fill="#0a0b10" opacity=".82"/>`;
    for (let k = 0; k < 3; k++) sky += `<rect x="${x + 4 + r() * (w - 10)}" y="${252 - h + 6 + r() * (h - 14)}" width="3" height="4" fill="${c}" opacity=".8"/>`;
    x += w + 2 + r() * 10;
  }
  return `<svg viewBox="0 0 640 360" preserveAspectRatio="xMidYMid slice" aria-hidden="true"><defs><linearGradient id="${id}" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="${a}"/><stop offset=".62" stop-color="${b}"/><stop offset="1" stop-color="${c}"/></linearGradient></defs><rect width="640" height="360" fill="url(#${id})"/><circle cx="${sx}" cy="${sy}" r="${38 + r() * 22}" fill="${c}" opacity=".9"/><path d="${hills}" fill="#0a0b10" opacity=".45"/>${game.genre === 'freeroam' ? '' : sky}<path d="M0 250h640v110H0z" fill="#0a0b10"/><path d="M250 250h140l170 110H80z" fill="#191b22"/><path d="M318 256h4l8 104h-20z" fill="${c}" opacity=".75"/></svg>`;
}
const picture = game => game.picture
  ? `<img src="${esc(S.st.directory.replace(/\/$/, '') + game.picture)}" alt="" draggable="false">`
  : drawn(game);
const genre = game => esc(L.genre[game.genre] || game.genre);
const byId = id => (S.games || []).find(game => game.id === id);
const mine = id => S.st.mine.includes(id);

function say(error) {
  const text = String(error?.message ?? error ?? '');
  if (L.why[text]) return L.why[text];
  if (text.startsWith('not data: ')) return L.notData(text.slice(10));
  if (text.startsWith('disk')) return L.disk;
  if (text.startsWith('refused: ')) return L.refused(text.slice(9));
  if (text.startsWith('http ')) return L.noRelease;
  return L.failed;
}
let toastTimer;
function toast(text) {
  const t = $('toast');
  t.textContent = text;
  t.style.display = 'block';
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.style.display = 'none'; }, 3200);
}

// ---------------------------------------------------------------------------------------------- pages

const tile = game => `<div class="tile" data-game="${esc(game.id)}"><div class="thumb">${picture(game)}<span class="b">${genre(game)}</span><span class="n">${esc(game.title)}</span></div>
  <div class="t">${esc(game.title)}</div><div class="m">${game.listed === false ? esc(L.pending) : `<span class="dot ${game.parties ? '' : 'off'}"></span>${esc(L.players(game.players))}`} · ${esc(game.author)}</div></div>`;

const topBar = () => `<div class="top"><div class="search">${svg('search')}<input id="q" placeholder="${esc(L.search)}" value="${esc(S.q)}" spellcheck="false"></div></div>`;

function home() {
  if (S.games === null) return topBar() + (S.down ? `<div class="empty"><b>${esc(L.unreachable)}</b><br>${esc(L.unreachableBody)}<br><br><button class="ghost" data-act="reload">${esc(L.retry)}</button></div>` : '');
  const listed = S.games.filter(game => game.listed !== false);
  if (!listed.length) return topBar() + `<div class="empty"><b>${esc(L.empty)}</b><br>${esc(L.emptyBody)}<br><br><button class="ghost" data-view="create">${esc(L.publish)}</button></div>`;
  const genres = [...new Set(listed.map(game => game.genre))];
  const q = S.q.trim().toLowerCase();
  const found = listed.filter(game => (S.genre === 'all' || game.genre === S.genre) && (!q || (game.title + ' ' + game.author + ' ' + game.tags.join(' ')).toLowerCase().includes(q)));
  let h = topBar() + `<div class="chips">${['all', ...genres].map(k => `<button class="pill ${S.genre === k ? 'on' : ''}" data-genre="${esc(k)}">${k === 'all' ? esc(L.all) : esc(L.genre[k] || k)}</button>`).join('')}</div>`;
  if (q || S.genre !== 'all') {
    return h + `<h2>${esc(L.results(found.length))}</h2>` + (found.length ? `<div class="grid">${found.map(tile).join('')}</div>` : `<p class="mut">${esc(L.nothing)}</p>`);
  }
  const first = listed[0];
  h += `<div class="hero" data-game="${esc(first.id)}">${picture(first)}<div class="ov"><span class="tag">${esc(L.featured)}</span><h1>${esc(first.title)}</h1><div style="max-width:440px;color:#d5d8df">${esc(first.tagline)}</div>
    <div style="display:flex;gap:12px;margin-top:8px;align-items:center"><button class="play" data-play="${esc(first.id)}">${svg('play', 16)}${esc(L.play)}</button><span class="mut"><span class="dot ${first.parties ? '' : 'off'}"></span>${esc(first.parties ? L.playersNow(first.players) : L.noParty)}</span></div></div></div>`;
  const recent = S.st.recent.map(byId).filter(game => game && game.listed !== false);
  if (recent.length) h += `<h2>${esc(L.resume)}</h2><div class="row">${recent.map(tile).join('')}</div>`;
  return h + `<h2>${esc(L.popular)}</h2><div class="grid">${listed.map(tile).join('')}</div>`;
}

function gamePage(id) {
  const game = byId(id);
  if (!game) return `<div class="top"><button class="back" data-view="home">← ${esc(L.back)}</button></div><div class="empty">${esc(L.why.gone)}</div>`;
  const fav = S.st.favourites.includes(id);
  return `<div class="top"><button class="back" data-view="home">← ${esc(L.back)}</button></div>
  <div class="gp"><div>
    <div class="shot">${picture(game)}</div>
    <h2>${esc(L.about)}</h2><p class="sel" style="color:#c9cdd6;max-width:680px;margin:0;white-space:pre-wrap">${esc(game.description || game.tagline)}</p>
    <div class="chips" style="margin-top:14px">${game.tags.map(tag => `<span class="pill">${esc(tag)}</span>`).join('')}</div>
  </div><div>
    <div class="box"><span class="tag">${genre(game)}</span><h1 style="font-size:28px;margin:4px 0 2px">${esc(game.title)}</h1>
      <div class="mut">${esc(L.by)} <b style="color:var(--txt)">${esc(game.author)}</b></div>
      <div style="color:#c9cdd6;margin-top:10px">${esc(game.tagline)}</div>
      <button class="play" data-play="${esc(id)}" style="width:100%;margin:18px 0 10px;padding:15px">${svg('play', 17)}${esc(L.play)}</button>
      <div style="display:flex;gap:8px"><button class="ghost" style="flex:1" data-fav="${esc(id)}">${esc(fav ? L.removeFavourite : L.addFavourite)}</button><button class="ghost" data-share="${esc(id)}">${esc(L.share)}</button></div>
      <div style="margin-top:14px">
        <div class="kv"><span class="mut">${esc(L.playersLabel)}</span><span><span class="dot ${game.parties ? '' : 'off'}"></span>${esc(game.parties ? `${game.players} · ${L.parties(game.parties)}` : L.noParty)}</span></div>
        <div class="kv"><span class="mut">${esc(L.updated)}</span><span>${esc(new Date(game.updated * 1000).toLocaleDateString())}</span></div>
        ${game.listed === false ? `<div class="kv"><span class="mut">${esc(L.yours)}</span><span>${esc(L.pending)}</span></div>` : ''}
      </div>
    </div>
    ${mine(id) ? `<div class="box" style="margin-top:14px"><b>${esc(L.yours)}</b><div style="display:flex;gap:8px;margin-top:10px;flex-wrap:wrap"><button class="ghost" data-edit="${esc(id)}">${esc(L.edit)}</button><button class="ghost" data-picture="${esc(id)}">${esc(L.picture)}</button><button class="ghost" data-host="${esc(id)}">${esc(L.host)}</button></div></div>` : ''}
  </div></div>`;
}

function favourites() {
  const list = S.st.favourites.map(byId).filter(Boolean);
  return `<div class="top"><h1 style="font-size:24px">${esc(L.favourites)}</h1></div>` + (list.length ? `<div class="grid">${list.map(tile).join('')}</div>` : `<div class="empty">${esc(L.noFavourite)}</div>`);
}

const form = (game = {}) => `
  <label>${esc(L.title)}</label><input id="fTitle" maxlength="32" value="${esc(game.title || '')}" spellcheck="false">
  <label>${esc(L.tagline)}</label><input id="fTagline" maxlength="80" value="${esc(game.tagline || '')}">
  <label>${esc(L.genreLabel)}</label><select id="fGenre">${Object.keys(L.genre).map(k => `<option value="${k}" ${game.genre === k ? 'selected' : ''}>${esc(L.genre[k])}</option>`).join('')}</select>
  <label>${esc(L.description)}</label><textarea id="fDescription" maxlength="2000">${esc(game.description || '')}</textarea>
  <label>${esc(L.tags)}</label><input id="fTags" value="${esc((game.tags || []).join(', '))}">
  <div class="err" id="fErr"></div>`;
function fields() {
  const title = $('fTitle').value.trim();
  if (title.length < 3) { $('fErr').textContent = L.titleRule; $('fTitle').focus(); return null; }
  if (!S.st.name) { $('fErr').textContent = L.authorRule; return null; }
  return {
    title, tagline: $('fTagline').value.trim(), description: $('fDescription').value.trim(), genre: $('fGenre').value,
    tags: $('fTags').value.split(',').map(tag => tag.trim().slice(0, 20)).filter(Boolean).slice(0, 5), author: S.st.name,
  };
}

function create() {
  const list = (S.games || []).filter(game => mine(game.id));
  return `<div class="top"><h1 style="font-size:24px">${esc(L.createTitle)}</h1></div>
  ${list.length ? `<div class="grid">${list.map(tile).join('')}</div>` : `<div class="empty">${esc(L.createNone)}</div>`}
  <h2>${esc(L.publish)}</h2>
  <div class="box" style="max-width:640px">${form()}<div class="end"><button class="play" data-act="publish">${esc(L.publishNow)}</button></div></div>`;
}

function settings() {
  const st = S.st;
  return `<div class="top"><h1 style="font-size:24px">${esc(L.settings)}</h1></div>
  <div class="box" style="max-width:680px">
    <div class="kv"><span>${esc(L.dataFolder)}<div class="small ${st.data_ok ? 'mut' : 'bad'} sel">${esc(st.data || '—')}</div></span><button class="ghost" data-act="data">${esc(L.change)}</button></div>
    <div class="kv"><span>${esc(L.yourName)}<div class="small mut">${esc(st.name || '—')}</div></span><button class="ghost" data-act="name">${esc(L.edit)}</button></div>
    <div class="kv"><span>${esc(L.windowed)}<div class="small mut">${esc(st.windowed ? L.windowedOn : L.windowedBody)}</div></span><button class="switch ${st.windowed ? 'on' : ''}" data-act="windowed" aria-label="${esc(L.windowed)}"></button></div>
    <div class="kv"><span>${esc(L.version)}<div class="small mut">${esc(L.launcher)} ${esc(st.launcher)} · ${esc(L.game)} ${esc(st.game ? st.game.version : L.notInstalled)}</div></span><button class="ghost" data-act="check">${esc(L.check)}</button></div>
    <div class="kv"><span>${esc(L.catalogue)}<div class="small mut sel">${esc(st.directory)}</div></span></div>
  </div>`;
}

function render() {
  const items = [['home', L.home], ['favourites', L.favourites], ['create', L.create], ['settings', L.settings]];
  $('nav').innerHTML = items.map(([k, l]) => `<button class="nav ${S.view === k ? 'on' : ''}" data-view="${k}">${svg(k)}<span>${esc(l)}</span></button>`).join('');
  $('me').innerHTML = S.st.name ? `<div class="av">${esc(S.st.name.slice(0, 2).toUpperCase())}</div><div><b>${esc(S.st.name)}</b></div>` : '';
  const main = $('main');
  const v = S.view;
  // what is being typed in a form isn't thrown away by a refresh of the counts
  if ((v === 'create' && document.activeElement?.closest?.('#main .box')) && S.rendered === v) { dock(); return; }
  const scroll = main.scrollTop;
  main.innerHTML = v === 'home' ? home() : v === 'favourites' ? favourites() : v === 'create' ? create() : v === 'settings' ? settings() : gamePage(v.slice(5));
  if (S.rendered === v) main.scrollTop = scroll;
  S.rendered = v;
  const q = $('q');
  if (q) q.oninput = () => {
    S.q = q.value;
    const at = q.selectionStart;
    S.rendered = null;
    render();
    const again = $('q');
    again.focus();
    again.setSelectionRange(at, at);
  };
  dock();
  banner();
}
function go(view) { S.view = view; S.rendered = null; render(); $('main').scrollTop = 0; }

function dock() {
  const d = $('dock');
  const playing = S.st.playing, joining = S.join;
  const id = joining ? joining.id : playing;
  const game = id && (byId(id) || { id, title: id, genre: 'freeroam' });
  if (!game) { d.style.display = 'none'; return; }
  d.style.display = 'flex';
  d.innerHTML = `<div class="thumb">${picture(game)}</div><div class="p"><b>${esc(joining ? game.title : L.playing(game.title))}</b><div class="small mut">${esc(joining ? joining.step : L.inWindow)}</div></div>
    ${joining ? '' : `<button class="ghost" data-act="stop">${esc(L.quit)}</button>`}`;
}

function banner() {
  const b = $('banner');
  const u = S.update;
  if (u) {
    const percent = Math.floor(u.done * 100 / Math.max(u.total, 1));
    const name = u.what === 'launcher' ? L.updatingLauncher : (S.st.game ? L.updating : L.installing);
    b.style.display = 'flex';
    b.innerHTML = `<div class="p"><b>${esc(name)}</b> <span class="mut">${percent} % · ${(u.total / 1048576).toFixed(0)} ${L.mb}</span><div class="bar" style="margin-top:8px"><i style="width:${percent}%"></i></div></div>`;
  } else if (S.launcherOut) {
    b.style.display = 'flex';
    b.innerHTML = `<div class="p"><b>${esc(L.launcherOut(S.launcherOut.version))}</b></div><button class="play" style="padding:9px 18px;font-size:13px" data-act="launcher">${esc(L.updateRestart)}</button>`;
  } else b.style.display = 'none';
  // above the dock when both are there
  b.style.bottom = $('dock').style.display === 'flex' ? '96px' : '16px';
}

// ---------------------------------------------------------------------------------------------- what is done

async function refresh() {
  S.st = await invoke('state');
}
async function loadGames() {
  try {
    S.games = (await invoke('games')).games;
    S.down = false;
  } catch {
    S.down = true;
  }
  render();
}

// The game, installed or brought up to date; true when it is there to play.
async function gameReady(quiet) {
  let out;
  try {
    out = await invoke('check_updates');
  } catch (error) {
    if (!quiet || !S.st.game) toast(say(error));
    return !!S.st.game;
  }
  S.launcherOut = out.launcher;
  if (out.game) {
    S.update = { what: 'game', done: 0, total: out.game.size };
    banner();
    try {
      await invoke('install_game_update');
    } catch (error) {
      toast(say(error));
    }
    S.update = null;
    await refresh();
  } else if (!quiet && !out.launcher) toast(L.upToDate);
  render();
  return !!S.st.game;
}

async function play(id, again) {
  if (S.join || S.update) return;
  if (S.st.setup) { setup(); return; }
  S.join = { id, step: L.finding };
  dock();
  try {
    if (!S.st.game && !(await gameReady(true))) throw 'no game';
    S.join = { id, step: L.finding };
    dock();
    await invoke('play', { id });
    S.join = null;
    await refresh();
    render();
  } catch (error) {
    S.join = null;
    // the party speaks a newer protocol: the game is brought up to date, then joined, once
    if (String(error) === 'update' && !again) {
      toast(L.why.update);
      dock();
      if (await gameReady(true)) return play(id, true);
    } else toast(say(error));
    await refresh();
    render();
  }
}

function modal(html) { $('modalIn').innerHTML = html; $('modal').style.display = 'grid'; }
function closeModal() { $('modal').style.display = 'none'; }

// The first start: where the game's data is, then a name.
function setup(step) {
  const st = S.st;
  if (step === undefined) step = st.data_ok ? 1 : 0;
  const bars = `<div class="steps">${[0, 1].map(i => `<i class="${i <= step ? 'on' : ''}"></i>`).join('')}</div>`;
  if (step === 0) {
    modal(`<h1 style="font-size:22px">${esc(L.welcome)}</h1>${bars}<p class="mut">${esc(L.dataExplain)}</p>
      ${st.found ? `<div class="box" style="margin-bottom:12px"><div class="small mut">${esc(L.dataFound)}</div><div class="sel" style="margin:4px 0 12px;word-break:break-all">${esc(st.found)}</div><button class="play" style="padding:9px 18px;font-size:13px" data-usedata="${esc(st.found)}">${esc(L.useIt)}</button></div>` : ''}
      <button class="ghost" data-act="choosedata">${esc(L.choose)}</button><div class="err" id="sErr"></div>`);
  } else {
    modal(`<h1 style="font-size:22px">${esc(L.yourName)}</h1>${bars}<p class="mut">${esc(L.nameExplain)}</p>
      <input id="sName" maxlength="20" value="${esc(st.name)}" spellcheck="false" autocomplete="off"><div class="err" id="sErr"></div>
      <div class="end">${st.setup ? '' : `<button class="ghost" data-act="close">${esc(L.cancel)}</button>`}<button class="play" style="padding:10px 22px" data-act="savename">${esc(st.setup ? L.enter : L.save)}</button></div>`);
    setTimeout(() => $('sName')?.focus(), 0);
  }
}
async function useData(folder) {
  try {
    await invoke('set_data', { folder });
    const first = S.st.setup;
    await refresh();
    if (first && S.st.setup) setup(1); else { closeModal(); render(); }
  } catch (error) {
    $('sErr').textContent = say(error);
  }
}

async function host(id) {
  try {
    const key = await invoke('game_key', { id });
    const line = `SAO_DIRECTORY=${key.directory} SAO_GAME=${key.id} SAO_GAME_KEY=${key.key} SAO_GAMEMODE=main.ts sao-server 0.0.0.0:7777`;
    modal(`<h1 style="font-size:22px">${esc(L.host)}</h1><p class="mut">${esc(L.hostExplain)}</p><div class="code sel" id="hostLine">${esc(line)}</div><p class="small mut">${esc(L.hostDoc)}</p>
      <div class="end"><button class="ghost danger" data-remove="${esc(id)}">${esc(L.remove)}</button><span style="flex:1"></span><button class="ghost" data-act="copyhost">${esc(L.copy)}</button><button class="play" style="padding:10px 22px" data-act="close">${esc(L.close)}</button></div>`);
  } catch (error) { toast(say(error)); }
}

async function copy(text) {
  try { await navigator.clipboard.writeText(text); toast(L.copied); } catch { toast(text); }
}

const ACT = {
  reload: loadGames,
  close: closeModal,
  stop: async () => { await invoke('stop'); await refresh(); render(); },
  data: () => setup(0),
  name: () => setup(1),
  choosedata: async () => { const folder = await invoke('pick_data'); if (folder) await useData(folder); },
  savename: async () => {
    try {
      await invoke('set_name', { name: $('sName').value });
      const first = S.st.setup;
      await refresh();
      closeModal();
      render();
      if (first && !S.st.setup) { await gameReady(true); openLink(); }
    } catch (error) { $('sErr').textContent = say(error); }
  },
  windowed: async () => { await invoke('set_windowed', { windowed: !S.st.windowed }); await refresh(); S.rendered = null; render(); },
  check: async () => { toast(L.checking); await gameReady(false); },
  launcher: async () => {
    S.update = { what: 'launcher', done: 0, total: S.launcherOut.size };
    banner();
    try { await invoke('install_launcher_update'); } catch (error) { S.update = null; toast(say(error)); banner(); }
  },
  publish: async () => {
    const given = fields();
    if (!given) return;
    try {
      const made = await invoke('create_game', { fields: given });
      await refresh();
      await loadGames();
      toast(made.listed ? L.published : L.publishedPending);
      go('game:' + made.id);
      host(made.id);
    } catch (error) { $('fErr').textContent = say(error); }
  },
  copyhost: () => copy($('hostLine').textContent),
};

document.addEventListener('click', async event => {
  const hit = selector => event.target.closest(selector);
  let el;
  if (S.busy) return;
  S.busy = true;
  try {
    if ((el = hit('[data-play]'))) { event.stopPropagation(); await play(el.dataset.play); }
    else if ((el = hit('[data-act]'))) await ACT[el.dataset.act]?.();
    else if ((el = hit('[data-usedata]'))) await useData(el.dataset.usedata);
    else if ((el = hit('[data-fav]'))) { const id = el.dataset.fav; await invoke('set_favourite', { id, on: !S.st.favourites.includes(id) }); await refresh(); S.rendered = null; render(); }
    else if ((el = hit('[data-share]'))) await copy('sao://jeu/' + el.dataset.share);
    else if ((el = hit('[data-host]'))) await host(el.dataset.host);
    else if ((el = hit('[data-picture]'))) { try { if (await invoke('pick_picture', { id: el.dataset.picture })) { toast(L.pictureSent); await loadGames(); S.rendered = null; render(); } } catch (error) { toast(say(error)); } }
    else if ((el = hit('[data-edit]'))) { const game = byId(el.dataset.edit); modal(`<h1 style="font-size:22px">${esc(L.edit)}</h1>${form(game)}<div class="end"><button class="ghost" data-act="close">${esc(L.cancel)}</button><button class="play" style="padding:10px 22px" data-saveedit="${esc(game.id)}">${esc(L.save)}</button></div>`); }
    else if ((el = hit('[data-saveedit]'))) { const given = fields(); if (given) { try { await invoke('update_game', { id: el.dataset.saveedit, fields: given }); closeModal(); toast(L.saved); await loadGames(); S.rendered = null; render(); } catch (error) { $('fErr').textContent = say(error); } } }
    else if ((el = hit('[data-remove]'))) { const id = el.dataset.remove; if (el.dataset.sure) { try { await invoke('delete_game', { id }); closeModal(); await refresh(); await loadGames(); toast(L.removed); go('create'); } catch (error) { toast(say(error)); } } else { el.dataset.sure = '1'; el.textContent = L.removeAsk(byId(id)?.title || id); } }
    else if ((el = hit('[data-game]'))) go('game:' + el.dataset.game);
    else if ((el = hit('[data-view]'))) go(el.dataset.view);
    else if ((el = hit('[data-genre]'))) { S.genre = el.dataset.genre; S.rendered = null; render(); }
  } finally { S.busy = false; }
});
document.addEventListener('input', event => {
  if (event.target.id === 'fTitle') $('fErr').textContent = '';
  if (event.target.id === 'sName') $('sErr').textContent = '';
});
document.addEventListener('keydown', event => {
  if (event.key === 'Enter' && event.target.id === 'sName') ACT.savename();
  if (event.key === 'Escape' && !S.st?.setup) closeModal();
});

// A link somebody clicked (sao://jeu/<id>): its game's page.
async function openLink() {
  const id = await invoke('take_link');
  if (!id || S.st.setup) return;
  await loadGames();
  go('game:' + id);
}

(async function start() {
  await refresh();
  listen('progress', event => { S.update = event.payload; banner(); });
  listen('playing', async () => { await refresh(); render(); });
  listen('link', openLink);
  render();
  await loadGames();
  if (S.st.setup) setup(); else { await gameReady(true); await openLink(); }
  setInterval(() => { if (!document.hidden && !S.busy && !S.join) loadGames(); }, 15000);
})();
