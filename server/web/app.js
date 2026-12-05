// PSP2i server admin panel. Plain JS; all dynamic text goes in through
// textContent (player names and audit details are untrusted).
'use strict';

const $ = (id) => document.getElementById(id);
const RATES = [
  ['exp_rate', 'Experience'], ['drop_rate', 'Drop rate'], ['rare_drop_rate', 'Rare drop rate'],
  ['meseta_rate', 'Meseta'], ['type_points_rate', 'Type points'],
];
const RATE_NOT_IN_GAME = [];   // rates shown but not editable (none: all five reach the game)
let token = sessionStorage.getItem('psp2i_token') || '';
let user = sessionStorage.getItem('psp2i_user') || '';
let stream = null;
let last = null;
let dropTables = '';

// ---- helpers --------------------------------------------------------------
function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') e.className = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else e.setAttribute(k, v);
  }
  for (const k of kids) e.append(k instanceof Node ? k : document.createTextNode(k == null ? '' : String(k)));
  return e;
}
function toast(text, bad = false) {
  const t = $('toast');
  t.textContent = text;
  t.className = 'toast show' + (bad ? ' bad' : '');
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { t.className = 'toast' + (bad ? ' bad' : ''); }, 3500);
}
function dur(s) {
  const d = Math.floor(s / 86400), h = Math.floor(s / 3600) % 24, m = Math.floor(s / 60) % 60;
  return d ? `${d}d ${h}h` : h ? `${h}h ${m}m` : m ? `${m}m ${s % 60}s` : `${s}s`;
}
function when(t) { return t ? new Date(t * 1000).toLocaleString() : 'never'; }

async function api(method, path, body, raw = false) {
  const opt = { method, headers: { Authorization: 'Bearer ' + token } };
  if (body !== undefined) {
    opt.body = raw ? body : JSON.stringify(body);
    opt.headers['Content-Type'] = raw ? 'application/json' : 'application/json';
  }
  const r = await fetch('/api/v1/' + path, opt);
  if (r.status === 401 && path !== 'login') { signOut(); throw new Error('session expired: sign in again'); }
  const ct = r.headers.get('Content-Type') || '';
  const data = ct.includes('json') ? await r.json() : await r.text();
  if (!r.ok) throw new Error((data && data.message) || r.statusText);
  return data;
}
async function act(promise, quiet = false) {
  try {
    const r = await promise;
    if (!quiet && r && r.message) toast(r.message);
    return r;
  } catch (e) { toast(e.message, true); return null; }
}

// dialog: fields = [{id, label, type, value, placeholder}]
function ask(title, text, fields, okLabel = 'OK', danger = true) {
  return new Promise((resolve) => {
    const d = $('dlg');
    $('dlg-title').textContent = title;
    $('dlg-text').textContent = text || '';
    const box = $('dlg-fields');
    box.replaceChildren();
    for (const f of fields) {
      box.append(el('label', {}, f.label, el('input', { id: 'f-' + f.id, type: f.type || 'text', value: f.value ?? '', placeholder: f.placeholder || '' })));
    }
    const ok = $('dlg-ok');
    ok.textContent = okLabel;
    ok.className = danger ? 'danger' : 'primary';
    d.onclose = () => {
      if (d.returnValue !== 'ok') return resolve(null);
      const out = {};
      for (const f of fields) out[f.id] = $('f-' + f.id).value;
      resolve(out);
    };
    d.returnValue = '';
    d.showModal();
  });
}

// ---- sign-in ----------------------------------------------------------------
function signOut() {
  if (stream) { stream.close(); stream = null; }
  token = ''; user = '';
  sessionStorage.removeItem('psp2i_token'); sessionStorage.removeItem('psp2i_user');
  $('app').hidden = true; $('login').hidden = false;
}
$('login-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  $('login-error').textContent = '';
  try {
    const r = await api('POST', 'login', { username: $('login-user').value, password: $('login-pass').value });
    token = r.token; user = r.user;
    sessionStorage.setItem('psp2i_token', token); sessionStorage.setItem('psp2i_user', user);
    $('login-pass').value = '';
    start();
  } catch (err) { $('login-error').textContent = err.message; }
});
$('logout').addEventListener('click', async () => { await act(api('POST', 'logout'), true); signOut(); });

// ---- the sidebar: collapsed to icons on request (kept), and on narrow screens ----
function setNav(collapsed) {
  document.body.classList.toggle('nav-collapsed', collapsed);
  const t = $('side-toggle');
  t.setAttribute('aria-label', collapsed ? 'Expand the menu' : 'Collapse the menu');
  t.title = t.getAttribute('aria-label');
}
setNav(localStorage.getItem('psp2i_nav') === 'collapsed' || (localStorage.getItem('psp2i_nav') === null && window.innerWidth < 800));
$('side-toggle').addEventListener('click', () => {
  const c = !document.body.classList.contains('nav-collapsed');
  setNav(c);
  localStorage.setItem('psp2i_nav', c ? 'collapsed' : 'open');
});

// ---- tabs -------------------------------------------------------------------
const loaders = { mod: loadModeration, rates: () => last && renderRates(last), drops: loadDrops, items: loadSpawnDrops, audit: loadAudit };
$('tabs').addEventListener('click', (e) => {
  const b = e.target.closest('button[data-tab]');
  if (!b) return;
  for (const x of document.querySelectorAll('#tabs button')) x.classList.toggle('active', x === b);
  for (const s of document.querySelectorAll('.tab')) s.hidden = s.id !== 'tab-' + b.dataset.tab;
  (loaders[b.dataset.tab] || (() => {}))();
});

// ---- live telemetry -----------------------------------------------------------
function start() {
  $('login').hidden = true; $('app').hidden = false;
  $('who').textContent = user;
  if (stream) stream.close();
  stream = new EventSource('/api/v1/stream?token=' + encodeURIComponent(token));
  stream.onmessage = (m) => { last = JSON.parse(m.data); render(last); $('live-dot').classList.add('live'); };
  stream.onerror = () => { $('live-dot').classList.remove('live'); };
  api('GET', 'status').then(render).catch(() => {});
}

function render(s) {
  last = s;
  renderSpawnPlayers(s);
  $('srv-name').textContent = s.name;
  $('srv-mode').textContent = s.mode === 'online' ? 'Online' : 'LAN';
  $('s-players').textContent = `${s.players.length} / ${s.max_players}`;
  $('s-hz').textContent = s.tick_hz.toFixed(1) + ' Hz';
  $('s-tick').textContent = `tick ${s.tick_avg_ms.toFixed(3)} ms avg, ${s.tick_max_ms.toFixed(2)} max · ${s.late_ticks} late`;
  $('s-cpu').textContent = s.cpu_pct.toFixed(2) + ' %';
  $('s-rss').textContent = s.rss_mb.toFixed(1) + ' MB';
  $('s-up').textContent = dur(s.uptime_s);
  $('s-drops').textContent = s.drops;
  $('s-rare').textContent = `${s.rare_drops} rare · ${s.kills} kills`;
  const body = $('players');
  body.replaceChildren(...s.players.map((p) => el('tr', {},
    el('td', { class: 'mono' }, p.session),
    el('td', {}, p.name),
    el('td', {}, p.account_id ?? '—'),
    el('td', { class: 'mono' }, p.ip),
    el('td', { class: 'mono' }, p.lan_ip || '—'),
    el('td', {}, p.ping_ms >= 0 ? p.ping_ms + ' ms' : '—'),
    el('td', {}, dur(p.online_s)),
    el('td', {}, p.location),
    el('td', { class: 'actions' },
      el('button', { class: 'sm ghost', onclick: () => kick(p) }, 'Kick'), ' ',
      el('button', { class: 'sm danger', onclick: () => ban({ target: 'session:' + p.session, label: `${p.name} (${p.ip})` }) }, 'Ban')))));
  $('players-empty').hidden = s.players.length > 0;
  if (!$('tab-rates').hidden) renderRates(s);
}

async function kick(p) {
  const r = await ask(`Kick ${p.name}?`, 'They can reconnect straight away.', [{ id: 'reason', label: 'Reason (optional)' }], 'Kick');
  if (r) await act(api('POST', 'kick', { session: p.session, reason: r.reason }));
}
async function ban({ target, label }) {
  const r = await ask(`Ban ${label}?`, 'Banned players are disconnected now and refused when they come back.',
    [{ id: 'minutes', label: 'Minutes (0 = permanent)', type: 'number', value: '0' }, { id: 'reason', label: 'Reason' }], 'Ban');
  if (!r) return;
  await act(api('POST', 'ban', { target, minutes: Number(r.minutes) || 0, reason: r.reason }));
  loadModeration();
}

// ---- moderation ---------------------------------------------------------------
async function loadModeration() {
  const q = encodeURIComponent($('acc-q').value);
  const [accounts, bans] = await Promise.all([act(api('GET', 'accounts?q=' + q), true), act(api('GET', 'bans'), true)]);
  if (accounts) {
    $('accounts').replaceChildren(...accounts.map((a) => el('tr', {},
      el('td', { class: 'mono' }, a.account_id), el('td', {}, a.username),
      el('td', {}, a.is_admin ? el('span', { class: 'badge good' }, 'admin') : ''),
      el('td', {}, a.is_banned ? el('span', { class: 'badge bad', title: a.ban_reason || '' }, 'banned until ' + (a.ban_expires_at ? when(a.ban_expires_at) : 'forever')) : 'ok'),
      el('td', { class: 'mono' }, a.last_ip || '—'),
      el('td', { class: 'actions' },
        el('button', { class: 'sm ghost', onclick: async () => { await act(api('POST', 'admin', { account_id: a.account_id, admin: !a.is_admin })); loadModeration(); } }, a.is_admin ? 'Demote' : 'Promote'), ' ',
        a.is_banned
          ? el('button', { class: 'sm ghost', onclick: async () => { await act(api('POST', 'unban', { target: 'account:' + a.account_id })); loadModeration(); } }, 'Unban')
          : el('button', { class: 'sm danger', onclick: () => ban({ target: 'account:' + a.account_id, label: a.username }) }, 'Ban')))));
  }
  if (bans) {
    $('ipbans').replaceChildren(...bans.map((b) => el('tr', {},
      el('td', { class: 'mono' }, b.ip), el('td', {}, b.reason || ''), el('td', {}, b.expires_at ? when(b.expires_at) : 'forever'),
      el('td', {}, b.admin || ''),
      el('td', { class: 'actions' }, el('button', { class: 'sm ghost', onclick: async () => { await act(api('POST', 'unban', { target: 'ip:' + b.ip })); loadModeration(); } }, 'Unban')))));
    $('ipbans-empty').hidden = bans.length > 0;
  }
}
$('acc-q').addEventListener('input', () => { clearTimeout(loadModeration.t); loadModeration.t = setTimeout(loadModeration, 250); });
$('ipban-form').addEventListener('submit', (e) => { e.preventDefault(); const ip = $('ipban-ip').value.trim(); if (ip) ban({ target: 'ip:' + ip, label: ip }); });

// ---- rates and events -------------------------------------------------------------
const rateShown = {};   // the server's value each rate input last showed
function renderRates(s) {
  const rows = $('rate-rows');
  if (!rows.children.length) {
    for (const [k, label] of RATES) {
      const range = el('input', { type: 'range', min: '0', max: '10', step: '0.1', id: 'r-' + k });
      const num = el('input', { type: 'number', min: '0', max: '100', step: '0.1', id: 'n-' + k });
      range.addEventListener('input', () => { num.value = range.value; });
      num.addEventListener('input', () => { range.value = num.value; });
      // A rate that doesn't reach the game yet would be shown, not editable.
      const off = RATE_NOT_IN_GAME.includes(k);
      if (off) for (const x of [range, num]) { x.disabled = true; x.title = 'Not in the game yet'; }
      rows.append(el('div', { class: 'rate' + (off ? ' off' : '') }, el('label', { for: 'n-' + k }, label, off ? el('span', { class: 'muted' }, ' (not in the game yet)') : ''), range, num));
    }
  }
  // The server's values, except one being edited: a value changed here and not yet applied stays as
  // it is until it's applied (or the server's own value changes).
  for (const [k] of RATES) {
    const shown = rateShown[k], n = $('n-' + k);
    const edited = shown !== undefined && Number(n.value) !== shown;
    if (edited && s.rates[k] === shown) continue;
    $('r-' + k).value = s.rates[k]; n.value = s.rates[k]; rateShown[k] = s.rates[k];
  }
  const ev = $('event-rows');
  ev.replaceChildren(...Object.entries(s.events).map(([name, on]) => el('div', { class: 'toggle' },
    el('span', {}, name.replace('_', ' ').replace(/^./, (c) => c.toUpperCase())),
    // Disabled until the events reach the game (docs/lobby_seasons_research.md): shown, not switchable here.
    el('button', { class: 'switch' + (on ? ' on' : ''), 'aria-pressed': String(on), 'aria-label': name, disabled: '',
      title: 'Not in the game yet' }))));
}
$('rates-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const body = {};
  for (const [k] of RATES) {
    if (RATE_NOT_IN_GAME.includes(k)) continue;
    const v = Number($('n-' + k).value);
    if (last && v !== last.rates[k]) body[k] = v;
  }
  if (!Object.keys(body).length) { toast('No changes'); return; }
  await act(api('POST', 'rates', body));
});

// ---- drop tables -------------------------------------------------------------------
// The editor shows each item's English name beside its code ("item_names" for an enemy's items, "name"
// on an area-list entry), for reading and searching; they are taken out again before saving.
function fmtJson(v, ind = '') {
  if (Array.isArray(v)) {
    if (v.every((x) => x === null || typeof x !== 'object')) return JSON.stringify(v).replace(/,/g, ', ');
    return '[\n' + v.map((x) => ind + '  ' + fmtJson(x, ind + '  ')).join(',\n') + '\n' + ind + ']';
  }
  if (v && typeof v === 'object') {
    const ks = Object.keys(v);
    if (!ks.length) return '{}';
    return '{\n' + ks.map((k) => `${ind}  ${JSON.stringify(k)}: ${fmtJson(v[k], ind + '  ')}`).join(',\n') + '\n' + ind + '}';
  }
  return JSON.stringify(v);
}
function withNames(text) {
  let t;
  try { t = JSON.parse(text); } catch { return text; }
  if (!t || !Array.isArray(t.areas)) return text;
  for (const a of t.areas) {
    a.enemies = (a.enemies || []).map((e) => {
      const o = {};
      for (const [k, v] of Object.entries(e)) {
        if (k === 'item_names') continue;
        o[k] = v;
        if (k === 'items' && Array.isArray(v)) o.item_names = v.map((c) => c === '00000000' ? '(none)' : itemName(String(c)) || '?');
      }
      return o;
    });
    a.area_list = (a.area_list || []).map((x) => { const { name, ...rest } = x; return { item: rest.item, name: itemName(String(rest.item)) || '?', ...rest }; });
    const named = (c) => {   // an object column: its items' names after its codes
      const o = {};
      for (const [k, v] of Object.entries(c)) {
        if (k === 'item_names') continue;
        o[k] = k === 'columns' && Array.isArray(v) ? v.map(named) : v;
        if (k === 'items' && Array.isArray(v)) o.item_names = v.map((x) => x === '00000000' ? '(none)' : itemName(String(x)) || '?');
      }
      return o;
    };
    if (Array.isArray(a.objects)) a.objects = a.objects.map(named);
  }
  return fmtJson(t) + '\n';
}
function withoutNames(text) {
  let t;
  try { t = JSON.parse(text); } catch { return text; }   // the server reports the error
  if (!t || !Array.isArray(t.areas)) return text;
  for (const a of t.areas) {
    for (const e of a.enemies || []) delete e.item_names;
    for (const x of a.area_list || []) delete x.name;
    for (const o of a.objects || []) { delete o.item_names; for (const c of o.columns || []) delete c.item_names; }
  }
  return JSON.stringify(t, null, 2);
}
async function loadDrops(quietIfSame = false) {
  const r = await act(api('GET', 'drop_tables'), true);
  if (r == null) return;
  const text = withNames(typeof r === 'string' ? r : JSON.stringify(r, null, 2));
  if (quietIfSame === true && text === dropTables) return;   // unchanged: keep the view (and its scroll) as it is
  dropTables = text;
  $('drop-json').value = dropTables;
  $('drop-msg').textContent = ''; $('drop-msg').className = 'note';
  renderDropTable();
}
// The game's internal enemy names ("PalShark") with spaces ("Pal Shark").
const nice = (n) => (n || '').replace(/([a-z])([A-Z0-9])/g, '$1 $2');
// Chances are out of 50000 (the game's).
const pct = (w) => (w / 500).toFixed(w && w < 500 ? 2 : 1) + ' %';
function renderDropTable() {
  let t;
  try { t = JSON.parse($('drop-json').value); } catch { return; }
  const q = $('drop-q').value.toLowerCase();
  if (t.areas) return renderAreas(t.areas, q);
  $('drop-head').replaceChildren(el('tr', {}, ...['ID', 'Enemy', 'EXP', 'Drop %', 'Items', 'Rares'].map((h) => el('th', {}, h))));
  const rows = (t.enemies || []).filter((e) => !q || JSON.stringify(e).toLowerCase().includes(q));
  // The older format: the first placeholder tables, not the game's. The game's appear (by area) once a
  // game on the current build rolls a drop; an unedited placeholder file is replaced when the Docker
  // container starts, or delete config/drop_tables.json and restart the server.
  $('drop-msg').textContent = 'These are the old placeholder tables (the older file format), not the game\'s. The game\'s own tables appear here, by area, '
    + 'once a player on the current game build gets a drop in a field or mission. To start clean: delete config/drop_tables.json and restart the server '
    + '(the Docker container replaces an unedited placeholder file by itself).';
  $('drop-msg').className = 'note';
  $('drop-table').replaceChildren(...rows.map((e) => el('tr', {},
    el('td', { class: 'mono' }, e.id), el('td', {}, e.name || ''), el('td', {}, e.exp ?? 0),
    el('td', {}, ((e.drop_chance || 0) * 100).toFixed(1) + ' %'),
    el('td', {}, (e.items || []).map((i) => i.meseta ? `Meseta ×${i.weight}` : `${i.name || i.id} ×${i.weight}`).join(', ')),
    el('td', {}, (e.rares || []).map((r) => `${r.name || r.id} ${(r.chance * 100).toFixed(2)}%`).join(', ')))));
}
// The game's tables, by area: each enemy's chances (group item / area list / meseta), its own
// five items (its rare drops, by grade) and meseta; then the area's list (the first level band).
function renderAreas(areas, q) {
  $('drop-head').replaceChildren(el('tr', {}, ...['Enemy', 'Group item', 'Area list', 'Meseta', 'Own items (rare drops, by grade)', 'Meseta range']
    .map((h) => el('th', {}, h))));
  const rows = [];
  for (const a of areas) {
    const names = (x) => (x.items || []).map(itemName).join(' ');
    if (q && !`${JSON.stringify(a)} ${(a.enemies || []).map(names).join(' ')} ${(a.area_list || []).map((x) => itemName(x.item)).join(' ')}`.toLowerCase().includes(q)) continue;
    // The enemies the area uses (as the games report them), unless "Show all enemies" is ticked.
    const present = new Set(a.present || []);
    rows.push(el('tr', { class: 'area' }, el('td', { colspan: '6' }, el('b', {}, a.name || 'Area'), ' ', el('span', { class: 'mono muted' }, a.key),
      ` · ${present.size ? `${present.size} enemies here (of ${(a.enemies || []).length} in the table)` : `${(a.enemies || []).length} enemies (which are here: not reported yet)`},`
      + ` ${(a.area_list || []).length} in its list`)));
    const showAll = $('drop-all').checked || !present.size;
    const enemies = [...(a.enemies || [])].filter((e) => showAll || present.has(e.id))
      .sort((x, y) => (x.name || '~').localeCompare(y.name || '~') || x.id - y.id);
    for (const e of enemies) {
      if (q && !JSON.stringify(e).toLowerCase().includes(q) && !nice(e.name).toLowerCase().includes(q) && !names(e).toLowerCase().includes(q) && !(a.name || '').toLowerCase().includes(q)) continue;
      rows.push(el('tr', {}, el('td', {}, e.name ? nice(e.name) + ' ' : '', el('span', { class: 'mono muted' }, `(${e.id})`)), ...(e.kinds || []).map((w) => el('td', {}, pct(w))),
        el('td', {}, ...(e.items || []).flatMap((it, i) => [i ? ', ' : '', el('span', { title: it }, `${itemLabel(it)} ${pct((e.own || [])[i] || 0)}`)])),
        el('td', {}, (e.meseta || []).join('–'))));
    }
    if ((a.area_list || []).length) {
      let prev = 0;
      const list = a.area_list.flatMap((x, i) => { const c = (x.cumulative || [0])[0]; const s = el('span', { title: x.item }, `${itemLabel(x.item)} ${pct(c - prev)}`); prev = c; return [i ? ', ' : '', s]; });
      rows.push(el('tr', {}, el('td', { class: 'muted' }, 'Area list'), el('td', { colspan: '5' }, ...list)));
    }
    // Breakable objects (boxes, crates): each drop group tries its 3 items in turn, else gives meseta;
    // a column per level band, shown once when they're all the same.
    if ((a.objects || []).length) {
      const chain = (c) => [...(c.items || []).map((it, i) => (c.chances || [])[i] ? `${itemLabel(it)} ${pct(c.chances[i])}` : null).filter(Boolean), 'else meseta'].join(' → ');
      const objs = a.objects.filter((o) => !q || `${o.group} ${JSON.stringify(o)} ${[o, ...(o.columns || [])].flatMap((c) => (c.items || []).map(itemName)).join(' ')}`.toLowerCase().includes(q));
      if (objs.length) {
        const body = el('table', { class: 'grid small' }, el('tbody', {}, ...objs.map((o) => el('tr', {},
          el('td', { class: 'muted' }, `Group ${o.group}`),
          el('td', {}, o.columns ? o.columns.map((c, i) => `Level band ${i + 1}: ${chain(c)}`).join(' · ') : chain(o))))));
        rows.push(el('tr', {}, el('td', { colspan: '6' }, el('details', {}, el('summary', {},
          `Breakable objects: ${a.objects.length} drop groups (of ${a.object_groups || a.objects.length})`), body))));
      }
    }
  }
  if (!rows.length) rows.push(el('tr', {}, el('td', { colspan: '6', class: 'muted' },
    areas.length ? 'No area matches the filter.' : 'No areas yet: a game adds an area\'s tables the first time it rolls a drop there.')));
  $('drop-table').replaceChildren(...rows);
}
$('drop-q').addEventListener('input', renderDropTable);
$('drop-all').addEventListener('change', renderDropTable);
$('drop-json').addEventListener('input', () => { clearTimeout(renderDropTable.t); renderDropTable.t = setTimeout(renderDropTable, 300); });
$('drop-reload').addEventListener('click', () => loadDrops());
// Refresh: the server's tables now (new areas the games sent); unsaved edits only after asking.
const dropsDirty = () => $('drop-json').value !== dropTables;
$('drop-refresh').addEventListener('click', () => {
  if (dropsDirty() && !confirm('Discard your unsaved changes and load the tables from the server?')) return;
  loadDrops();
});
// While the tab is open and nothing is being edited, new areas show by themselves.
setInterval(() => {
  const tab = $('tab-drops');
  if (token && tab && !tab.hidden && !document.hidden && !dropsDirty()) loadDrops(true);
}, 5000);
$('drop-apply').addEventListener('click', async () => {
  const m = $('drop-msg');
  try {
    const r = await api('POST', 'drop_tables', withoutNames($('drop-json').value), true);
    m.textContent = r.message; m.className = 'note ok';
    dropTables = $('drop-json').value;
    renderDropTable();
  } catch (e) { m.textContent = e.message; m.className = 'note bad'; }
});

// The Visiphone password items (psp2i.wiki), with each item's code from the game's own password
// table (password_item.unr: an MD5 of the password, then the item): brand, item, type, password, code.
const VISIPHONE_ITEMS = [["Calorie Mate","Yellowman Jersey","Male Clothes","9567 1150","09068900"],["Calorie Mate","Yellowman Jersey","Male Parts","9567 1151","0A066400"],["Calorie Mate","Yellowman Jersey","Female Clothes","9567 1152","09068A00"],["Calorie Mate","Yellowman Jersey","Female Parts","9567 1153","0A066500"],["Dengeki","Polytan Knucko","Knuckles","3321 8613","01022503"],["Dengeki","Polytan Barrel Cannon","Grenade Launcher","5373 2494","01112403"],["Dengeki","PS Magazine R-Mag","R-Mag","8048 4290","011B0F03"],["Dengeki","Polytan","Tech-Mag","6590 0864","011A1003"],["Evangelion","Longinus Lance","Spear","3190 0002","01031903"],["Evangelion","Plug Suit Shinji","Male Clothes","3264 3361","09063800"],["Evangelion","Schoolwear Shinji","Male Clothes","2302 8610","09068F00"],["Evangelion","Plug Suit Shinji","Male Parts","3264 3362","0A062300"],["Evangelion","Schoolwear Shinji","Male Parts","2302 8611","0A066A00"],["Evangelion","Plug Suit Rei","Female Clothes","1878 1121","09064C00"],["Evangelion","Schoolwear Rei","Female Clothes","1539 4200","09069000"],["Evangelion","Plug Suit Asuka","Female Clothes","2399 2211","09064D00"],["Evangelion","Schoolwear Mari","Female Clothes","8154 8430","09069100"],["Evangelion","Plug Suit Rei","Female Parts","1878 1122","0A063000"],["Evangelion","Schoolwear Rei","Female Parts","1539 4201","0A066B00"],["Evangelion","Plug Suit Asuka","Female Parts","2399 2212","0A063100"],["Evangelion","Schoolwear Mari","Female Parts","8154 8431","0A066C00"],["Famitsu","Famitsu Dendo Blade","Sword","8320 8320","01013A03"],["Famitsu","Game Pro Knuckles","Knuckles","4566 5856","01021203"],["Famitsu","Game Pro Twin Saber","Twin Saber","7485 1724","01063A03"],["Famitsu","Play Blu Edge","Twin Dagger","7836 6354","01071703"],["Famitsu","Iron Wall Famitsu","Shield","1976 3725","011C1203"],["Fanta","Bullet Lancer","Spear","6341 0033","01031003"],["Fanta","Maverick Rifle","Rifle","8982 0392","010E1403"],["Fanta","Scouring Bubbles","Module","3199 7251","08041A00"],["Fanta","Fanta Custom Suit (Orange)","Male Clothes","1464 2880","09068700"],["Fanta","Fanta Custom Suit (Green)","Male Clothes","1464 2881","09068700"],["Fanta","Fanta Custom Suit (Yellow)","Male Clothes","1464 2882","09068700"],["Fanta","Fanta Custom Suit (Blue)","Male Clothes","1464 2883","09068700"],["Fanta","Fanta Custom Suit (Purple)","Male Clothes","1464 2884","09068700"],["Fanta","Fanta Custom Suit (Red)","Male Clothes","1464 2885","09068700"],["Fanta","Fanta Custom Suit (Pink)","Male Clothes","1464 2886","09068700"],["Fanta","Fanta Custom Suit (Black)","Male Clothes","1464 2887","09068700"],["Fanta","Fanta Custom Suit (White)","Male Clothes","1464 2888","09068700"],["Fanta","Fanta Custom Suit","Male Parts","1464 2889","0A066200"],["Fanta","Fanta Custom Dress (Orange)","Female Clothes","4885 4450","09068800"],["Fanta","Fanta Custom Dress (Green)","Female Clothes","4885 4451","09068800"],["Fanta","Fanta Custom Dress (Yellow)","Female Clothes","4885 4452","09068800"],["Fanta","Fanta Custom Dress (Blue)","Female Clothes","4885 4453","09068800"],["Fanta","Fanta Custom Dress (Purple)","Female Clothes","4885 4454","09068800"],["Fanta","Fanta Custom Dress (Red)","Female Clothes","4885 4455","09068800"],["Fanta","Fanta Custom Dress (Pink)","Female Clothes","4885 4456","09068800"],["Fanta","Fanta Custom Dress (Black)","Female Clothes","4885 4457","09068800"],["Fanta","Fanta Custom Dress (White)","Female Clothes","4885 4458","09068800"],["Fanta","Fanta Custom Dress","Female Parts","4885 4459","0A066300"],["Fanta","Fanta Vending Machine","Room Decoration","7766 6212","0B056300"],["fate/stay night","Excalibur","Sword","9685 2235","01012203"],["fate/stay night","Kansho-Bakuya","Twin Saber","7269 5798","01062203"],["fate/stay night","Akahara Reisou (Red)","Male Clothes","4376 1260","09063900"],["fate/stay night","Akahara Reisou (Blue)","Male Clothes","4376 1261","09063900"],["fate/stay night","Akahara Reisou (Yellow)","Male Clothes","4376 1262","09063900"],["fate/stay night","Akahara Reisou (Green)","Male Clothes","4376 1263","09063900"],["fate/stay night","Akahara Reisou (Purple)","Male Clothes","4376 1264","09063900"],["fate/stay night","Akahara Reisou (Pink)","Male Clothes","4376 1265","09063900"],["fate/stay night","Akahara Reisou (Brown)","Male Clothes","4376 1266","09063900"],["fate/stay night","Akahara Reisou (Azure)","Male Clothes","4376 1267","09063900"],["fate/stay night","Akahara Reisou (Black)","Male Clothes","4376 1268","09063900"],["fate/stay night","Akahara Reisou (White)","Male Clothes","4376 1269","09063900"],["fate/stay night","Akahara Reisou","Male Parts","4376 1270","0A062400"],["fate/stay night","Knight-King Armor (Blue)","Female Clothes","1988 7340","09064E00"],["fate/stay night","Knight-King Armor (Red)","Female Clothes","1988 7341","09064E00"],["fate/stay night","Knight-King Armor (Green)","Female Clothes","1988 7342","09064E00"],["fate/stay night","Knight-King Armor (Yellow)","Female Clothes","1988 7343","09064E00"],["fate/stay night","Knight-King Armor (Purple)","Female Clothes","1988 7344","09064E00"],["fate/stay night","Knight-King Armor (Pink)","Female Clothes","1988 7345","09064E00"],["fate/stay night","Knight-King Armor (Azure)","Female Clothes","1988 7346","09064E00"],["fate/stay night","Knight-King Armor (Gold)","Female Clothes","1988 7347","09064E00"],["fate/stay night","Knight-King Armor (White)","Female Clothes","1988 7348","09064E00"],["fate/stay night","Knight-King Armor (Black)","Female Clothes","1988 7349","09064E00"],["fate/stay night","Knight-King Armor","Female Parts","1988 7350","0A063200"],["Gemaga","Casko Launcher","Grenade Launcher","1998 1127","01112203"],["Gurren Lagann","Gigadrill","Claw","5183 1141","010B1E03"],["Gurren Lagann","Gurren Boomerang","Slicer","5183 1142","010D2403"],["Gurren Lagann","Gurren Lagann Set","Male Parts","5183 1140","0A066D00"],["Kentucky Fried Chicken","Colonel Sanders Statue","Room Decoration","2474 7066","0B056900"],["Mobage Town","Twin Real H.guns G","Twin Handgun","4631 5569","01130103"],["Mobage Town","Real Hand Gun G","Handgun","1266 4498","01140103"],["NicoNico Douga","Niwango Figure","Room Decoration","2006 1212","0B056C00"],["NicoNico Douga","Terebi-chan","Room Decoration","2525 4649","0B056D00"],["Pizza Hut","Special Pizza Slicer","Slicer","8590 3168","010D1003"],["Pizza Hut","Pizza Hut D. Box","Shield","5381 7860","011C1103"],["Pizza Hut","Cheese-kun Figure","Room Decoration","3973 0587","0B052B00"],["Phantasy Star","Steel Hearts I","Sword","2011 0224","01013603"],["Phantasy Star","Toop Nasur","Spear","5473 6155","01031603"],["Phantasy Star","Skia Blade I","Saber","2006 0831","01094703"],["Phantasy Star","Clarita Visas I","Rod","1287 9438","01181303"],["Phantasy Star","Boost Aura I","Module","8393 9486","08046C00"],["Phantasy Star","Ogi's Head","Room Decoration","1379 5360","0B052700"],["Puyo Puyo","Puyo Pop Fists","Knuckles","3889 2394","01020D03"],["Puyo Puyo","Puyo Pop Fever Gun","Machine Gun","1799 8461","01170F03"],["SEGA Toys","Ochakendoog","Tech-Mag","3485 0502","011A1503"],["SEGA Toys","Tea-Dog Plush","Room Decoration","7545 4663","0B052C00"],["SEGA Toys","New Tea-Dog Plush","Room Decoration","4864 1356","0B052D00"],["SEGA Toys","Pa-Panda! Table","Room Decoration","3453 2321","0B052E00"],["Shounen Jump","Telltale Hearts","Knuckles","5753 1560","01021303"],["Shounen Jump","Art Javelin","Spear","5930 2540","01031B03"],["Shounen Jump","True Hash","Axe","8046 2730","01051603"],["Shounen Jump","Furious Marshmallow","Saber","5912 2140","01092803"],["Shounen Jump","Crutch","Dagger","3137 0410","010A1503"],["Shounen Jump","Strong Anchor Hook","Claw","9656 2381","010B1F03"],["Shounen Jump","TOXIC Cannon","Laser Cannon","8876 3724","01120A03"],["Shounen Jump","V. Jump Baretta","Crossbow","5262 5899","01151A03"],["Shounen Jump","Mr. Ecoeco Stick","Rod","7591 5590","01181803"],["Shounen Jump","Platinum Tiger","Male Clothes","5912 2141","09063A00"],["Shounen Jump","Blank Epoch","Male Clothes","5753 1561","09065300"],["Shounen Jump","Trauma Bandges","Male Clothes","3137 0411","09065100"],["Shounen Jump","Hanhel Tsunagin","Male Clothes","8046 2731","09065200"],["Shounen Jump","Platinum Tiger","Male Parts","5912 2143","0A062500"],["Shounen Jump","Blank Epoch","Male Parts","5753 1562","0A063700"],["Shounen Jump","Trauma Bandges","Male Parts","3137 0413","0A063500"],["Shounen Jump","Hanhel Tsunagin","Male Parts","8046 2732","0A063600"],["Shounen Jump","Platinum Tiger","Female Clothes","5912 2142","09065000"],["Shounen Jump","Lovely Feathers","Female Clothes","5930 2541","09065500"],["Shounen Jump","Trauma Bandges","Female Clothes","3137 0412","09065400"],["Shounen Jump","Magical Princess","Female Clothes","7591 5591","09065600"],["Shounen Jump","Platinum Tiger","Female Parts","5912 2144","0A063400"],["Shounen Jump","Lovely Feathers","Female Parts","5930 2542","0A063900"],["Shounen Jump","Trauma Bandges","Female Parts","3137 0414","0A063800"],["Shounen Jump","Magical Princess","Female Parts","7591 5592","0A063A00"],["Sonic the Hedgehog","Sonic Knuckles","Knuckles","2276 2984","01020C03"],["Toro & Kuro","Mr. TV","Grenade Launcher","9800 9800","01112103"],["Toro & Kuro","Toro Station Mr. TV","Room Decoration","9803 9803","0B056E00"],["Valkyria Chronicles","Edelweiss Figure","Room Decoration","8739 1935","0B052A00"],["VOCALOID","Luka's Tuna","Sword","8391 0200","01013D03"],["VOCALOID","Rin&Len Road Rollers","Knuckle","8918 2672","01022303"],["VOCALOID","Miku's T. Leek Sabers","Twin Saber","3932 4187","01062303"],["VOCALOID","Miku's Leek Saber","Saber","3921 6748","01092703"],["VOCALOID","Miku's Leek Rifle","Rifle","3976 1638","010E1603"],["VOCALOID","Miku's Leek Wand","Wand","3914 7856","01191D03"],["VOCALOID","Len Kagamine Suit","Male Clothes","3511 3950","09068E00"],["VOCALOID","Len Kagamine Suit","Male Parts","3511 3951","0A066900"],["VOCALOID","Miku Hatsune Dress","Female Clothes","3955 3421","09064F00"],["VOCALOID","Rin Kagamine Dress","Female Clothes","3484 7240","09068D00"],["VOCALOID","Luka Megurine Dress","Female Clothes","9469 2490","09068C00"],["VOCALOID","Miku Hatsune Dress","Female Parts","3955 3422","0A063300"],["VOCALOID","Rin Kagamine Dress","Female Parts","3484 7241","0A066800"],["VOCALOID","Luka Megurine Dress","Female Parts","9469 2491","0A066700"],["VOCALOID","Miku Hatsune Portrait","Room Decoration","2007 0831","0B056F00"],["VOCALOID","Rin Kagamine Portrait","Room Decoration","2008 0718","0B057000"],["VOCALOID","Len Kagamine Portrait","Room Decoration","2008 0719","0B057100"],["VOCALOID","Luka Megurine Portrait","Room Decoration","2009 0130","0B057200"],["VOCALOID","Meiko Portrait","Room Decoration","2004 1105","0B057300"],["VOCALOID","Kaito Portrait","Room Decoration","2006 0217","0B057400"]];

// Every item the game names, by item code (code: name), from the game's own item text (General.bin,
// Other.bin and Weapon.bin in ga_tbl.nbl; server/data/item_names.tsv has the same list). Weapons are
// 01 class index maker; armour 02 01 index maker; everything else type group index 00.
const ITEM_NAMES = {"01010000":"Sword","01010100":"Gigush","01010200":"Breaker","01010300":"Claymore","01010400":"Calibur","01010500":"Ascalon","01010600":"Hanzo","01010700":"Jogiri","01010800":"Caliburn","01010900":"Huge Cutter","01010A00":"Kan Yu","01010B00":"De Ragan Slayer","01010C00":"Creasword","01010D00":"Lightning Espada","01010E00":"Gran Orca","01020000":"Knuckles","01020100":"Fists","01020200":"Brass Knuckles","01020300":"Wire Gloves","01020400":"Rivet Gloves","01020500":"Graters","01030000":"Spear","01030100":"Pike","01030200":"Lance","01030300":"Partizan","01030400":"Halbert","01030500":"Bardiche","01040600":"Double Saber","01040700":"Bone Dance","01040800":"Nightwalker","01040900":"Sweet Death","01040A00":"Double Agito","01040B00":"Ragan-Ragan","01040C00":"Ancient Quartz","01060000":"Twin Saber","01060100":"Twin Brand","01060200":"Twin Buster","01060300":"Dual Pallasch","01060400":"Dual Slasher","01060500":"Dual Durandal","01060600":"Death Dancer","01060700":"Sharp Twins","01060800":"Heavy Twins","01060900":"Two-headed Ragnus","01060A00":"Grand Cross","01060B00":"Tyrant Spada","01060C00":"Twin Crea Saber","01060D00":"Tiga de Ragan","01060E00":"Celestial Blaze","01070000":"Twin Dagger","01070100":"Twin Knife","01070200":"Twin Stinger","01070300":"Twin Sucker","01070400":"Twin Ripper","01070500":"Last Survivor","01070600":"Twin Crea Dagger","01070700":"Dual Stream","01070800":"Dark Strauss","01070900":"Lumiess Blau","01090000":"Saber","01090100":"Brand","01090200":"Buster","01090300":"Pallasch","01090400":"Durandal","01090500":"Falchion","01090600":"Jitseen","01090700":"Rapier","01090800":"Buccaneer","01090900":"Crimson","01090A00":"Blackheart","01090B00":"Apocalypse","01090C00":"Crea Saber","01090D00":"Tiga Ragan","01090E00":"Lucifer","010A0000":"Dagger","010A0100":"Knife","010A0200":"Stinger","010A0300":"Sucker","010A0400":"Ripper","010A0500":"Survivor","010A0600":"Crea Dagger","010A0700":"Rapid Stream","010A0800":"Dark Straal","010A0900":"Blumier","010C0600":"Splasher","010C0700":"Peace Breaker","010C0800":"Bloody Shower","010C0900":"Sonic Splendor","010C0A00":"Bal Whip","010C0B00":"Power Whip","010C0C00":"Dylas Whip","010E0000":"Rifle","010E0100":"Sniper","010E0200":"Blaster","010E0300":"Shooter","010E0400":"Vullseye","010E0500":"Falcon","010E0600":"Assassin","010E0700":"Burst","010E0800":"Phantom","010E0900":"Blackbull","010E0A00":"Rattlesnake","010E0B00":"Killer Elite","010E0C00":"Infinite Corundum","010F0000":"Liese Garland","010F0100":"Garland","010F0200":"Heimdall","010F0300":"Curse Answerer","01100000":"Longbow","01100100":"Arrowshooter","01100200":"Tillarc","01100300":"Bowgency","01100400":"Lumars","01100500":"Izooka","01110600":"Blanc Grenade","01110700":"Bomber Noir","01110800":"Azul Fire","01120600":"Laser Cannon","01120700":"Maser Cannon","01120800":"Thunder Cannon","01120900":"Meteor Cannon","01120A00":"Needle Cannon","01120B00":"Love Inferno","01120C00":"Annihilator","01130000":"Twin Handgun","01130100":"Twin Powergun","01130200":"Twin Autogun","01130300":"Twin Lockgun","01130400":"Dual Beatgun","01130500":"Dual Railgun","01130600":"Bulletmaster","01130700":"Evil Twins","01130800":"Deathmaker","01130900":"Hyper Viper","01130A00":"Twin Tornado","01130B00":"Battlestopper","01130C00":"Obsidian","01140000":"Handgun","01140100":"Powergun","01140200":"Autogun","01140300":"Lockgun","01140400":"Beatgun","01140500":"Railgun","01140600":"Beamgun","01140700":"Raygun","01140800":"Python","01140900":"Viper","01140A00":"Storm","01140B00":"De Ragun","01140C00":"Serpentes","01160600":"Card Fante","01160700":"Card Regina","01160800":"Card Regas","01170000":"Machinegun","01170100":"Assault","01170200":"Greasegun","01170300":"Repeater","01170400":"Gatling","01170500":"Vulcan","01170600":"Beam Vulcan","01170700":"Yasminakov 0002","01170800":"Drumline","01170900":"Muzzlefever","01170A00":"Bulletdance","01170B00":"Deathrain","01170C00":"Germinus Gun","01170D00":"Genesis","01180000":"Rod","01180100":"Helixen","01180200":"Luciel","01180300":"Strega","01180400":"Malgisa","01180500":"Viedima","01190000":"Wand","01190100":"Staff","01190200":"Baton","01190300":"Scepter","01190400":"Cane","01190500":"Crozier","01190600":"Prest","01190700":"Geist","01190800":"Serdote","011A0000":"Pit","011A0100":"Gipit","011A0200":"Rapit","011A0300":"Girapit","011A0400":"Gorapit","011A0500":"Rogapit","011A0600":"Pegi","011A0700":"Pegita","011A0800":"Ranpegi","011A0900":"Dori","011A0A00":"Coni","011A0B00":"Delpi","011A0C00":"Enferna","011B0000":"Duke","011B0100":"Giduke","011B0200":"Raduke","011B0300":"Giraduke","011B0400":"Goraduke","011B0500":"Rogaduke","011B0600":"Yactdike","011B0700":"Galdike","011B0800":"Graldike","011B0900":"Ebrozike","011B0A00":"Frauduke","011B0B00":"Elsral","011B0C00":"Dilla Kahna","011C0000":"Shield","011C0100":"Soul Shield","011C0200":"Hero's Shield","011C0300":"Plasma Shield","011C0400":"Flame Shield","011C0500":"Ice Shield","011C0600":"Psychic Shield","011C0700":"Bulwark Shield","011C0800":"Divine Shield","011C0900":"Artemis","011C0A00":"Guardian Shield","01010001":"Saud","01010101":"Gigasaud","01010201":"Brekaud","01010301":"Claymaud","01010401":"Calaud","01010501":"Ascaud","01010601":"Cresaud","01010701":"Haktora","01010801":"Shuzak","01010901":"Aoryu","01020001":"Neacle","01020101":"Histacle","01020201":"Brassacle","01020301":"Wirecle","01020401":"Rivetacle","01020501":"Gratacle","01020601":"Brebacle","01020701":"Gotsdacle","01020801":"Grentacle","01030001":"Spinata","01030101":"Pikenata","01030201":"Lacanata","01030301":"Parzanata","01030401":"Halbenata","01030501":"Berdynata","01030601":"Gungnata","01030701":"Futsnata","01030801":"Gatranata","01030901":"Gekitsnata","01040601":"Ohsobra","01040701":"Hodrisobra","01040801":"Yoakisobra","01040901":"Raikasobra","01050601":"Matohonoh","01050701":"Hadernoh","01050801":"Bragnoh","01050901":"Okanoh","01060001":"Ryo-Sabra","01060101":"Ryo-Branera","01060201":"Ryo-Basta","01060301":"Ryo-Palasra","01060401":"Ryo-Deran","01060501":"Ryo-Slasha","01060601":"Ryo-Creasabra","01060701":"Ryo-Sabed","01060801":"Ryo-Surdoh","01060901":"Ryo-Juriba","01070001":"Ryo-Dagan","01070101":"Ryo-Nafli","01070201":"Ryo-Stizashi","01070301":"Ryo-Sagazashi","01070401":"Assino-zashi","01070501":"Tsisava-zashi","01070601":"Shintsuki-zashi","01070701":"Nokoku-zashi","01070801":"Katsuno-zashi","01070901":"Gizaha-zashi","01070A01":"Togeha-zashi","01070B01":"Tamagiri-zashi","01070C01":"Ryo-Crezashi","01070D01":"Musashiji-zashi","01080601":"Ryo-Misaki","01080701":"Mijin-Misaki","01080801":"Ran-Misaki","01080901":"Fuka-Misaki","01080A01":"Yamata-Misaki","01080B01":"Shide-Misaki","01080C01":"Soryuji-Misaki","01090001":"Sabra","01090101":"Branera","01090201":"Bastara","01090301":"Palasra","01090401":"Derdira","01090501":"Falchiora","01090601":"Creasabra","01090701":"Murasamera","01090801":"Masamunera","01090901":"Kusanagira","01090A01":"SP","010A0001":"Dagan-zashi","010A0101":"Nafli-zashi","010A0201":"Stina-zashi","010A0301":"Sakano-zashi","010A0401":"Ripa-zashi","010A0501":"Sava-zashi","010A0601":"Asami-zashi","010A0701":"Mimimi-zashi","010A0801":"Shiratsuno-zashi","010A0901":"Deva-zashi","010A0A01":"Shiraha-zashi","010A0B01":"Deraga-zashi","010A0C01":"Crea-zashi","010A0D01":"Yamatoji-zashi","010B0601":"Misaki","010B0701":"Ga-Misaki","010B0801":"Giza-Misaki","010B0901":"Daiga-Misaki","010B0A01":"Zanshu-Misaki","010B0B01":"Ohga-Misaki","010B0C01":"Unryuji-Misaki","010D0001":"Beni-kunai","010D0101":"Ai-kunai","010D0201":"Hisu-kunai","010D0301":"Kou-kunai","010D0401":"Kara-kunai","010D0501":"Fuji-kunai","010D0601":"Hiken","010D0701":"Fuma-hiken","010D0801":"Kubiri-hiken","010D0901":"Shura-hiken","010D0A01":"Sanzu-hiken","010D0B01":"Asura-hiken","010D0C01":"Shidenji-hiken","010E0001":"Raihoh","010E0101":"Snihoh","010E0201":"Brahoh","010E0301":"Saiyuhoh","010E0401":"Burzaihoh","010E0501":"Falgohoh","010E0601":"Haktsurahoh","010E0701":"Kaurasuhoh","010E0801":"Kiujibahoh","010E0901":"Mizurakihoh","010F0001":"Sandanoh","010F0101":"Bradanoh","010F0201":"Ryokadanoh","010F0301":"Higredanoh","010F0401":"Anzadanoh","010F0501":"Suzakidanoh","01100001":"Alteri","01100101":"Dalteri","01100201":"Compadri","01100301":"Rikalbari","01100401":"Baybari","01100501":"Hikauri","01100601":"Hanmateri","01100701":"Roksari","01100801":"Ulteri","01100901":"Hirokteri","01100A01":"Rikauteri","01100B01":"Nasuyoteri","01100C01":"Hiryujiteri","01120601":"Kouhakanoh","01120701":"Shinhakanoh","01120801":"Raihakanoh","01120901":"Ryusaikanoh","01130001":"Ryo-Pistatore","01130101":"Ryo-Powertore","01130201":"Ryo-Ortotore","01130301":"Ryo-Louktore","01130401":"Ryo-Betatore","01130501":"Ryo-Rayratore","01130601":"Ryo-Bimtore","01130701":"Ryo-Komatore","01130801":"Ryo-Bisotore","01140001":"Pistatore","01140101":"Powertore","01140201":"Ortotore","01140301":"Louktore","01140401":"Betatore","01140501":"Rayratore","01140601":"Bimtore","01140701":"Komatore","01140801":"Bisotore","01140901":"SPGun","01150601":"Yurasogi","01150701":"Kokrosoki","01150801":"Aikasoki","01160601":"Kikami","01160701":"Ageha-kikami","01160801":"Mira-kikami","01160901":"Shi-kikami","01160A01":"Hoshi-kikami","01160B01":"Kaza-kikami","01160C01":"Shidenji-kikami","01180001":"Rodd","01180101":"Ulrod","01180201":"Rayharod","01180301":"Slyrod","01180401":"Hajirod","01180501":"Tomoirod","01180601":"Granarod","01180701":"Mayrod","01180801":"Howrod","01180901":"Halarod","01180A01":"Kazarod","01180B01":"Okarod","01180C01":"Ryuhojido","01190001":"Wandra","01190101":"Starra","01190201":"Batnara","01190301":"Septara","01190401":"Canara","01190501":"Crozara","01190601":"Cometara","01190701":"Lidra","01190801":"Majimra","01190901":"Uransara","01190A01":"Tesbra","01190B01":"Bajura","01190C01":"Granahodora","011A0001":"Nakon","011A0101":"Shibakon","011A0201":"Kusakon","011A0301":"Nahakon","011A0401":"Ryulikon","011A0501":"Ramlakon","011A0601":"Jinjin","011A0701":"Kabjinjin","011A0801":"Ogjinjin","011A0901":"Okikudohg","01010002":"Sodad","01010102":"Soda Gigassa","01010202":"Soda Brekka","01010302":"Soda Clayma","01010402":"Soda Caliba","01010502":"Soda Accas","01010602":"Soda Crea","01010702":"Soda Hazzo","01010802":"Soda Joggi","01010902":"Soda Riban","01020002":"Gudda Nukel","01020102":"Gudda Fest","01020202":"Gudda Brana","01020302":"Gudda Waya","01020402":"Gudda Ribat","01020502":"Gudda Greta","01020602":"Gudda Breba","01020702":"Gudda Godda","01020802":"Gudda Gant","01020902":"Gudda Skela","01020A02":"Gudda Hon","01020B02":"Gudda Igga","01020C02":"Gudda Las Leord","01030002":"Mukpear","01030102":"Mukuke","01030202":"Mukpat","01030302":"Mukalbe","01030402":"Mukrudi","01030502":"Mukarad","01030602":"Mugungri","01030702":"Mukfet","01030802":"Muktrand","01030902":"Mugunruk","01030A02":"Muktengek","01030B02":"Mugunburga","01030C02":"Muk Las Scorpio","01050602":"Ank Tomho","01050702":"Ank Barde","01050802":"Ank Pikor","01050902":"Ank Dedda","01050A02":"Ank Zagza","01050B02":"Ank Buti","01050C02":"Ank Las Dauras","01050D02":"Ank Foil","01060002":"Al Sevara","01060102":"Alseva Brada","01060202":"Alseva Bata","01060302":"Alseva Palassa","01060402":"Alseva Drada","01060502":"Alseva Falsan","01060602":"Alseva Cresa","01060702":"Alseva Bonga","01060802":"Alseva Borga","01060902":"Alseva Borega","01070002":"Al Daga","01070102":"Al Naf","01070202":"Aldaga Steg","01070302":"Aldaga Sank","01070402":"Aldaga Rippa","01070502":"Aldaga Sabba","01070602":"Aldaga Cresa","01080602":"Arza Breboa","01080702":"Arza Bogoda","01080802":"Arza Garbot","01090002":"Sevara","01090102":"Seva Brada","01090202":"Seva Sata","01090302":"Seva Palassa","01090402":"Seva Drada","01090502":"Seva Falsan","01090602":"Seva Cresa","01090702":"Seva Bonga","01090802":"Seva Borga","01090902":"Seva Borega","010A0002":"Daga Daga","010A0102":"Daga Naf","010A0202":"Daga Steg","010A0302":"Daga Sank","010A0402":"Daga Rippa","010A0502":"Daga Sababba","010A0602":"Daga Cresa","010B0602":"Zaks Breba","010B0702":"Zaks Bogoda","010B0802":"Zaks Gabot","010C0002":"Vi Dorre","010C0102":"Vi Budd","010C0202":"Vi Gudde","010C0302":"Vi Irra","010C0402":"Vi Orre","010C0502":"Vi Bapp","010C0602":"Vish","010C0702":"Vish Tien","010C0802":"Vish Kuseb","010C0902":"Vish Adan","010C0A02":"Vish Feara","010C0B02":"Vish Diraga","010C0C02":"Vish Las Gavrecon","010E0002":"M&A33","010E0102":"M25SE Missouri","010F0002":"Shigga Damud","010F0102":"Shigga Spud","010F0202":"Shigga Wadda","010F0302":"Shigga Bigul","010F0402":"Shigga Amza","010F0502":"Shigga Stam","010F0602":"Shigga Boma","010F0702":"Shigga Brada","010F0802":"Shigga Bines","010F0902":"Shigga Desta","010F0A02":"Shigga Baret","010F0B02":"Shigga Pakuda","010F0C02":"Shigga Las Virgo","01110602":"Gur Neda","01110702":"Gur Napam","01110802":"Gur Missal","01110902":"Gur Bazga","01110A02":"Gur Asted","01110B02":"Gur Hanab","01110C02":"Gur Las Sagitaus","01130002":"Arb Had","01130102":"Arb Pam","01130202":"Arb Oga","01130302":"Arb Roga","01130402":"Arb Biga","01130502":"Arb Rega","01130602":"Arb Magana","01130702":"Arb Biso","01130802":"Arb Boa","01140002":"B'duki Had","01140102":"B'duki Pam","01140202":"B'duki Oga","01140302":"B'duki Roga","01140402":"B'duki Be","01140502":"B'duki Re","01140602":"B'duki Magana","01140702":"B'duki Biso","01140802":"B'duki Boa","01150602":"Cubo Upinde","01150702":"Cubo Dunga","01150802":"Cubo Mamba","01150902":"Cubo Musrana","01150A02":"Cubo Tuma","01150B02":"Cubo Simba","01150C02":"Cubo Las Libra","01170002":"Maggan","01170102":"Magga Aza","01170202":"Magga Gres","01170302":"Magga Rit","01170402":"Magga Gat","01170502":"Magga Bar","01170602":"Magga S'bina","01170702":"Magga Draga","01170802":"Magga Guin","01190002":"W'ganga","01190102":"W'gasta","01190202":"W'ganba","01190302":"W'gasep","01190402":"W'gacan","01190502":"W'gacros","011B0002":"Shag Shij","011B0102":"Shag Hodda","011B0202":"Shag Hagg","011B0302":"Shag Azza","011B0402":"Shag Zazza","011B0502":"Shag Omur","011B0602":"Shag Hodogg","011B0702":"Shag Goagg","011B0802":"Shag Hejiz","01010003":"Agito Replica","01010103":"Ice Sword Lum","01010203":"Ice Sword Pi","01010303":"Ice Sword Mil","01010403":"Svaltus Sword","01010503":"Swordoc","01010603":"Hanzoc","01010703":"Hugecuttuc","01010803":"Kan Yuc","01010903":"De Ragan Slayic","01010A03":"Saudoc","01010B03":"Sodadoc","01010C03":"Soda Hazzoc","01010D03":"Chain Sword","01010E03":"Ely Sion","01010F03":"Flowen's Greatsword","01011003":"Genfu","01011103":"Caelum Fluge","01011203":"Bloody Fluge","01011303":"Dunas Fluge","01011403":"Beefslayer Rare","01011503":"Beefslayer Medium","01011603":"Beefslayer Well Done","01011703":"Souleater","01011803":"Soulbanisher","01011903":"Spintail Diska","01011A03":"Magana Slayer","01011B03":"Kokuintou Houzuki","01011C03":"Last Survivor Replica","01011D03":"Dyran Slayer","01011E03":"Dragon Slayer","01011F03":"Goof Swatter","01012003":"Soul Phoenix","01012103":"Zamba","01012203":"Excalibur","01012303":"Strong Anchor King","01012503":"Frozen Anchor King","01012803":"Milias Sword","01012903":"Milias Breaker","01012A03":"Basalaraud","01012B03":"Akatsuki Fu","01012C03":"Yonohate In","01012D03":"Akatsuki In","01012E03":"Claiomh Solais","01012F03":"Ga Vorge","01013003":"Cursed Dark Flow","01013103":"Sealed Nodachi","01013203":"Madam's Umbrella","01013303":"Madam's Parasol","01013403":"Lost Sword","01013503":"Lost Breaker","01013603":"Steel Hearts I","01013703":"Steel Hearts II","01013803":"Steel Hearts III","01013903":"Steel Hearts IV","01013A03":"Famitsu Dendo Blade","01013B03":"Tradición","01013C03":"Heart of Despair","01013D03":"Luka's Tuna","01020003":"Drill Knuckles","01020103":"Nuckluc","01020203":"Neacluc","01020303":"Gudda Nuckluc","01020403":"Gudda Brebac","01020503":"Gudda Skelac","01020603":"Gudda Honc","01020703":"Gudda Iggac","01020803":"Brebacruc","01020903":"Melan Knuckles","01020A03":"Sacred Dusters","01020B03":"Rocket Punchers","01020C03":"Sonic Knuckles","01020D03":"Puyo Pop Fists","01020E03":"Crazy Galactis","01020F03":"Fighting Beat","01021003":"Screw Gloves","01021103":"Brain Spiral","01021203":"Game Pro Knuckles","01021303":"Telltale Hearts","01021603":"Alec Punchers","01021703":"Miracle Punchers","01021803":"Steam Knuckles","01021903":"8-Ouncers","01021A03":"12-Ouncers","01021B03":"Brave Knuckles","01021C03":"God Hand","01021D03":"Degga Knuckles","01021E03":"Vermillion","01021F03":"Glorious Wings","01022003":"Mach Spinner","01022103":"Gear Experience","01022203":"Judgment Hearts","01022303":"Rin&Len Road Rollers","01022403":"Nyackles","01022503":"Polytan Knucko","01030003":"Hand Spear","01030103":"Hand Spear S","01030203":"Spearc","01030303":"Spinatac","01030403":"Mukpearc","01030503":"Mugungric","01030603":"Mugunrukuc","01030703":"Muktengekic","01030803":"Mugunburgac","01030903":"Gungnatac","01030A03":"Gekitsnatac","01030B03":"Halva Rafagga","01030C03":"Halva Tubola","01030D03":"Halva Tornado","01030E03":"Demonic Fork","01030F03":"Bardishe","01031003":"Bullet Lancer","01031103":"Tornado Stinger","01031203":"Trident Crusher","01031303":"Ubakurada Headbutt","01031503":"Cinep Nasur","01031603":"Toop Nasur","01031703":"Rep Nasur","01031803":"Black Requiem","01031903":"Longinus Lance","01031A03":"Cho Hee","01031B03":"Art Javelin","01031E03":"Chrome Spear","01031F03":"Arcato","01032003":"Deo Glaive","01032103":"Grand Chariot","01032203":"Mobius Drill","01032303":"Hemera Drill","01032403":"Lanzanata","01032503":"Strike Broom","01032603":"Zooming Scissor","01032703":"Bajunata","01032803":"Iron Lance","01032903":"Chrome Lance","01032A03":"Sweet Berry","01032B03":"Bitter Berry","01032C03":"Knight Lancer","01032D03":"Bloody Requiem","01032E03":"Regal Lancer","01032F03":"Grandia","01033003":"Knight of Ultimate","01033103":"Camembert Peel","01033203":"Teriyaki Chicken Peel","01040003":"Crea Doubles","01040103":"Carriguine-Rucar","01040203":"Double Sabic","01040303":"Sweet Deathic","01040403":"Double Agitoc","01040503":"Ragan-Ragac","01040603":"Ohsobrac","01040703":"Raikasobrac","01040803":"Vivienne","01040903":"Double Cannon","01040A03":"Girasole","01040B03":"Demolition Comet","01040C03":"Pretty Baton","01040D03":"Fraulein Rose","01040E03":"Double Saber Replica","01040F03":"Twin Brand Replica","01041003":"Stag Cutlery","01041103":"Absolute Blade","01041203":"Ten'imuso","01041303":"Kronos Keis","01041403":"Twin Blaze","01041503":"Jinrai","01041603":"Nyoibo","01041703":"Ebony Nyoibo","01041803":"Winning Apple","01041903":"Abendrot","01041A03":"Mehrennenka","01041B03":"Romulus","01041C03":"Ashviens","01041D03":"Meteor Cudgel","01041E03":"Rengokuto Rensa","01041F03":"Ultimate Chain","01042003":"Eternal Heat","01042103":"Shippudotou","01050003":"Ank Bico","01050103":"Bil De Axe","01050203":"Aksuc","01050303":"Ank Deddac","01050403":"Ank Zagzac","01050503":"Ank Butic","01050603":"Matohonoc","01050703":"Okanoc","01050803":"Roasted Rare","01050903":"Roasted Medium","01050A03":"Roasted Well Done","01050B03":"Lollipop","01050C03":"Bil De Horn Axe","01050D03":"Morat Machinas","01050E03":"Ill Gill Testament","01050F03":"Nova Crusher","01051003":"Meteor Crusher","01051103":"Svaltia Tomahawk","01051203":"Survival Slasher","01051303":"Twilight Rune","01051403":"Laia Axe","01051503":"Gaia Crusher","01051603":"True Hash","01051703":"Ank Kakka","01051903":"Eghesachs","01051A03":"Gale Bringer","01051B03":"Shadow Taker","01051C03":"Imperial Pick","01051D03":"Boost Impact","01051E03":"Gigantes Impact","01051F03":"Endoif","01060003":"Twin Harisen Fans","01060103":"Frying Pan Set","01060203":"Twin Fluorescents","01060303":"Twin Bouquets","01060403":"Del Jagnus","01060503":"Twin Sabic","01060603":"Death Dancec","01060703":"Two-Headed Ragnuc","01060803":"Grand Crosc","01060903":"Tyrant Spadac","01060A03":"Ryo-Sabrac","01060B03":"Al Sevac","01060C03":"Ryo-Sabedoc","01060D03":"Tiga De Regac","01060E03":"T. Durandal Replica","01060F03":"Dual DB's Swords","01061003":"Sangeyasha","01061103":"Setsuko's Skillet Set","01061203":"Alsevacuc","01061303":"Twin Beefedge R","01061403":"Twin Beefedge M","01061503":"Twin Beefedge W","01061603":"Twin Cannon","01061703":"Twin Distortion","01061803":"Hyakka Ryouran","01061903":"Ameno Murakumo","01061A03":"Delnadiblades","01061B03":"Elysions","01061C03":"Lambda Excalibur","01061D03":"World of Guardians","01061E03":"Eternal Dimension","01061F03":"Demon's Devastation","01062003":"Bloody Mari","01062103":"Ignis","01062203":"Kansho-Bakuya","01062303":"Miku's T. Leek Sabers","01062403":"Ikotenyoku","01062603":"Gemini Star","01062703":"Twin Clear Saber","01062803":"Twin Störmer","01062903":"Twin Arca","01062A03":"Infinite Sabers","01062B03":"Twin Curtana","01062C03":"Twin Dil-Edge","01062D03":"Red Twin Saber","01062E03":"True Orochi Agito","01062F03":"T. Magatatara Bu","01063003":"T. Magatatara Ryu","01063103":"T. Magatatara Zaku","01063203":"T. Magatatara Ko","01063303":"Ken'ei","01063403":"Esperanza","01063503":"Astral Blaze I","01063603":"Astral Blaze II","01063703":"Astral Blaze III","01063803":"Dios Despertar","01063903":"Yaoroz Blade","01063A03":"Game Pro Twin Saber","01070003":"Dagger Of Serafi","01070103":"Twin Daggac","01070203":"Ryo-Dagac","01070303":"Shintsuki-zashic","01070403":"Gizaha-zashic","01070503":"Togeha-zashic","01070603":"Tamagiri-zashic","01070703":"Al Dagac","01070803":"Dual Streac","01070903":"Rappy Tippies","01070A03":"Al Tippies","01070B03":"Amure Tippies","01070C03":"Twin Diska","01070D03":"Double Slasher","01070E03":"Cross Scar","01070F03":"Lavis Blades","01071003":"Twin Kamui","01071103":"Assassin Cross","01071203":"Blitz Slugger","01071303":"Brandish","01071403":"Saika Hyori","01071503":"Tsumikiri-Hyori","01071603":"Edge Quolia","01071703":"Play Blu Edge","01071903":"Twin Tonfa","01071A03":"Twin Rage","01071B03":"Featherhands","01071C03":"Hollow Gimlet","01071D03":"Alam Bangler","01071E03":"Kisana Bangler","01071F03":"Ravangler","01072003":"S-Beat Blades","01072103":"S-Gold Blades","01072203":"Floating Edges","01072303":"Nightmare Blood","01072403":"Twin Reaping","01072503":"Sacrificial Daggers","01072603":"Nanoblast Scythes","01080003":"Twin Bear Claws","01080103":"Twin Kitty Claws","01080203":"Twin Snowy Claws","01080303":"Vahra Claws","01080403":"Ryo-Misakic","01080503":"Fuka-Misakic","01080603":"Yamata-Misakic","01080703":"Shide-Misakic","01080803":"Arza Breboac","01080903":"Twin Falclaws","01080A03":"Twin Neiclaws","01080B03":"Daylight Scar","01080C03":"Vanda Claws","01080D03":"Twin Photon Claws","01080E03":"Twin Silence Claws","01080F03":"T. Genuine Neiclaws","01081003":"Twin Booma Claws","01081103":"T. Go Booma Claws","01081203":"T. Jigo Booma Claws","01081303":"Nightmare Dust","01081403":"Phantom Mist","01081503":"Morning Glory","01081603":"Nano Shark Puppets","01081703":"Dual 'Ntar Claws","01081803":"Twin Diabolic","01081903":"Dual Phantasma","01081A03":"Twin Phyteuma","01081B03":"Twin Impact Claws","01081C03":"Heart of Poumn","01081D03":"Pan Arms Blades","01081E03":"Assassin Traitor","01081F03":"Twin Gabridant","01082003":"Gleaming Punishment","01082103":"White Claws","01090003":"Harisen Battle Fan","01090103":"Frying Pan","01090203":"Fluorescent Bulb","01090303":"Bouquet","01090403":"Deljabaner","01090503":"Sabic","01090603":"Jitseec","01090703":"Crimsic","01090803":"Blackheartic","01090903":"Apocalypsic","01090A03":"Sabrac","01090B03":"Sevarac","01090C03":"Murasamerac","01090D03":"Durandal Replica","01090E03":"DB's Sword","01090F03":"Yasha","01091003":"Tiga Ragac","01091103":"Setsuko's Skillet","01091203":"Sevacuc","01091303":"Beefedge Rare","01091403":"Beefedge Medium","01091503":"Beefedge Well Done","01091603":"Lavis Cannon","01091703":"Elecdistortion","01091803":"Gekkavijin","01091903":"Shippujinlai","01091A03":"Sange","01091B03":"Kusanagi","01091C03":"Delnadiblade","01091D03":"Elysion","01091E03":"Lambdacalibre","01091F03":"Excalibre","01092003":"Holy Elsydeon","01092103":"Demonic Laevateinn","01092203":"Innocent Mari","01092303":"Exam","01092403":"Rengokuto Ensa","01092503":"Rengokuto Guren","01092603":"Valkyrian Spear","01092703":"Miku's Leek Saber","01092803":"Furious Marshmallow","01092903":"Kotetsu","01092A03":"Wing Saber","01092B03":"Wing Sparda","01092E03":"Brightstar","01092F03":"Eclipstar","01093003":"Clear Saber","01093103":"Störmer","01093203":"Arca Saber","01093303":"Zero Saber","01093403":"Curtana","01093503":"Dilnazen Edge","01093603":"Axeon","01093703":"Lord Axeon","01093803":"Emperor Axeon","01093903":"Karakasa Jikomi","01093A03":"Bangasa Jikomi","01093B03":"Red Saber","01093C03":"True Agito","01093D03":"Magatatara Bu","01093E03":"Magatatara Ryu","01093F03":"Magatatara Zaku","01094003":"Magatatara Ko","01094103":"Demonic Muramasa","01094203":"Demonic Shura","01094303":"Blade Flow","01094403":"Bloody Flow","01094503":"Ambición","01094603":"Traición","01094703":"Skia Blade I","01094803":"Skia Blade II","01094903":"Skia Blade III","01094A03":"Cursed Satanás","01094B03":"Divine Kamui","010A0003":"Halp Serafi","010A0103":"Daggac","010A0203":"Dagan-zashic","010A0303":"Asami-zashic","010A0403":"Deva-zashic","010A0503":"Shiraha-zashic","010A0603":"Deraga-zashic","010A0703":"Daga Dagac","010A0803":"Rapid Streac","010A0903":"Rappy Tip","010A0A03":"Al Tip","010A0B03":"Amure Tip","010A0C03":"Diska","010A0D03":"Diska Slasher","010A0E03":"Diska Cyclone","010A0F03":"Kamui","010A1003":"Assassin Dagger","010A1103":"Spike Slugger","010A1203":"Saika-Omote","010A1303":"Tsumikiri-Omote","010A1403":"Al Curare","010A1503":"Crutch","010A1703":"Tonfa","010A1803":"Rage Tonfa","010A1903":"Featherhand","010A1A03":"Gimlet","010A1B03":"Alam Bangle","010A1C03":"Kisana Bangle","010A1D03":"Ravangle","010A1E03":"Lavis Dagger","010A1F03":"S-Beat Dagger","010A2003":"S-Gold Dagger","010A2103":"Floating Dagger","010A2203":"Blood Edge","010A2303":"Reaping Stinger","010A2403":"Gilgamesh","010A2503":"Nanoblast Edge","010A2603":"Colonel Stick M","010A2703":"Dyla Blade","010B0003":"Misakic","010B0103":"Daiga-Misakic","010B0203":"Zanshu-Misakic","010B0303":"Ohga-Misakic","010B0403":"Zaks Brebac","010B0503":"Falclaw","010B0603":"Neiclaw","010B0703":"Vanda Claw","010B0803":"Photon Claw","010B0903":"Silence Claw","010B0A03":"Genuine Neiclaw","010B0B03":"Booma Claw","010B0C03":"Go Booma Claw","010B0D03":"Jigo Booma Claw","010B0E03":"Evil Fang","010B0F03":"Fenrir","010B1003":"Monster Killer","010B1103":"Shark Puppet","010B1203":"Drago Puppet","010B1303":"Faz'ntar Head","010B1403":"Seg'ntar Head","010B1503":"Diabolic Gauntlet","010B1603":"Phantasma Gauntlet","010B1703":"Phyteuma","010B1803":"Impact Claw","010B1903":"Saint Alys","010B1A03":"Migium Claw","010B1B03":"Assassin Claw","010B1C03":"Gabridant","010B1D03":"Gleaming Trickster","010B1E03":"Gigadrill","010B1F03":"Strong Anchor Hook","010C0003":"Vishic","010C0103":"Vish Adac","010C0203":"Vish Ferac","010C0303":"Vish Diragac","010C0403":"Vi Buc","010C0503":"Splac","010C0603":"Sonic Splendoc","010C0703":"Amore Rose","010C0803":"Gigas Spinner","010C0903":"Accordion Whip","010C0A03":"Ophidian Medusa","010C0B03":"Ouroboros","010C0C03":"Griena Cracker","010C0D03":"Vitace Reacher","010C0E03":"Big Fisher","010C0F03":"Dream Fisher","010C1103":"Alte Murakumo","010C1203":"Silver Cranial","010C1303":"Golden Skeletos","010C1403":"Gray Whip","010C1503":"Thorny Inferno","010C1603":"Thorny Purgatorio","010C1703":"Thorny Paradiso","010D0003":"Hikec","010D0103":"Shura-hikec","010D0203":"Sanzu-hikec","010D0303":"Asura-hikec","010D0403":"Kunahic","010D0503":"Rappy Fan","010D0603":"Blitz Gazer","010D0703":"Al Rappy Fan","010D0803":"Amure Rappy Fan","010D0903":"Catastrophe","010D0A03":"Divine Breath","010D0B03":"Sylpheed","010D0C03":"Nagesen","010D0D03":"Quint Dependence","010D0E03":"Spicy Pizza Slicer","010D0F03":"Cheese Pizza Slicer","010D1003":"Special Pizza Slicer","010D1103":"Uchi-wa","010D1303":"Tri Magenta","010D1403":"Rengoku-hiken","010D1503":"Hiken-kamaitachi","010D1603":"Air Slicer","010D1703":"Deo Slicer","010D1803":"Maisen","010D1903":"Miyabisen","010D1A03":"Star Slicer","010D1B03":"Starfish Slicer","010D1C03":"Sea Star Slicer","010D1D03":"Kouga Shuriken","010D1E03":"Fuuma Shuriken","010D1F03":"Tup Yupke","010D2003":"Rep Yupke","010D2103":"Bashousehn","010D2203":"Furinkazan","010D2303":"Dragonic Edge","010D2403":"Gurren Boomerang","010E0003":"Riflic","010E0103":"Assassic","010E0203":"Blackbullic","010E0303":"Rattlesnac","010E0403":"Killer Elic","010E0503":"Raihoc","010E0603":"Haktsurahoc","010E0703":"Mizurakihoc","010E0803":"Edel Fusil","010E0903":"Holy Ray","010E0A03":"Black Meteora","010E0B03":"White Meteora","010E0C03":"Crimson Nova","010E0D03":"Bringer Rifle","010E0E03":"Skull Sorcerer","010E0F03":"Rebellion","010E1003":"Black Rebellion","010E1103":"Frost Shot","010E1203":"Yasminkov 3000","010E1303":"Gallian","010E1403":"Maverick Rifle","010E1503":"Harpoon Rifle","010E1603":"Miku's Leek Rifle","010E1803":"Enfield","010E1903":"Metford","010E1A03":"M&A33","010E1B03":"Missouri RX4","010E1C03":"Missouri M25SE","010E1D03":"Rouge Burst","010E1E03":"Blue Burst","010E1F03":"Meteor Rouge","010E2003":"Anti-Android Rifle","010E2103":"Edge Blazer","010E2203":"Commando Blazer","010E2303":"Cluster Sword Rifle","010E2403":"Darkness Ray","010E2503":"Astral Riser","010F0003":"Shigga Damduc","010F0103":"Shigga Bomac","010F0203":"Shigga Destac","010F0303":"Shigga Barec","010F0403":"Shigga Pakudac","010F0503":"Sandanoc","010F0603":"Van Brella","010F0703":"Madam Brella","010F0803":"Spread Needle","010F0903":"Final Impact","010F0A03":"Rumbling May","010F0B03":"Splash Falz","010F0C03":"Steam Burst","010F0D03":"Missouri S012","010F0F03":"Liese Garland","010F1003":"Garland","010F1103":"Heimdall","010F1203":"Curse Answerer","010F1303":"Adrastea","010F1403":"Nemesis","010F1503":"Gronas","010F1603":"Lampas","010F1703":"Hydro Gatlas","010F1803":"Gatlas Noir","010F1903":"Dark Meteor Shot","010F1A03":"Evil Meteor Shot","010F1B03":"Yasminkov 4000X","010F1C03":"Eternity Gazer","01100003":"Kohibumiteri","01100103":"Tengoh Bow","01100203":"Alteric","01100303":"Hanmateric","01100403":"Hirokteric","01100503":"Rikauteric","01100603":"Nasuyoteric","01100703":"Longboc","01100803":"Edel Arrow","01100903":"Velos Escudo","01100A03":"Vapas Shooter","01100B03":"Poron","01100C03":"Poron Poron","01100D03":"Southern Cross","01100E03":"Rygutass Storm","01100F03":"Crimson Flare","01101003":"Lavis Arrow","01101203":"Hello Polty","01101303":"Radius Arca","01101403":"Arpadora","01101503":"Gigas Arrow","01101603":"Meteos Arrow","01101703":"Artifact","01101803":"Benedict","01101903":"Divine Raikou","01110003":"Robopitch Grenade","01110103":"Song for Death","01110203":"Gur Nedac","01110303":"Gur Bazgac","01110403":"Gur Astec","01110503":"Gur Hanabic","01110603":"Blanc Grenadoc","01110703":"Koltova Gun","01110803":"Heart Teapot","01110903":"Tippo Nazra","01110A03":"Tippo Dogma","01110B03":"Inferno Bazooka","01110C03":"Zoal Head","01110D03":"Bil De Head","01110E03":"Reol Variant","01110F03":"Massacre Bunker","01111003":"Panzer Faust","01111103":"Rappy Barrel","01111203":"Rappy Barrel G","01111303":"Rappy Barrel EX","01111403":"Lancaar","01111503":"Dark Meteor","01111703":"Pinky Shooter","01111803":"Cutie Shooter","01111903":"Grinna Grenade","01111A03":"Octo Bazooka","01111B03":"Garanz Launcher","01111C03":"Baranz Launcher","01111D03":"Belra Cannon","01111E03":"Indi Cannon","01111F03":"Shooting Drive","01112003":"SSPN Launcher","01112103":"Mr. TV","01112203":"Casko Launcher","01112303":"Puyo Pop Cannon","01112403":"Polytan Barrel Cannon","01120003":"Degahna Cannon","01120103":"Laser Cannoc","01120203":"Meteor Cannoc","01120303":"Needle Cannoc","01120403":"Love Infernoc","01120503":"Kouhakanoc","01120603":"Ryusaikanoc","01120703":"Nug-2000 Bazooka","01120803":"Laser Pannon","01120903":"Heavy Punisher","01120A03":"TOXIC Cannon","01120B03":"Voltech Breath","01120C03":"Gui Ghu Laser","01120D03":"Maser Beam","01120F03":"Chaos Cannon","01121003":"Tartaros Cannon","01121103":"Verethragna","01121203":"Crimson Rafale","01121303":"Verethra Weapon","01121403":"Bruno Vento","01121503":"Turbulence Cannon","01121603":"Bionic Edge","01121703":"Berry Ice Beam","01121803":"Mellow Ice Beam","01121903":"Guilty Light","01121A03":"Red Scorpio","01121B03":"Combat Cannon","01121C03":"Satellite Starmine","01121D03":"Satellite Ring","01130003":"Twin Real Handguns","01130103":"Twin Real H.guns G","01130203":"Twin Handguc","01130303":"Bulletmastric","01130403":"Hyper Vipric","01130503":"Twin Tornadoc","01130603":"Battlestoppric","01130703":"Ryo-Pistatorec","01130803":"Arb Hadoc","01130903":"Ryo-Bimtorec","01130A03":"Arb Maganac","01130B03":"Twin Varista","01130C03":"Twin Ruby Bullets","01130D03":"Guld-Milla","01130E03":"Tension Blasters","01130F03":"Samba Maracas","01131003":"Twin Glashers","01131103":"Pandora Extreme","01131203":"T. Yasminkov 2000H","01131303":"Twin Egg Blasters","01131403":"Dual Mistilteinn","01131503":"T. Sand Rappy Guns","01131603":"Kanon Quolia","01131803":"H44 Missouri T","01131903":"H10 Missouri T","01131A03":"Infinite Blasters","01131B03":"T. Heaven Punishers","01131C03":"Twin Ancient Sights","01131D03":"Pure Pure Heart Guns","01131E03":"Dbl. Strong Cannon","01131F03":"Holy Kagutsuchi","01140003":"Real Hand Gun","01140103":"Real Hand Gun G","01140203":"Handguc","01140303":"Beamguc","01140403":"Vipric","01140503":"Stormic","01140603":"De Ragnuc","01140703":"Pistatorec","01140803":"B'duki Hadoc","01140903":"Bimtorec","01140A03":"B'duki Maganac","01140B03":"Varista","01140C03":"Guld","01140D03":"Ruby Bullet","01140E03":"Milla","01140F03":"Tension Blaster","01141003":"Glasher","01141103":"Peacemaker","01141203":"Yasminkov 2000H","01141303":"Egg Blaster","01141403":"Ma'dan Mistilteinn","01141503":"Sand Rappy Gun","01141603":"El Curare","01141703":"Queen Berry","01141803":"B-84","01141903":"Missouri H44","01141A03":"Missouri H10","01141B03":"Zero Blaster","01141C03":"Heaven Punisher","01141D03":"Ancient Sight","01141E03":"Pure Heart Gun","01141F03":"Strong Cannon","01142003":"Divine Homura","01142103":"Divine Mikoto","01150003":"Cubo Upindec","01150103":"Cubo Musranac","01150203":"Cubo Tumac","01150303":"Cubo Simbac","01150403":"Yurasogic","01150503":"Drill Launcher","01150603":"Din De Bel","01150703":"Kaiser Viera","01150803":"De Golus Bow","01150903":"Sand Rappy Bow","01150A03":"Queen Viera","01150B03":"Needle Spinner","01150C03":"N-Tathlam","01150D03":"Parpua","01150E03":"Skull Cross","01150F03":"Skull Ankh","01151003":"Skull Arb","01151103":"Velos Rosso","01151203":"Diabolic Cross","01151303":"Axeon Cross","01151403":"Lord Axeon Cross","01151503":"Emperor Axeon Cross","01151603":"Karakasa Jikomi Gun","01151703":"Bangasa Jikomi Gun","01151803":"Goodbye Naval","01151903":"Evil Exaim","01151A03":"V. Jump Baretta","01160003":"Kikamic","01160103":"Shi-kikamic","01160203":"Hoshi-kikamic","01160303":"Kaza-kikamic","01160403":"Fantec","01160503":"Cadianna","01160603":"Primera Fiore","01160703":"Sayo-chan's Banisher","01160803":"The Tarot","01160903":"Dream Master","01160A03":"Talis","01160B03":"Angelic Breath","01160C03":"Seimei-kikami","01160D03":"Onmyou-kikami","01160E03":"Seirei-kikami","01160F03":"Gal Wind Burst","01161003":"Redria Card","01161103":"Oran Card","01161203":"Yellowboze Card","01161303":"Greenill Card","01161403":"Viridia Card","01161503":"Skyly Card","01161603":"Bluefull Card","01161703":"Purplenum Card","01161803":"Whitill Card","01161903":"Pinkal Card","01161A03":"Mirage Crusade","01170003":"Machineguc","01170103":"Beam Vulcanic","01170203":"Muzzlefevic","01170303":"Bulletdancic","01170403":"Deathraic","01170503":"Maggac","01170603":"Magga S'binac","01170703":"Germinus Ganuc","01170803":"H&K 38 Combat Sp.","01170903":"Magana Revolta","01170A03":"Avenger","01170B03":"Yasminkov 9000","01170C03":"Yasmi. 9000 Ultra","01170D03":"Missouri M13","01170E03":"Black Darkness","01170F03":"Puyo Pop Fever Gun","01171103":"Blackhawk","01171203":"Grifone","01171303":"Alterakazuchi Gun","01171403":"Grinna Bete Buster","01171503":"Grinna Bete Gun","01171603":"Ketchup Gun","01171703":"Mustard Gun","01171803":"Strike Raider","01171903":"Psychogun","01171A03":"Megaphone","01171B03":"Gigaphone","01171C03":"Blitz Fender","01171D03":"Final Fender","01180003":"Pumpkinhead","01180103":"Gaozoran Rod","01180203":"Psycho Wand","01180303":"Rodoc","01180403":"Granarodoc","01180503":"Halarodoc","01180603":"Kazarodoc","01180703":"Okarodoc","01180803":"Roc","01180903":"Rutsularod","01180A03":"Dallgunrod","01180B03":"Rabbit Wand","01180C03":"Chao Staff","01180D03":"Caduceus","01180E03":"Pakupaku Branch","01180F03":"Sorcerer Rod","01181003":"Plantain Leaf","01181103":"Gravidion","01181203":"Satellite Riser","01181303":"Clarita Visas I","01181403":"Clarita Visas II","01181503":"Clarita Visas III","01181603":"Clarita Visas IV","01181703":"Bil De Vear Rod","01181803":"Mr. Ecoeco Stick","01181B03":"Crumhorne","01181C03":"Salvador","01181D03":"Sasarai","01181E03":"Witch's Broom","01181F03":"Goth Parasol","01182003":"Imperial Rod","01182103":"Crescent Cast","01182203":"Komazli Rod","01182303":"Calamity Soul","01182403":"White Disaster","01182503":"Mirage Storm","01182603":"Archservant","01182703":"Ancient Starlord","01182803":"Biwa-hoshi","01182903":"Biwa Rock","01182A03":"Liberación","01182B03":"Elección","01182C03":"Divine Amaterasu","01182D03":"Eternal Psychodrive","01190503":"Magical Wand","01190603":"Wandoc","01190703":"Wandrac","01190803":"Cometarac","01190903":"Uranusarac","01190A03":"Tesbrac","01190B03":"Bajurac","01190C03":"Prestoc","01190D03":"Granahodorac","01190E03":"W'gangac","01190F03":"Papillion Dance","01191003":"Papillion Ciel","01191103":"Beefkebob Rare","01191203":"Beefkebob Medium","01191303":"Beefkebob Well Done","01191403":"Twinkle Star","01191503":"Motav Prophecy","01191603":"Magic Focus","01191703":"Inquisitor","01191803":"Rykros Staff","01191903":"Rykros Baton","01191A03":"Rykros Scepter","01191B03":"Konsaikon","01191C03":"Ragan Head","01191D03":"Miku's Leek Wand","01191E03":"Exorcism","01192103":"Evil Curst","01192203":"Windmill","01192303":"Zero Cane","01192403":"Magi Circuit","01192503":"Magi Processor","01192603":"Rose Quartz","01192703":"Diopside","01192803":"Cursed Barbatos","01192903":"Divine Tsukuyomi","01192A03":"Divine Uzume","01192B03":"Colonel Stick T","01192C03":"Dengeki Master","011A0003":"Pitoc","011A0103":"Pegic","011A0203":"Doric","011A0303":"Conic","011A0403":"Delpic","011A0503":"Shato","011A0603":"Pushan","011A0703":"Koncuc","011A0803":"Dadajinjic","011A0903":"Pannon Madog","011A0A03":"Koltova Madog","011A0B03":"Lunga Madog","011A0C03":"Kakwane Madog","011A0D03":"Rappy Madog","011A0E03":"Lukmin","011A0F03":"Magadoog","011A1003":"Polytan","011A1103":"NiGHTSdoog","011A1203":"Alchemist Shadow","011A1303":"Phantasy Burger","011A1403":"Dol Vaverg","011A1503":"Ochakendoog","011A1703":"Wyn-R","011A1803":"Wyn-B","011A1903":"Wyn-W","011A1A03":"Wyn-G","011A1B03":"Wyn-P","011A1C03":"Sig-R","011A1D03":"Sig-B","011A1E03":"Sig-Y","011A1F03":"Sig-G","011A2003":"Sig-P","011A2103":"Rappy Amure Madog","011A2203":"Rappy Latan Madog","011A2303":"Rappy Paska Madog","011A2403":"Rappy Noel Madog","011A2503":"Jaggo Madog","011A2603":"Jaggo Sonichi Madog","011A2703":"Jaggo Acte Madog","011A2803":"Jaggo Amure Madog","011A2903":"Parum Madog","011A2A03":"Neudaiz Madog","011A2B03":"Moatoob Madog","011A2C03":"Sunriser","011B0003":"Rogadukuc","011B0103":"Graldikuc","011B0203":"Ebrozikuc","011B0303":"Fraudukuc","011B0403":"Elsralac","011B0503":"Preta","011B0603":"Sonichi","011B0703":"Shaguc","011B0803":"Shag Hoc","011B0903":"Mark III","011B0A03":"Master System","011B0B03":"Genesis","011B0C03":"Sega Saturn","011B0D03":"Dreamcast","011B0E03":"Opaopa","011B0F03":"PS Magazine R-Mag","011B1003":"Eye of Rykros","011B1103":"490 Ossoria Shag","011B1203":"Parda Shag","011B1303":"Cheese Shag","011B1503":"Ansul-W","011B1603":"Ansul-R","011B1703":"Ansul-Y","011B1803":"Ansul-B","011B1903":"Ansul-G","011B1A03":"Peoth-G","011B1B03":"Peoth-R","011B1C03":"Peoth-B","011B1D03":"Peoth-Y","011B1E03":"Peoth-P","011B1F03":"Teroo-G","011B2003":"Teroo-R","011B2103":"Teroo-B","011B2203":"Teroo-Y","011B2303":"Teroo-P","011B2403":"Hagal-R","011B2503":"Hagal-B","011B2603":"Hagal-Y","011B2703":"Hagal-G","011B2803":"Hagal-P","011B2903":"Landale Shag","011B2A03":"Elenor","011B2B03":"Clad 6 Shag","011B2C03":"Striker Shag","011B2D03":"Dark Falz Dust","011C0003":"Delnadi Shield","011C0103":"Impasse","011C0203":"Kazami Bracer","011C0303":"Denish Mari","011C0403":"Victory","011C0503":"Red Ring","011C0603":"Blue Ring","011C0703":"Yellow Ring","011C0803":"Orange Ring","011C0903":"White Ring","011C0A03":"Purple Ring","011C0B03":"Green Ring","011C0C03":"Trinity Bash","011C0D03":"Hama Bracer","011C0E03":"Valkyrian Shield","011C0F03":"Spicy Pizza Shield","011C1003":"Cheese Pizza Shield","011C1103":"Pizza Hut D. Box","011C1203":"Iron Wall Famitsu","011C1303":"Wing Skood","011C1603":"Scarred Tatami","011C1703":"Black Shield","011C1803":"Chrome Shield","011C1903":"Vanguard","011C1A03":"Ajax","011C1B03":"Rupika","011C1C03":"Flowen's Shield","011C1D03":"Spirit Garment","011C1E03":"Hex Guard","011C1F03":"Tri-Field","011C2003":"Clearstill","011C2103":"Tearstill","011C2203":"Dyla Defenser","04010000":"Grand Crusher","04010100":"Gravity Break","04010200":"Spinning Break","04010400":"Tornado Break","04020000":"Bogga Danga","04020100":"Ikku Hikku","04020200":"Bogga Zubba","04020300":"Bogga Ranpa","04020400":"Bogga Robado","04030000":"Dus Daggas","04030100":"Dus Skadd","04030200":"Dus Majarra","04030400":"Dus Robado","04040000":"Spiral Dance","04040100":"Absolute Dance","04040200":"Tornado Dance","04040300":"Cyclone Dance","04040400":"Gravity Dance","04050000":"Anga Grudda","04050100":"Anga Redda","04050200":"Anga Dugrega","04050400":"Anga Jabroga","04060000":"Splendor Crush","04060100":"Assault Crush","04060200":"Cross Hurricane","04060300":"Blade Destruction","04060600":"Rising Crush","04070000":"Moubu Seiren-zan","04070100":"Renga Chujin-shou","04070200":"Soujin Ranbu-sho","04070400":"Renkai Buyou-zan","04070600":"Hishou Jinren-zan","04080000":"Bukuu Rensen-ga","04080100":"Renzan Seidan-ga","04080200":"Chueiji Tosshin","04080300":"Sougacho Sekka","04080600":"Rensan Senshou-ga","04090000":"Gravity Strike","04090100":"Spinning Strike","04090200":"Infinite Storm","04090600":"Rising Strike","040A0000":"Buten Shuren-zan","040A0100":"Hikai Shuha-zan","040A0200":"Shisoku Tenkai-zan","040A0600":"Shunbu Shouren-zan","040B0100":"Shousen Totsuzan-ga","040B0200":"Senten Kanzan-ga","040B0300":"Shusou Retsuzan-ga","040B0400":"Bukuh Saien-zan","040C0000":"Vivi Danga","040C0100":"Vivi Dezza","040C0400":"Vissi Grudda","040D0000":"Choto Kantsu-jin","040D0100":"Chikki Kyoren-jin","040D0200":"Retsuzan Souhi-jin","040D0400":"Rekku Chouhi-jin","05010000":"Power Shoot","05010100":"Hit Shoot","05010200":"Long-Range Shoot","05010300":"Save Shoot","05010400":"Buster Shoot","05020000":"Barada Powga","05020100":"Barada Higga","05020200":"Barada Longa","05020300":"Barada Saga","05020400":"Barada Maga","05030000":"Rikisei-sou","05030100":"Kyusei-sou","05030200":"Chousei-sou","05030300":"Yuhsei-sou","05030400":"Zokusei-sou","05040000":"Boma Powga","05040100":"Boma Higga","05040200":"Boma Longa","05040300":"Boma Saga","05040400":"Boma Banga","05050000":"Power Prism","05050100":"Hit Prism","05050200":"Long-Range Prism","05050300":"Save Prism","05050400":"Buster Prism","05060000":"Power Bullets","05060100":"Hit Bullets","05060200":"Long-Range Bullets","05060300":"Save Bullets","05060400":"Elemental Bullets","05070000":"Power Shot","05070100":"Hit Shot","05070200":"Long-Range Shot","05070300":"Save Shot","05070400":"Elemental Shot","05080000":"Yak Powga","05080100":"Yak Higga","05080200":"Yak Longa","05080300":"Yak Saga","05080400":"Yak Zakkenga","05090000":"Rikisei-shiki","05090100":"Kyuusei-shiki","05090200":"Chousei-shiki","05090300":"Yuhsei-shiki","05090400":"Zokusei-shiki","050A0000":"Power Fever","050A0100":"Hit Fever","050A0200":"Long-Range Fever","050A0300":"Save Fever","050A0400":"Meseta Fever","06010000":"Foie","06010100":"Rafoie","06010200":"Damfoie","06010300":"Gifoie","06010400":"Shifta","06010500":"Jellen","06010600":"Foverse","06020000":"Barta","06020100":"Rabarta","06020200":"Dambarta","06020300":"Gibarta","06020400":"Deband","06020500":"Zalure","06020600":"Sabarta","06030000":"Zonde","06030100":"Razonde","06030200":"Gizonde","06030300":"Noszonde","06030400":"Sazonde","06040000":"Diga","06040100":"Radiga","06040200":"Damdiga","06040300":"Gidiga","06040400":"Nosdiga","06040500":"Diverse","06050000":"Resta","06050100":"Anti","06050200":"Grants","06050300":"Damgrants","06050400":"Nagrants","06060000":"Megid","06060100":"Ramegid","06060200":"Dammegid","06060300":"Nosmegid","06060400":"Megiverse","06060500":"Samegid","06070000":"Attack","06070200":"Set","06070300":"Bomb","06070800":"Remove Goggles","06070900":"Cook","06070A00":"Smack","06070B00":"Winner!","06070C00":"Slash","06070D00":"Flail","06070E00":"Incinerate","06070F00":"Roast","06071000":"Raw","06071100":"Roar","06071200":"Dig","06071300":"Perform","06071400":"Charge Shot","06071500":"Eat","06071600":"Chop","06071700":"Bite","06071800":"Charge","06071900":"Slash","06071A00":"Shoot","06071B00":"Miku Maul","06071C00":"Crush","06071D00":"Blast","03010000":"Monomate","03010100":"Dimate","03010200":"Trimate","03010300":"Star Atomizer","03010600":"Sol Atomizer","03010700":"Moon Atomizer","03010900":"Scape Doll","03010A00":"Shiftaride","03010B00":"Debanride","03030000":"Maple CalorieMate","03040000":"Weap. Badge: Iron","03040100":"Weap. Badge: Bronze","03040200":"Weap. Badge: Silver","03040300":"Weap. Badge: Gold","03040400":"Weap. Badge: Plat.","03040500":"Heart Key Spellstone","03040600":"Iritista Spellstone","03040700":"Blood Moon Sp.stone","03040800":"Phantomite Sp.stone","03040900":"Rising Sun Sp.stone","03040A00":"Photon Drop","03040B00":"Photon Crystal","03040C00":"Photon Sphere","03040D00":"Photon Booster","03040E00":"Photon Code","03040F00":"PA Fragment","03041000":"Yellow Ticket","03041100":"Red Ticket","03041200":"Black Ticket","03041300":"Green Ticket","03041400":"Blue Ticket","03041500":"Special Ticket C","03041600":"Special Ticket B","03041700":"Special Ticket A","03041800":"Special Ticket S","03041900":"Special Ticket EX","03041A00":"Famitsu Ticket","03041B00":"Dengeki Ticket","03041C00":"Jump Ticket","03041D00":"Connect!On Ticket","03041E00":"Gemaga Ticket","03041F00":"V Jump Ticket","03042000":"Meseta Card","03042100":"Guardians Badge","03042200":"Little Wing Badge","03042300":"Fun Coupon","03042400":"Special Badge","03042500":"Phantasy Star Badge","03042600":"Wings Medal C","03042700":"Wings Medal A","03042800":"Extend Fragment","03042900":"Maximum Ticket C","03042A00":"Maximum Ticket B","03042B00":"Maximum Ticket A","03042C00":"Maximum Ticket S","03042D00":"Maximum Ticket ∞","03042E00":"Ult. Fun Cpn.","03042F00":"Light Fest. Stamp","03043000":"R. Lucky Feather","03043100":"CalorieMate Ticket","03043200":"Kentucky Ticket","03043300":"Famitsu Ticket ∞","03043400":"Gemaga Ticket ∞","03043500":"Guardians Ticket","03043600":"Little Wing Ticket","03043700":"Hunters Ticket","03043800":"Treasure Element","03043900":"Infinity Element","03043A00":"Grand Prix Ticket","03043B00":"Infinite Star Sp.st.","09010000":"Braves Jacket","09010100":"Seyagya Vest","09010200":"Gojgoj Vest","09010300":"Innocent Jacket","09010400":"Necnec Vest","09010500":"Speeders Jersey","09010600":"AMF Army Jacket","09010700":"Braves Coat","09010800":"Nobles Long Coat","09010900":"Wakakusa Vest","09010A00":"Kusatarika Vest","09010B00":"Flaxo Jacket","09010C00":"Classica Shirt","09010D00":"Vigor Coat","09010E00":"Roar Roars Vest","09010F00":"Boaboa Vest","09011000":"Braves Jacket","09011100":"Seyagya Vest","09011200":"Gojgoj Tunic","09011300":"Guardless Jacket","09011400":"Phanis Tunic","09011500":"Classica Tunic","09011600":"Karawai One-Piece","09011700":"Smartia Shirt","09011800":"Pritia One-Piece","09011900":"AMF Army Jacket","09011A00":"Flaxo Jacket","09011B00":"Yorokatabra Armor","09011C00":"Boaboa Vest","09011D00":"Bunbun Vest","09011E00":"Bombom Smock","09011F00":"Phasnis Vest","09012000":"Goshkaria Top","09012100":"Storia Vest","09012200":"Fujifiji Vest","09012300":"Kohzue Jacket","09012400":"Kabgara Dougi","09012500":"SPF Top","09012600":"Waiwad Vest","09012700":"HUmar Top","09012800":"RAmar Jacket","09012900":"Swimwear Top","09012A00":"Hanaura Top","09012B00":"Frauna Jacket","09012C00":"Fujifiji Top","09012D00":"Storia Jacket","09012E00":"Vatavara Vest","09012F00":"HUnewearl Top","09013000":"FOnewearl Top","09013100":"RAmarl Jacket","09013200":"Regular Swim Top","09013300":"Bikini Swim Top","09020000":"Braves ST Pants","09020100":"Seyagya Pants","09020200":"Gojgoj Shorts","09020300":"Innocent Slacks","09020400":"Necnec Shorts","09020500":"Speeders Shorts","09020600":"Braves Pants","09020700":"Wakakusa Pants","09020800":"Kusatarika Pants","09020900":"Flaxo Pants","09020A00":"Classica Pants","09020B00":"Boaboa Pants","09020C00":"Braves Shorts","09020D00":"Seyagya Shorts","09020E00":"Gojgoj Shorts","09020F00":"Guardless Pants","09021000":"Phanis Pants","09021100":"Classica Shorts","09021200":"Karawai Shorts","09021300":"Pritia Shorts","09021400":"Flaxo Pants","09021500":"Yorokatabra Shorts","09021600":"Boaboa Pants","09021700":"Bunbun Bottoms","09021800":"Bombom Shorts","09021900":"Goshkaria Pants","09021A00":"Storia Pants","09021B00":"Fujifiji Pants","09021C00":"Kohzue Pants","09021D00":"Kabgara Hakama","09021E00":"Waiwad Pants","09021F00":"HUmar Bottom","09022000":"Bikini Swim Pants","09022100":"Regular Swim Pants","09022200":"Frauna Bottoms","09022300":"Fujifiji Bottoms","09022400":"Storia Bottoms","09022500":"Vatavara Bottoms","09022600":"HUnewearl Bottoms","09022700":"FOnewearl Bottoms","09022800":"Regular Swim Bottom","09022900":"Bikini Swim Bottom","09030000":"Braves Sneakers","09030100":"Seyagya Shoes","09030200":"Gojgoj Boots","09030300":"Innocent Shoes","09030400":"Necnec Short Boots","09030500":"Speeders Shoes","09030600":"Braves Shoes","09030700":"Wakakusa Shoes","09030800":"Kusatarika Shoes","09030900":"Flaxo Shoes","09030A00":"Classica Boots","09030B00":"Boaboa Boots","09030C00":"Braves Short Boots","09030D00":"Seyagya Short Boots","09030E00":"Gojgoj Boots","09030F00":"Guardless Short Boots","09031000":"Phanis Shoes","09031100":"Classica Boots","09031200":"Karawai Shoes","09031300":"Pritia Short Boots","09031400":"Flaxo Shoes","09031500":"Yorokatabra Boots","09031600":"Boaboa Boots","09031700":"Bunbun Boots","09031800":"Bombom Boots","09031900":"Goshkaria Shoes","09031A00":"Storia Shoes","09031B00":"Fujifiji Shoes","09031C00":"Kohzue Shoes","09031D00":"Kabgara Clogs","09031E00":"Waiwad Boots","09031F00":"HUmar Shoes","09032000":"FOnewm Shoes","09032100":"Bikini Swim Shoes","09032200":"Regular Swim Shoes","09032300":"Frauna Shoes","09032400":"Fujifiji Shoes","09032500":"Storia Shoes","09032600":"Maydi Shoes","09032700":"Amorosso Boots","09032800":"Vatavara Boots","09032900":"HUnewearl Boots","09032A00":"FOnewearl Shoes","09032B00":"Regular Swim Sandals","09032C00":"Bikini Swim Sandals","09040000":"FOnewm Jacket","09040100":"Maydi Suit","09040200":"Amorosso Top","09050000":"AMF Army Bottoms Set","09050100":"Nobles Bottoms","09050200":"Western Bottoms M","09050300":"Roar Roars Bottoms","09050400":"Smartia Bottoms","09050500":"AMF Army Bottoms Set","09050600":"Western Bottoms W","09050700":"SPF Bottoms","09050800":"RAmar Bottoms Set","09050900":"Hanaura Bottoms","09050A00":"RAmarl Bottom Set","09060000":"Men's Swimwear","09060100":"Bikini Swimwear","09060200":"Rappy Suit","09060300":"Formalwear","09060400":"Bikini Swimwear","09060500":"Regular Swimwear","09060600":"One-Piece Swimwear","09060700":"Formal Dress","09060800":"Rappy Suit","09060A00":"Illuminus Coat","09060B00":"Miyabi-kata","09060C00":"FOmar Set","09060D00":"G. Ceremonial Wear","09060E00":"Miyabi-kata","09060F00":"Mikunas Set","09061000":"Formal Set","09061100":"Mikumiko Set","09061200":"Voloyal Set","09061300":"470 Ossoria Suit","09061400":"480 Ossoria Suit","09061500":"490 Ossoria Suit","09061600":"410 Ossoria Dress","09061700":"420 Ossoria Dress","09061800":"430 Ossoria Dress","09061900":"440 Ossoria Dress","09061A00":"450 Ossoria Dress","09061B00":"Hyuga Replica","09061C00":"Frontier Wing","09061D00":"Iroha Fubuki","09061E00":"Daiga Bigges","09061F00":"Karen Replica","09062000":"Laia Replica","09062100":"Maya Replica","09062200":"Rosentreim","09062300":"Tsukino Yuzuriha","09062400":"Rifra Biscana","09062500":"Laplace Flutter","09062600":"Judgment Coat","09062800":"Ragis Gearadi","09062900":"Tuhna Mokko","09062A00":"520 Ossoria Suit","09062B00":"Kakwane Suit","09062C00":"Ethan Coat Replica","09062D00":"Guardians Uniform","09062E00":"Yut Replica","09062F00":"Kraz Replica","09063000":"Shizuru Replica","09063100":"Natsume Replica","09063400":"Koltovan Suit","09063500":"Bath Towel","09063600":"Tough-Guy Towel","09063800":"Plug Suit Shinji","09063900":"Akahara Reisou","09063A00":"Platinum Tiger","09063B00":"Valgiris","09063C00":"Quinty Lieses","09063D00":"Yoshino Tefura","09063E00":"Yomano Ribona","09063F00":"Bonba Bonba","09064000":"Pop Rabby","09064100":"Luka Rokka","09064200":"Kakwane Suit","09064300":"Ursula Replica","09064400":"Guardians Uniform","09064500":"Emilia Replica","09064600":"Happy Noel","09064700":"Pizza Hut Uniform","09064800":"Cheers Set","09064900":"Koltovan Suit","09064A00":"Bath Towel","09064C00":"Plug Suit Rei","09064D00":"Plug Suit Asuka","09064E00":"Knight-King Armor","09064F00":"Miku Hatsune Dress","09065000":"Platinum Tiger","09065100":"Trauma Bandages","09065200":"Hanhel Tsunagin","09065300":"Blank Epoch","09065400":"Trauma Bandages","09065500":"Lovely Feathers","09065600":"Magical Princess","09065700":"Lanseal Uniform","09065800":"Lanseal Uniform","09065B00":"Miku VNO2 Protector","09065C00":"Viju Skyline","09066100":"Pink Plug Suit Mari","09066200":"Plug Suit Mari","09066300":"TEST Suit Asuka","09066400":"Plug Suit Kaworu","09067200":"Punish Jacket","09067300":"Angel Perfume","09067400":"Rosen Remnants","09067500":"Kamui Fubi","09067600":"Gokoubaori","09067700":"Kaguya Hirari","09067800":"Lanlan","09067900":"Bil De Bonez","09067A00":"Boa Voir","09067B00":"Danbu Bonbu","09067C00":"Esplendo Scholar","09067D00":"Sol Protector","09067E00":"Flor Victoria","09067F00":"Lunar Prophecy","09068000":"Nagisa Replica","09068100":"Neo-Hyuga Replica","09068200":"Tylor Replica","09068300":"Sarisa Replica","09068400":"Kai Replica","09068500":"Ana Replica","09068600":"Reve Replica","09068700":"Fanta Custom Suit","09068800":"Fanta Custom Dress","09068900":"Yellowman Jersey","09068A00":"Yellowman Jersey","09068B00":"Colonel Sanders Suit","09068C00":"Luka Megurine Dress","09068D00":"Rin Kagamine Dress","09068E00":"Len Kagamine Suit","09068F00":"Schoolwear Shinji","09069000":"Schoolwear Rei","09069100":"Schoolwear Mari","0A010000":"Revsys Torso","0A010100":"Boktos Torso","0A010200":"Raptus Torso","0A010300":"Vilogis Torso","0A010400":"Lobas Torso","0A010500":"Evors Torso","0A010600":"Hounds Torso","0A010700":"Gimnas Torso","0A010800":"Elaciel Torso","0A010900":"Batrelle Torso","0A010A00":"Redmiel Torso","0A010B00":"Digiel Torso","0A010C00":"Agriel Torso","0A010D00":"Epicarel Torso","0A010E00":"Gimnael Torso","0A010F00":"Amorel Torso","0A011000":"Granadas Torso","0A011100":"Apollos Torso","0A011200":"Musagante Torso","0A011300":"Subarga Torso","0A011400":"HUcas Torso","0A011500":"RAcas Torso","0A011600":"Valatines Torso","0A011700":"Bacolone Torso","0A011800":"Lucaral Torso","0A011900":"Jenkel Torso","0A011A00":"RAcaseal Torso","0A011B00":"HUcaseal Torso","0A011C00":"Revsys Torso CV","0A011D00":"Boktos Torso CV","0A011E00":"Raptus Torso CV","0A011F00":"Vilogis Torso CV","0A012000":"Lobas Torso CV","0A012100":"Evors Torso CV","0A012200":"Hounds Torso CV","0A012300":"Gimnas Torso CV","0A012400":"Elaciel Torso CV","0A012500":"Batrelle Torso CV","0A012600":"Redmiel Torso CV","0A012700":"Digiel Torso CV","0A012800":"Agriel Torso CV","0A012900":"Epicarel Torso CV","0A012A00":"Gimnael Torso CV","0A012B00":"Amorel Torso CV","0A012C00":"Granadas Torso CV","0A012D00":"Apollos Torso CV","0A012E00":"Musagante Torso CV","0A012F00":"Subarga Torso CV","0A013000":"Valatines Torso CV","0A013100":"Bacolone Torso CV","0A013200":"Lucaral Torso CV","0A013300":"Jenkel Torso CV","0A020000":"Revsys Legs","0A020100":"Boktos Legs","0A020200":"Raptus Legs","0A020300":"Vilogis Legs","0A020400":"Lobas Legs","0A020500":"Evors Legs","0A020600":"Hounds Legs","0A020700":"Gimnas Legs","0A020800":"Elaciel Legs","0A020900":"Batrelle Legs","0A020A00":"Redmiel Legs","0A020B00":"Digiel Legs","0A020C00":"Agriel Legs","0A020D00":"Epicarel Legs","0A020E00":"Gimnael Legs","0A020F00":"Amorel Legs","0A021000":"Granadas Legs","0A021100":"Apollos Legs","0A021200":"Musagante Legs","0A021300":"Subarga Legs","0A021400":"HUcas Legs","0A021500":"RAcas Legs","0A021600":"Valatines Legs","0A021700":"Bacolone Legs","0A021800":"Lucaral Legs","0A021900":"Jenkel Legs","0A021A00":"RAcaseal Legs","0A021B00":"HUcaseal Legs","0A021C00":"Revsys Legs CV","0A021D00":"Boktos Legs CV","0A021E00":"Raptus Legs CV","0A021F00":"Vilogis Legs CV","0A022000":"Lobas Legs CV","0A022100":"Evors Legs CV","0A022200":"Hounds Legs CV","0A022300":"Gimnas Legs CV","0A022400":"Elaciel Legs CV","0A022500":"Batrelle Legs CV","0A022600":"Redmiel Legs CV","0A022700":"Digiel Legs CV","0A022800":"Agriel Legs CV","0A022900":"Epicarel Legs CV","0A022A00":"Gimnael Legs CV","0A022B00":"Amorel Legs CV","0A022C00":"Granadas Legs CV","0A022D00":"Apollos Legs CV","0A022E00":"Musagante Legs CV","0A022F00":"Subarga Legs CV","0A023000":"Valatines Legs CV","0A023100":"Bacolone Legs CV","0A023200":"Lucaral Legs CV","0A023300":"Jenkel Legs CV","0A030000":"Revsys Arms","0A030100":"Boktos Arms","0A030200":"Raptus Arms","0A030300":"Vilogis Arms","0A030400":"Lobas Arms","0A030500":"Evors Arms","0A030600":"Hounds Arms","0A030700":"Gimnas Arms","0A030800":"Elaciel Arms","0A030900":"Batrelle Arms","0A030A00":"Redmiel Arms","0A030B00":"Digiel Arms","0A030C00":"Agriel Arms","0A030D00":"Epicarel Arms","0A030E00":"Gimnael Arms","0A030F00":"Amorel Arms","0A031000":"Granadas Arms","0A031100":"Apollos Arms","0A031200":"Musagante Arms","0A031300":"Subarga Arms","0A031400":"HUcas Arms","0A031500":"RAcas Arms","0A031600":"Valatines Arms","0A031700":"Bacolone Arms","0A031800":"Lucaral Arms","0A031900":"Jenkel Arms","0A031A00":"RAcaseal Arms","0A031B00":"HUcaseal Arms","0A031C00":"Revsys Arms CV","0A031D00":"Boktos Arms CV","0A031E00":"Raptus Arms CV","0A031F00":"Vilogis Arms CV","0A032000":"Lobas Arms CV","0A032100":"Evors Arms CV","0A032200":"Hounds Arms CV","0A032300":"Gimnas Arms CV","0A032400":"Elaciel Arms CV","0A032500":"Batrelle Arms CV","0A032600":"Redmiel Arms CV","0A032700":"Digiel Arms CV","0A032800":"Agriel Arms CV","0A032900":"Epicarel Arms CV","0A032A00":"Gimnael Arms CV","0A032B00":"Amorel Arms CV","0A032C00":"Granadas Arms CV","0A032D00":"Apollos Arms CV","0A032E00":"Musagante Arms CV","0A032F00":"Subarga Arms CV","0A033000":"Valatines Arms CV","0A033100":"Bacolone Arms CV","0A033200":"Lucaral Arms CV","0A033300":"Jenkel Arms CV","0A060000":"Men's Swimwear","0A060100":"Bikini Swimwear","0A060200":"Rappy Suit","0A060300":"Formalwear","0A060400":"Bikini Swimwear","0A060500":"Regular Swimwear","0A060600":"One-Piece Swimwear","0A060700":"Rappy Suit","0A060800":"Formal Dress","0A060900":"Cast Yukata","0A060A00":"Cast Yukata","0A060B00":"Mikunas Set","0A060C00":"Castmiko Set","0A060D00":"Cast Voloyal Set","0A060E00":"470 Ossoria Set","0A060F00":"480 Ossoria Set","0A061000":"490 Ossoria Set","0A061100":"410 Ossoria Set","0A061200":"420 Ossoria Set","0A061300":"430 Ossoria Set","0A061400":"440 Ossoria Set","0A061500":"450 Ossoria Set","0A061600":"Curtz Replica","0A061700":"Divarius Frame","0A061800":"Oratorio Frame","0A061900":"Rosen Schwart","0A061A00":"Jagras Frame","0A061B00":"520 Ossoria Set","0A061C00":"Kakwane Suit","0A061D00":"Neo-Magashi Replica","0A062000":"Koltovan Suit","0A062100":"Bath Towel","0A062200":"Macho Bath Towel","0A062300":"Plug Suit Shinji","0A062400":"Akahara Reisou","0A062500":"Platinum Tiger","0A062600":"Nono Schwantz","0A062700":"Leus Innocente","0A062800":"Kakwane Suit","0A062900":"Lou Replica","0A062A00":"Neo-Lou Replica","0A062B00":"Vivienne Replica","0A062C00":"Chelsea Replica","0A062D00":"Cheers Set","0A062E00":"Koltovan Suit","0A062F00":"Bath Towel","0A063000":"Plug Suit Rei","0A063100":"Plug Suit Asuka","0A063200":"Knight-King Armor","0A063300":"Miku Hatsune Dress","0A063400":"Platinum Tiger","0A063500":"Trauma Bandages","0A063600":"Hanhel Tsunagin","0A063700":"Blank Epoch","0A063800":"Trauma Bandages","0A063900":"Lovely Feathers","0A063A00":"Magical Princess","0A063B00":"Chevalier Fluge","0A063E00":"Lanseal Uniform","0A063F00":"Lanseal Uniform","0A064000":"Miku VN02 Protector","0A064100":"Viju Skyline","0A064600":"Pink Plug Suit Mari","0A064700":"Plug Suit Mari","0A064800":"TEST Suit Asuka","0A064900":"Plug Suit Kaworu","0A065700":"Justice Armor","0A065800":"Riser Frame","0A065900":"Divine Kaiser","0A065A00":"Eternal Form","0A065B00":"Alice Reaper","0A065C00":"Neo-Curtz Replica","0A065D00":"Sarisa Replica","0A065E00":"Kai Replica","0A065F00":"Ogi Replica","0A066000":"Ana Replica","0A066100":"Reve Replica","0A066200":"Fanta Custom Suit","0A066300":"Fanta Custom Dress","0A066400":"Yellowman Jersey","0A066500":"Yellowman Jersey","0A066600":"Colonel Sanders Suit","0A066700":"Luka Megurine Dress","0A066800":"Rin Kagamine Dress","0A066900":"Len Kagamine Suit","0A066A00":"Schoolwear Shinji","0A066B00":"Schoolwear Rei","0A066C00":"Schoolwear Mari","0A066D00":"Gurren Lagann Set","02010000":"Car Weave","02010100":"Brand Weave","02010200":"Perpa Weave","02010300":"Stella Weave","02010400":"Buster Weave","02010500":"Green Green Weave","02010600":"Zeet Weave","02010700":"Juicy Weave","02010800":"Megaline","02010900":"Gigaline","02010A00":"Tero Weave","02010B00":"Walker Weave","02010C00":"Caster Weave","02010D00":"Hard Weave","02010E00":"Phantom Weave","02010F00":"Gigush Weave","02011000":"Solid Weave","02011100":"DB Weave","02011200":"Cati Weave","02011300":"Cat Weave","02011400":"Crimson Weave","02011500":"Orpa Weave","02011600":"Sweet Weave","02011700":"Storm Weave","02011800":"Castest Weave","02011900":"Loveheart Weave","02011A00":"Lumirus Weave","02011B00":"De Colte Weave","02011C00":"De Ragan Weave","02011D00":"Vijerina Weave","02011E00":"Gerard Weave","02011F00":"Sinow Weave","02012000":"Drill Weave","02012100":"Wind Weave","02012200":"Feril Weave","02012300":"Red Weave","02012400":"Yiel Weave","02012500":"Burger Weave","02012600":"Scale Weave","02012700":"Cheese Weave","02012800":"Svaltus Weave","02012900":"Aramid Suit","02012A00":"Card Weave","02012B00":"Ranz Weave","02012C00":"Bravas Weave","02012D00":"Wings Weave","02012E00":"Wings Arma","02012F00":"Anti-SEED Weave","02013000":"Chicken Weave","02013100":"Colonel Weave","02010001":"Cara-senba","02010101":"Hel-senba","02010201":"Sta-senba","02010301":"Reiha-senba","02010401":"Ageha-senba","02010501":"Ang-senba","02010601":"Me-senba","02010701":"Assino-senba","02010801":"Gi-senba","02010901":"Te-senba","02010A01":"Ga-senba","02010B01":"Nafri-senba","02010C01":"Har-senba","02010D01":"Ridol-senba","02010E01":"Sori-senba","02010F01":"Fuma-senba","02011001":"Rikau-senba","02011101":"Cati-senba","02011201":"Yamata-senba","02011301":"Orpa-senba","02011401":"Serafi-senba","02011501":"Baji-senba","02011601":"Al-senba","02011701":"Dulk-senba","02011801":"Lumira-senba","02011901":"Asura-senba","02011A01":"Altera-senba","02011B01":"Oka-senba","02011C01":"Hizeri-senba","02011D01":"Gera-senba","02011E01":"Delnadi-senba","02011F01":"Mitama-senba","02012001":"Rametoku-senba","02012101":"Feri-senba","02012201":"Bugei-senba","02012301":"Yiel-senba","02012401":"Fal-senba","02012501":"Tatara-senba","02012601":"Shion-senba","02012701":"Kamui-senba","02010002":"Rabol Car","02010102":"Rabol Damud","02010202":"Rabol Perpa","02010302":"Rabol Stella","02010402":"Rabol Sylphi","02010502":"Rabol Mega","02010602":"Rabol Giga","02010702":"Rabol Patte","02010802":"Rabol Tero","02010902":"Rabol Dunga","02010A02":"Rabol Neda","02010B02":"Rabol Hard","02010C02":"Rabol Gant","02010D02":"Rabol Solid","02010E02":"Rabol Tien","02010F02":"Rabol Rad","02011002":"Rabol Rappy","02011102":"Rabol Asted","02011202":"Rabol Cati","02011302":"Rabol Orpad","02011402":"Rabol Gaim","02011502":"Rabol Bilde","02011602":"Rabol Buti","02011702":"Rabol Lumirus","02011802":"Rabol Chain","02011902":"Rabol Vijeri","02011A02":"Rabol Rolei","02011B02":"Rabol Gerard","02011C02":"Rabol Hanma","02011D02":"Rabol Feril","02011E02":"Rabol Yiel","02011F02":"Rabol Satta","02012002":"Rabol Beat","02012102":"Rabol Magana","02012202":"Rabol Faust","02012302":"Rabol Hearts","02012402":"Rabol Cesta","02012502":"Rabol Roa","02012602":"Rabol Yupke","02012702":"Rabol Impact","02010003":"Dios Haura","02010103":"Infinite Armor","02010203":"Guardian Hearts","08010000":"Hel / Force","08010100":"Gi / Force","08010200":"Sori / Force","08010300":"Lumira / Force","08010400":"Feri / Force","08010500":"Hel / Mind","08010600":"Gi / Mind","08010700":"Sori / Mind","08010800":"Lumira / Mind","08010900":"Feri / Mind","08010A00":"Infinite / Force","08010B00":"Infinite / Mind","08020000":"Perpa / Power","08020100":"Giga / Power","08020200":"Solid / Power","08020300":"Lumirus / Power","08020400":"Feril / Power","08020500":"Perpa / Hit","08020600":"Giga / Hit","08020700":"Solid / Hit","08020800":"Lumirus / Hit","08020900":"Feril / Hit","08020A00":"Infinite / Power","08020B00":"Infinite / Hit","08030000":"Perpa / Guard","08030100":"Giga / Guard","08030200":"Solid / Guard","08030300":"Lumirus / Guard","08030400":"Feril / Guard","08030500":"Perpa / Legs","08030600":"Giga / Legs","08030700":"Solid / Legs","08030800":"Lumirus / Legs","08030900":"Feril / Legs","08030A00":"Perpa / Rainbow","08030B00":"Giga / Rainbow","08030C00":"Solid / Rainbow","08030D00":"Lumirus / Rainbow","08030E00":"Feril / Rainbow","08030F00":"Burn Resist","08031000":"Ice Resist","08031100":"Shock Resist","08031200":"Confuse Resist","08031300":"Sleep Resist","08031400":"Virus Resist","08031500":"Poison Resist","08031600":"Stun Resist","08031700":"Vijeri Resist","08031800":"Anti Up","08031900":"Anti Down","08031B00":"Infinite / Guard","08031C00":"Infinite / Legs","08040000":"Perpa / Stamina","08040100":"Giga / Stamina","08040200":"Solid / Stamina","08040300":"Lumirus / Stamina","08040400":"Feril / Stamina","08040500":"Garment Aura","08040600":"Safety Heart","08040700":"Electro Heart","08040800":"Black Heart","08040900":"Aura Field","08040A00":"Sacred Cross","08040B00":"Puyoment Aura","08040C00":"Rappy Mode","08040D00":"Heart of Onma","08040E00":"Whitill Wing C","08040F00":"Darkness Wing","08041000":"Killing Hearts","08041100":"Heart of Dulk","08041200":"Sorcerer Gear","08041300":"Darkness Spell","08041400":"Whitill Spell","08041500":"Heavenly Ring","08041600":"Flower Art C","08041700":"Cosmic Particle C","08041800":"Autumn Field","08041900":"Leaf Field","08041A00":"Scouring Bubble","08041B00":"Diamond Dust","08041C00":"Smoking Field","08041D00":"Photon Drive","08041E00":"Electro Field","08041F00":"Celebrity Aura","08042000":"Crimson Wing","08042100":"Brightness Circle C","08042200":"Hyperwave","08042300":"Moyashimon World","08042400":"Photon Field","08042500":"Hegel Buster","08042600":"Hegel Attacker","08042700":"Hegel Burst","08042800":"Rafal Buster","08042900":"Rafal Attacker","08042A00":"Rafal Burst","08042B00":"Blitz Buster","08042C00":"Blitz Attacker","08042D00":"Blitz Burst","08042E00":"Grom Buster","08042F00":"Grom Attacker","08043000":"Grom Burst","08043100":"Meteor Buster","08043200":"Meteor Attacker","08043300":"Meteor Burst","08043400":"Sturm Buster","08043500":"Sturm Attacker","08043600":"Sturm Burst","08043700":"Vivienne Fluge","08043800":"Rapia Fluge","08043900":"Seraphim Fluge","08043A00":"Exusia Fluge","08043B00":"Gigas Espada","08043C00":"Ares Espada","08043D00":"Exusia Espada","08043E00":"Paradi Cataract","08043F00":"Thrones Cataract","08044000":"Eternal Cataract","08044100":"Ascension Gift","08044200":"Gigas Faust","08044300":"Ares Faust","08044400":"Exusia Faust","08044500":"Wise Faust","08044600":"Apollo Faust","08044700":"Kelbim Faust","08044800":"Vivienne Punisher","08044900":"Innocent Punisher","08044A00":"Eternal Punisher","08044B00":"Big Impact","08044C00":"Death Impact","08044D00":"Burst Impact","08044E00":"Flame Panzer","08044F00":"Burning Panzer","08045000":"Inferno Panzer","08045100":"Air Ride Cluster","08045200":"Sacred Cluster","08045300":"Starlight Cluster","08045400":"Flaming Roar","08045500":"Fiery Roar","08045600":"Inferno Roar","08045700":"Snow Gust","08045800":"Ice Gust","08045900":"Ice-Blade Gust","08045A00":"Thunder Flash","08045B00":"Lightning Flash","08045C00":"Storm Flash","08045D00":"Clod Impact","08045E00":"Levee Impact","08045F00":"Landslide Impact","08046000":"Light Haven","08046100":"Brilliant Haven","08046200":"Mighty Haven","08046300":"Dark Embrace","08046400":"Night Embrace","08046500":"Diabolic Embrace","08046600":"Whitill Wing","08046700":"Flower Art","08046800":"Cosmic Particle","08046900":"Brightness Circle","08046A00":"Boost Aura III","08046B00":"Boost Aura II","08046C00":"Boost Aura I","08046D00":"Bluefull Wing","08046E00":"Yellowboze Wing","08046F00":"Pinkal Wing","08047000":"Oran Wing","08047100":"Purplenum Wing","08047200":"Greenill Wing","0C010000":"Burn Trap","0C010100":"Freeze Trap","0C010200":"Confusion Trap","0C010300":"Virus Trap","0C020000":"Burn Trap EX","0C020100":"Stun Trap EX","0B010000":"Bamboo","0B010100":"Snowman","0B010200":"VT Lovers","0B010300":"WD Lovers","0B010400":"Easter Egg","0B010500":"Flowers","0B010600":"Fireworks","0B010700":"Sunflower","0B010800":"Autumn Leaves","0B010900":"Moon Festival","0B010A00":"Wreath","0B010B00":"Christmas Tree","0B010C00":"Wedding Cake","0B010D00":"Green Light","0B010E00":"Pink Light","0B010F00":"Refreshing Green","0B011000":"Gold Trophy","0B011100":"Silver Trophy","0B011200":"Cosmo Fountain","0B011300":"Petrified Rappy","0B011400":"Moatoob Sotets","0B011500":"Strange Flower","0B011600":"Purple Flower","0B011700":"Lautus Flower","0B011800":"Mushrooms","0B011900":"Bugeater Cactus","0B011A00":"Moatoob Kazla","0B011B00":"Rahuli Rahule","0B011C00":"Scroll","0B011D00":"Refreshing Jelly","0B011E00":"Paper Lantern","0B011F00":"Touro","0B012000":"Kolbe Trophy","0B012100":"Round Lantern","0B012200":"Blue Light","0B012300":"Photon Star","0B012400":"Gumball Machine","0B012500":"Hourglass","0B012600":"Okiku Doll","0B012700":"G Flyer (Blue)","0B012800":"G Flyer (Orange)","0B012900":"PPT Shuttle","0B012A00":"Endrum PPT Shuttle","0B012B00":"Military PPT Shuttle","0B012C00":"Airboard","0B012D00":"Koltova Transport","0B012E00":"Floader","0B012F00":"Bruce's Cargo","0B013000":"Linear Line","0B013100":"Relaxing Jaggo","0B013200":"Unknown 307","0B013300":"Zoona","0B013400":"Unknown 504","0B013500":"Bul Buna","0B013600":"Walking Pannon","0B013700":"Hopping Bel Pannon","0B013800":"Rappy Figure","0B013900":"Lapucha Figure","0B013A00":"Jaggo","0B013B00":"Dulk Fakis","0B013C00":"Onmagoug","0B013D00":"Grinna Bete S","0B013E00":"Vanda","0B013F00":"Sonic","0B014000":"Knuckles","0B014100":"Tails","0B014200":"Amy","0B014300":"NiGHTS","0B014400":"Cursed Pumpkin","0B014500":"CoG Limo Shuttle","0B014600":"CoG Cargo Shuttle","0B014700":"Striker","0B014800":"Maiden's Ship","0B014900":"Landale A","0B014A00":"Landale B","0B014B00":"Parum Unity Souvenir","0B014C00":"Light Festival Décor","0B014D00":"Primitive Moat. Idol","0B014E00":"Glaring De Ragnus","0B014F00":"Baying De Ragnus","0B015000":"HIVE","0B015100":"BR Burning Poster","0B015200":"De Ragan","0B015300":"Tornado Throw","0B015400":"Beetle","0B015500":"Stag Beetle","0B021B00":"Old Future","0B021C00":"Other Future","0B021D00":"Eastern White","0B021E00":"Eastern Black","0B021F00":"Natural Matte","0B022000":"Public Bath","0B022100":"Bio Panic","0B022200":"Western","0B022300":"Factory Blue","0B022400":"Factory Red","0B022500":"Private Bar","0B022600":"Cream House","0B022700":"Chocolate House","0B022800":"Gothic Pink","0B022900":"Gothic Black","0B022A00":"Secret Cave","0B022B00":"Blue Court","0B022C00":"Red Court","0B022D00":"Rappy Room","0B022E00":"Lunga Room","0B022F00":"Pannon Room","0B023000":"Koltova Room","0B023100":"Kakwane Room","0B023200":"Happy Score","0B023300":"Private Cafe","0B023400":"Showtime","0B030000":"Music Disc 01","0B030100":"Music Disc 02","0B030200":"Music Disc 03","0B030300":"Music Disc 04","0B030400":"Music Disc 05","0B030500":"Music Disc 06","0B030600":"Music Disc 07","0B030700":"Music Disc 08","0B030800":"Music Disc 09","0B030900":"Music Disc 10","0B030A00":"Music Disc 11","0B030B00":"Music Disc 12","0B030C00":"Music Disc 13","0B030D00":"Music Disc 14","0B030E00":"Music Disc 15","0B030F00":"Music Disc 16","0B031000":"Music Disc 17","0B031100":"Music Disc 18","0B031200":"Music Disc 19","0B031300":"Music Disc 20","0B031400":"Music Disc 21","0B031500":"Music Disc 22","0B031600":"Music Disc 23","0B031700":"Music Disc 24","0B031800":"Music Disc 25","0B031900":"Music Disc 26","0B031A00":"Music Disc 27","0B031B00":"Music Disc 28","0B031C00":"Music Disc 29","0B031D00":"Music Disc 30","0B031E00":"Music Disc 31","0B031F00":"Music Disc 32","0B032000":"Music Disc 33","0B032100":"Music Disc 34","0B032200":"Music Disc 35","0B032300":"Music Disc 36","0B032400":"Music Disc 37","0B032500":"Music Disc 38","0B032600":"Music Disc 39","0B032700":"Music Disc 40","0B032800":"Music Disc 41","0B032900":"Music Disc 42","0B032A00":"Music Disc 43","0B032B00":"Music Disc 44","0B032C00":"Music Disc 45","0B032D00":"Music Disc 46","0B032E00":"Music Disc 47","0B032F00":"Music Disc 48","0B033000":"Music Disc 49","0B033100":"Music Disc 50","0B033200":"Music Disc 51","0B040000":"Weapon Stand","0B040100":"Neudaiz Chair","0B040200":"Neudaiz Table","0B040300":"Modern Chair","0B040400":"Striped Chair","0B040500":"Mushroom Chair","0B040600":"Mushroom Table","0B040700":"Parum Fountain","0B040800":"Modern Table","0B040900":"White Table","0B040A00":"Mushroom Light M","0B040B00":"Mushroom Light S","0B040C00":"Candy Chair","0B040D00":"King's Chair","0B040E00":"Treasure Chest","0B040F00":"Bamboo Water Pipe","0B041000":"Frosted Table","0B041100":"Modern Light ORN","0B041200":"Modern Light WHT","0B041300":"Berry Cabinet","0B041400":"Goth Cabinet","0B041500":"Berry Chair","0B041600":"Berry Table","0B041700":"Goth Chair","0B041800":"Magic Lamp","0B041900":"Goth Table","0B041A00":"Fan","0B041B00":"Scale","0B041C00":"Ladean Pillar","0B041D00":"Photon Gacha","0B041E00":"Sports Locker","0B041F00":"Sweet Dresser","0B042000":"Goth Dresser","0B042100":"Modern Shelving","0B042200":"White Shelving","0B042300":"Parfait Shelving","0B042400":"Parman Bench","0B042500":"Mysterious Grave","0B042600":"Crystal Skull","0B042700":"Grandfather Clock","0B042800":"Neudaiz Shelving","0B042900":"Gnome Doll","0B042A00":"Anyan Flower (Red)","0B042B00":"Anyan Flower (Yel.)","0B042C00":"Ano RELICS","0B042D00":"Cactachair","0B042E00":"Red Planter","0B042F00":"White Planter","0B043000":"Yellow Planter","0B043100":"Moatoob Papagayo","0B043200":"Gold Medal","0B043300":"Silver Medal","0B043400":"Bronze Medal","0B043500":"Wood Tile","0B043600":"Green Tile","0B043700":"Trap Panel","0B043800":"Mosamosa Tree","0B043900":"Okiku Well","0B043A00":"Bar Counter","0B043B00":"Sweet Nightstand","0B043C00":"Sweet Night Light","0B043D00":"Goth Nightstand","0B043E00":"Goth Night Light","0B043F00":"Tea Set","0B044000":"Very Berry Pie","0B044100":"Cockpit Chair","0B044200":"Neudaiz Stand","0B044300":"Neudaiz Light","0B044400":"Za Buton","0B044500":"Tsubo","0B044600":"Sandbag","0B044700":"Maid Tablet","0B044800":"President's Chair","0B044900":"Green Pupuya","0B044A00":"Green Lulutes","0B044B00":"Green Lombos","0B044C00":"Straight Bench","0B044D00":"Corner Bench","0B044E00":"Cherry Red Table","0B044F00":"Soft Blue Table","0B045000":"Herb Green Table","0B045100":"Honey Yellow Table","0B045200":"Cherry Red Desk","0B045300":"Soft Blue Desk","0B045400":"Herb Green Desk","0B045500":"Honey Yellow Desk","0B045600":"A-Photon Reactor","0B045700":"Mark III","0B045800":"Master System","0B045900":"MegaDrive","0B045A00":"Sega Saturn","0B045B00":"Dreamcast","0B045C00":"Lab Set","0B045D00":"Stateria Figure","0B045E00":"Straight Shelf","0B045F00":"Corner Shelf","0B046000":"Yoga Mat","0B046100":"Welcome Arch","0B046200":"Parum Collectible","0B046300":"Moatoob Collectible","0B046400":"Neudaiz Collectible","0B046500":"G. Colony Collectible","0B046600":"Container","0B046700":"White Mushroom Log","0B046800":"Tar Tarre","0B046900":"Cherry Red Chair","0B046A00":"Soft Blue Chair","0B046B00":"Herb Green Chair","0B046C00":"Honey Yellow Chair","0B046D00":"GIF Box","0B046E00":"Giffe Boks","0B046F00":"Giffa Bokse","0B047000":"GRM Express","0B047100":"Card Board","0B047200":"A Little Something","0B047300":"VT Box","0B047400":"WD Box","0B047500":"Xmas Box","0B047600":"Machine Table","0B047700":"Machine Chair","0B047800":"Mimic Doll","0B047900":"Faucet","0B047A00":"Bathtub","0B047B00":"Torch","0B047C00":"Barbell","0B047D00":"Protein Can","0B047E00":"Dumbbell","0B047F00":"Sega Logo Light","0B048000":"Dreamcatcher","0B048100":"Western Door","0B048200":"Modern Clock","0B048300":"Rappy Doll","0B048400":"Pannon Doll","0B048500":"Koltova Doll","0B048600":"Lunga Doll","0B048700":"Kakwane Doll","0B048800":"Mirei Photo Stand","0B048900":"Pahra Figure","0B048A00":"Kakwane Figure","0B048B00":"Rappy Gugg Figure","0B048C00":"Booma Figure","0B048D00":"Ori Ori","0B048E00":"Mysterious Meter","0B048F00":"Mysterious Skull","0B049000":"Bath Set","0B049100":"De Rol Le Part A","0B049200":"De Rol Le Part B","0B049300":"De Rol Le Part C","0B049400":"Mirei Portrait","0B049500":"Ethan Portrait","0B049600":"Karen Portrait","0B049700":"Lumia Portrait","0B049800":"Magashi Portrait","0B049900":"Tonnio Portrait","0B049A00":"Maya Portrait","0B049B00":"Leo Portrait","0B049C00":"Vol Brothers Portrait","0B049D00":"Tylor Portrait","0B049E00":"Curtz Portrait","0B049F00":"Liina Portrait","0B04A000":"Laia Portrait","0B04A100":"Hyuga Portrait","0B04A200":"Lou Portrait","0B04A300":"Dallgun Portrait","0B04A400":"Fake Shelving","0B04A500":"Fake Door","0B04A600":"Fake Window","0B04A700":"Parum Pennant","0B04A800":"Moatoob Pennant","0B04A900":"Neudaiz Pennant","0B04AA00":"Do La Bell","0B04AB00":"Do Lah Bell","0B04AC00":"Do Ti Bell","0B04AD00":"Do Bell","0B04AE00":"Doh Bell","0B04AF00":"Re Bell","0B04B000":"Reh Bell","0B04B100":"Mi Bell","0B04B200":"Fa Bell","0B04B300":"Fah Bell","0B04B400":"So Bell","0B04B500":"Soh Bell","0B04B600":"La Bell","0B04B700":"Lah Bell","0B04B800":"Ti Bell","0B04B900":"Do Do Bell","0B04BA00":"Do Doh Bell","0B04BB00":"Re Re Bell","0B04BC00":"Re Reh Bell","0B04BD00":"Mi Mi Bell","0B04BE00":"Ko Tats Table","0B04BF00":"Hot Seat","0B04C000":"Chab Dai Table","0B04C100":"Tan Gerine","0B04C200":"Cushion Jaggo","0B04C300":"Birthday Candle","0B04C400":"Happy Candle","0B04C500":"Onmascreen","0B04C600":"Alterazscreen","0B04C700":"De Rol Le Part D","0B04C800":"De Rol Le Part E","0B04C900":"De Rol Le Part F","0B050000":"Mini Rappy Brothers","0B050100":"Jaggo Ice Sculpture","0B050200":"Myau Nicknack","0B050300":"Speed Fly Gizmo","0B050400":"Sinow Beat Kit Model","0B050500":"Sinow Gold Kit Model","0B050600":"Cat's Figure W","0B050700":"Cat's Figure B","0B050800":"Badia Table","0B050900":"Badia Parts","0B050A00":"Tangerine Box","0B050B00":"Apple Box","0B050C00":"Angelus Object","0B050D00":"Hearth","0B050E00":"Jaggo Aquarium","0B050F00":"Komazli Print","0B051000":"Pannon Coffeemaker","0B051100":"Rappy Coffee Mug","0B051200":"Platinum Battle Trophy","0B051300":"Gold Battle Trophy","0B051400":"Silver Battle Trophy","0B051500":"Bronze Battle Trophy","0B051600":"Ethan Portrait 2","0B051700":"Vivienne Portrait","0B051800":"Helga Portrait","0B051900":"Lou Portrait 2","0B051A00":"Emilia Portrait","0B051B00":"Yut Portrait","0B051C00":"Kraz Portrait","0B051D00":"Ursula Portrait","0B051E00":"Chelsea Portrait","0B051F00":"Mika Portrait","0B052000":"Shizuru Portrait","0B052100":"Ethan Portrait 3","0B052200":"Lumia Portrait 2","0B052300":"Karen Portrait 2","0B052400":"Maya Portrait 2","0B052500":"Tonnio Portrait 2","0B052600":"Liina Portrait 2","0B052700":"Ogi's Head","0B052800":"Magashi Portrait 2","0B052900":"Tethis","0B052A00":"Edelweiss Figure","0B052B00":"Cheese-kun Figure","0B052C00":"Tea-Dog Plush","0B052D00":"New Tea-Dog Plush","0B052E00":"Pa-Panda! Table","0B052F00":"Classic Fanta Orange","0B053000":"Fanta Melon","0B053100":"New Fanta Grape","0B053200":"Cheese Dog Figure","0B053300":"Fanta Refreshing Apple","0B053400":"Classic Fanta Grape","0B053500":"Fanta Wavy Charge","0B053600":"Yuko Shimizu Photo","0B053700":"Nene Matsuoka Photo","0B053800":"Nana Seino Photo","0B053900":"Aya Takigawa Photo","0B053A00":"Rin Aoi Photo","0B053B00":"PS Portable Poster II","0B053C00":"PS Universe Poster","0B053D00":"PSU Illuminus Poster","0B053E00":"PS Portable Poster","0B053F00":"PS Portable 2 Poster","0B054000":"Bravas Figure","0B054100":"Olga Flow Figure 1","0B054200":"Olga Flow Figure 2","0B054300":"Giel Zohg Figure","0B054400":"Volna Figure","0B054500":"Dios Figure","0B054600":"Awoken Dios Figure","0B054700":"Yaoroz Figure","0B054800":"Fly! Rappy Machina","0B054900":"Heavens Figure","0B054A00":"Garanz Figure","0B054B00":"Baranz Figure","0B054C00":"Red Beach Parasol","0B054D00":"Blue Beach Parasol","0B054E00":"Reclining Chair","0B054F00":"Finale Figure","0B055000":"Gold Wings","0B055100":"Silver Wings","0B055200":"Bronze Wings","0B055300":"Infinite Wings","0B055400":"Nagisa Portrait","0B055500":"Wynarl Portrait","0B055600":"Kunoh Portrait","0B055700":"Vasque Portrait","0B055800":"Hyuga Portrait 2","0B055900":"Tylor Portrait 2","0B055A00":"Rico Portrait","0B055B00":"Flowen Portrait","0B055C00":"Hal Portrait","0B055D00":"Sarisa Portrait","0B055E00":"Kai Portrait","0B055F00":"Ogi Portrait","0B056000":"Ana Portrait","0B056100":"Reve Portrait","0B056200":"Rapico Portrait","0B056300":"Fanta Vending Machine","0B056400":"Fanta Honey Lemon","0B056500":"Grapefruit Jelly Soda","0B056600":"Orange Jelly Soda","0B056700":"Fanta Genius Energy","0B056800":"New Fanta Orange","0B056900":"Colonel Sanders Statue","0B056A00":"Party Barrel","0B056C00":"Niwango Figure","0B056D00":"Terebi-chan","0B056E00":"Toro Station Mr. TV","0B056F00":"Miku Hatsune Portrait","0B057000":"Rin Kagamine Portrait","0B057100":"Len Kagamine Portrait","0B057200":"Luka Megurine Portrait","0B057300":"Meiko Portrait","0B057400":"Kaito Portrait","0B057800":"Puyo Puyo Chair","0B057900":"Infinity Poster","0E010000":"MS Device GH410","0E010100":"MS Device GH411","0E010200":"MS Device GH412","0E010300":"MS Device GH413","0E010400":"MS Device GH414","0E010500":"MS Device GH420","0E010600":"MS Device GH421","0E010700":"MS Device GH422","0E010800":"MS Device GH423","0E010900":"MS Device GH424","0E010A00":"MS Device GH430","0E010B00":"MS Device GH431","0E010C00":"MS Device GH432","0E010D00":"MS Device GH433","0E010E00":"MS Device GH434","0E010F00":"MS Device GH440","0E011000":"MS Device GH441","0E011100":"MS Device GH442","0E011200":"MS Device GH443","0E011300":"MS Device GH444","0E011400":"MS Device GH450","0E011500":"MS Device GH451","0E011600":"MS Device GH452","0E011700":"MS Device GH453","0E011800":"MS Device GH454","0E011900":"MS Device GH460","0E011A00":"MS Device GH461","0E011B00":"MS Device GH462","0E011C00":"MS Device GH463","0E011D00":"MS Device GH464","0E011E00":"MS Device GH470","0E011F00":"MS Device GH471","0E012000":"MS Device GH472","0E012100":"MS Device GH473","0E012200":"MS Device GH474","0E012300":"MS Device GH480","0E012400":"MS Device GH481","0E012500":"MS Device GH482","0E012600":"MS Device GH483","0E012700":"MS Device GH484","0E012800":"MS Device GH490","0E012900":"MS Device GH491","0E012A00":"MS Device GH492","0E012B00":"MS Device GH493","0E012C00":"MS Device GH494","0E012D00":"MS Device GH500","0E012E00":"MS Device GH501","0E012F00":"MS Device GH502","0E013000":"MS Device GH503","0E013100":"MS Device GH504","0E013200":"MS Device GH510","0E013300":"MS Device GH511","0E013400":"MS Device GH512","0E013500":"MS Device GH513","0E013600":"MS Device GH514","0E013700":"MS Device GH520","0E013800":"MS Device GH521","0E013900":"MS Device GH522","0E013A00":"MS Device GH523","0E013B00":"MS Device GH524","0F010000":"Extend Code","0F010100":"Extend Code ∞","0F010200":"Fusion Code","11010000":"Goggles","11020000":"Photon Eraser","11020100":"Photon Reflector","07010000":"Mission Disc"};

// ---- item spawner ----------------------------------------------------------------------
function renderSpawnPlayers(s) {
  const sel = $('spawn-player');
  const keep = sel.value;
  sel.replaceChildren(...s.players.map((p) => el('option', { value: p.session }, `${p.name} (session ${p.session}, ${p.location})`)));
  if ([...sel.options].some((o) => o.value === keep)) sel.value = keep;
}
// Item categories by the code's first byte (the game's item type), each split by a second level.
const ITEM_CATS = [
  ['01', 'Weapons', 'Class'], ['02', 'Armour', 'Maker'], ['08', 'Modules', 'Kind'], ['03', 'Consumables', 'Kind'],
  ['disc', 'Discs (arts and techniques)', 'Disc'], ['09', 'Clothes', 'Kind'], ['0A', 'Parts', 'Kind'],
  ['0B', 'Room decorations', 'Kind'], ['other', 'Other', 'Kind'],
];
// Weapon classes: the code's 2nd byte, in the game's order.
const WEAPON_CLASSES = {
  '01': 'Sword', '02': 'Knuckles', '03': 'Spear', '04': 'Double Saber', '05': 'Axe', '06': 'Twin Saber', '07': 'Twin Dagger',
  '08': 'Twin Claw', '09': 'Saber', '0A': 'Dagger', '0B': 'Claw', '0C': 'Whip', '0D': 'Slicer', '0E': 'Rifle', '0F': 'Shotgun',
  '10': 'Longbow', '11': 'Grenade Launcher', '12': 'Laser Cannon', '13': 'Twin Handgun', '14': 'Handgun', '15': 'Crossbow',
  '16': 'Card', '17': 'Machine Gun', '18': 'Rod', '19': 'Wand', '1A': 'Tech-Mag', '1B': 'R-Mag', '1C': 'Shield',
};
// Weapon and armour lines: the code's 4th byte.
const MAKERS = { '00': 'GRM', '01': 'Yohmei', '02': 'Tenora', '03': 'Kubara and rares' };
const MELEE = ['Sword', 'Knuckles', 'Spear', 'Double Saber', 'Axe', 'Twin Saber', 'Twin Dagger', 'Twin Claw', 'Saber', 'Dagger', 'Claw', 'Whip', 'Slicer'];
const RANGED = ['Rifle', 'Shotgun', 'Longbow', 'Grenade Launcher', 'Laser Cannon', 'Twin Handgun', 'Handgun', 'Crossbow', 'Card', 'Machine Gun'];
const TECHS = ['Fire (Foie)', 'Ice (Barta)', 'Lightning (Zonde)', 'Ground (Diga)', 'Light (Resta, Grants)', 'Dark (Megid)', 'Special'];
// The second level of each category, by the key subOf gives.
const SUB_NAMES = {
  '03': { '01': 'Restoratives', '03': 'Food', '04': 'Badges, spellstones and tickets' },
  '08': { '01': 'Force and Mind', '02': 'Power and Hit', '03': 'Guard, Legs and resists', '04': 'Stamina, auras and effects' },
  '09': { '01': 'Tops', '02': 'Bottoms', '03': 'Shoes', '04': 'Other tops', '05': 'Bottom sets', '06': 'Full sets' },
  '0A': { '01': 'Torsos', '02': 'Legs', '03': 'Arms', '06': 'Sets' },
  '0B': { '01': 'Seasonal and plants', '02': 'Room styles', '03': 'Music discs', '04': 'Furniture', '05': 'Figures and collectibles' },
  other: { '07': 'Mission discs', '0C': 'Traps', '0E': 'Synthesis devices', '0F': 'Extend codes', '11': 'Tools' },
};
const catOf = (code) => { const t = code.slice(0, 2); return ['04', '05', '06'].includes(t) ? 'disc' : ITEM_CATS.some((c) => c[0] === t) ? t : 'other'; };
const subOf = (code) => {
  const c = catOf(code);
  return c === '01' ? code.slice(2, 4) : c === '02' ? code.slice(6, 8) : c === 'disc' ? code.slice(0, 4) : c === 'other' ? code.slice(0, 2) : code.slice(2, 4);
};
function subName(code) {
  const c = catOf(code), k = subOf(code), g = parseInt(code.slice(2, 4), 16) - 1;
  if (c === '01') return WEAPON_CLASSES[k] || 'Class ' + k;
  if (c === '02') return MAKERS[k] || 'Maker ' + k;
  if (c === 'disc') {
    const t = code.slice(0, 2);
    return t === '04' ? `${MELEE[g] || 'Class ' + (g + 1)} arts` : t === '05' ? `${RANGED[g] || 'Class ' + (g + 1)} arts` : `Techniques: ${TECHS[g] || 'group ' + (g + 1)}`;
  }
  return (SUB_NAMES[c] || {})[k] || `Group ${k}`;
}
// The game's name for an item code (the 4th byte of a non-weapon is a variant: the name is the same).
const itemName = (code) => ITEM_NAMES[code] || ITEM_NAMES[code.slice(0, 6) + '00'] || '';
const itemLabel = (code) => itemName(code) || code;
// Every item to choose from: all the game names, with where each comes from (a Visiphone password,
// the drop tables of an area the games have sent).
let spawnDropItems = [];
function spawnItems() {
  const by = new Map();
  const add = (code, name, from, kind) => {
    let x = by.get(code);
    if (!x) by.set(code, x = { code, name: name || itemName(code) || code, kind: kind || '', from: [] });
    if (from && !x.from.includes(from)) x.from.push(from);
  };
  for (const [code, name] of Object.entries(ITEM_NAMES)) add(code, name);
  for (const r of VISIPHONE_ITEMS) add(r[4], itemName(r[4]) || r[1], `Visiphone: ${r[0]} (${r[3]})`, r[2]);
  for (const x of spawnDropItems) add(x.code, '', x.from);
  return [...by.values()].map((x) => ({ ...x, from: x.from.join('; ') }));
}
async function loadSpawnDrops() {
  const t = await act(api('GET', 'drop_tables'), true);
  if (!t || !t.areas) return;
  const list = [];
  for (const a of t.areas) {
    const present = new Set(a.present || []);
    for (const e of a.enemies || []) {
      if (present.size && !present.has(e.id)) continue;
      (e.items || []).forEach((code) => { if (code !== '00000000') list.push({ code, from: `Drop: ${nice(e.name) || 'enemy ' + e.id}, ${a.name || a.key}` }); });
    }
    for (const x of a.area_list || []) list.push({ code: x.item, from: `Drop: area list, ${a.name || a.key}` });
  }
  spawnDropItems = list;
  renderSpawnItems();
}
function renderSpawnCats() {
  $('spawn-cat').replaceChildren(...ITEM_CATS.map(([k, label]) => el('option', { value: k }, label)));
}
// Thumbnails, rarity and level requirements (config/item_icons.json and item_icons.jpg on the server: the
// guidebook's rare weapons pages, matched to the game's items). {cell: [w, h], cols, items: {code: {i, jp, rarity, lv}}}
// Weapons, clothes and parts pictures from psp2i.wiki (tools/item_previews.py): one sheet per item type,
// previews: {source, sheets: {type: {file, cell, cols}}}, and items[code].p: [[cell, sex], ...] (sex m, f
// or ''), in the sheet of the code's type. The wiki's picture is shown where there is one, else the guidebook's.
let ITEM_ICONS = null;
fetch('/item_icons.json').then((r) => (r.ok ? r.json() : null)).then((x) => { if (x && x.items) { ITEM_ICONS = x; renderSpawnItems(); } }).catch(() => {});
const THUMB_SCALE = 0.5, THUMB_H = 42;
// One cell of a sheet as a background: url, cell [w, h], cols, index, scale.
function sheetCell(node, url, [w, h], cols, i, k) {
  node.style.width = w * k + 'px'; node.style.height = h * k + 'px';
  node.style.backgroundImage = `url(${url})`;
  node.style.backgroundSize = cols * w * k + 'px auto';
  node.style.backgroundPosition = `-${(i % cols) * w * k}px -${Math.floor(i / cols) * h * k}px`;
  return node;
}
const SEX = { m: 'male', f: 'female', '': '' };
const previewSheet = (code) => ITEM_ICONS && ITEM_ICONS.previews && ITEM_ICONS.previews.sheets &&
  ITEM_ICONS.previews.sheets[code.slice(0, 2)];
function itemThumb(code) {
  const it = ITEM_ICONS && ITEM_ICONS.items[code];
  const s = el('span', { class: 'thumb' });
  if (!it) return s;
  const sh = previewSheet(code);
  if (it.p && sh) {                                     // the wiki's: male and female side by side
    const box = el('span', { class: 'thumbs' });
    for (const [i, sex] of it.p.slice(0, 2)) {
      const t = sheetCell(el('span', { class: 'thumb dark' }), '/' + sh.file, sh.cell, sh.cols, i, THUMB_H / sh.cell[1]);
      t.title = `${SEX[sex] ? SEX[sex] + ' · ' : ''}${it.jp ? it.jp + ' · ' : ''}picture: ${ITEM_ICONS.previews.source || 'psp2i.wiki'}`;
      t.addEventListener('mouseenter', (e) => showPreview(sh, it.p, e));
      t.addEventListener('mousemove', movePreview);
      t.addEventListener('mouseleave', hidePreview);
      box.append(t);
    }
    return box;
  }
  if (it.i != null) {                                   // else the guidebook's (rare weapons)
    sheetCell(s, '/item_icons.jpg', ITEM_ICONS.cell, ITEM_ICONS.cols, it.i, THUMB_SCALE);
    s.title = (it.jp ? it.jp + ' · ' : '') + 'picture: official guidebook';
  }
  return s;
}
// The pictures at full size beside the pointer.
function showPreview(pv, list, e) {
  let pop = $('thumb-pop');
  if (!pop) { pop = el('div', { id: 'thumb-pop' }); document.body.append(pop); }
  pop.replaceChildren(...list.map(([i, sex]) => el('figure', {},
    sheetCell(el('span', { class: 'thumb dark' }), '/' + pv.file, pv.cell, pv.cols, i, 1),
    el('figcaption', {}, SEX[sex] || ''))));
  pop.hidden = false;
  movePreview(e);
}
function movePreview(e) {
  const pop = $('thumb-pop');
  if (!pop) return;
  const r = pop.getBoundingClientRect();
  pop.style.left = Math.min(e.clientX + 16, innerWidth - r.width - 8) + 'px';
  pop.style.top = Math.min(e.clientY + 16, innerHeight - r.height - 8) + 'px';
}
function hidePreview() { const pop = $('thumb-pop'); if (pop) pop.hidden = true; }
const itemInfo = (code) => (ITEM_ICONS && ITEM_ICONS.items[code]) || null;
// The game's order: by class or group, then line (maker), then number.
const gameOrder = (code) => code.slice(0, 4) + code.slice(6, 8) + code.slice(4, 6);
function renderSpawnItems() {
  const cat = $('spawn-cat').value || '01', q = $('spawn-q').value.toLowerCase();
  const all = spawnItems().filter((x) => catOf(x.code) === cat);
  // the category's second level
  const sub = $('spawn-sub'), keep = sub.value;
  $('spawn-sub-l').firstChild.textContent = ((ITEM_CATS.find((c) => c[0] === cat) || [])[2] || 'Kind') + ' ';
  const keys = [...new Set(all.map((x) => subOf(x.code)))].sort();
  sub.replaceChildren(el('option', { value: '' }, 'All'), ...keys.map((k) => el('option', { value: k }, subName(all.find((x) => subOf(x.code) === k).code))));
  if ([...sub.options].some((o) => o.value === keep)) sub.value = keep;
  const rows = all.filter((x) => (!sub.value || subOf(x.code) === sub.value) &&
    (!q || `${x.name} ${x.kind} ${subName(x.code)} ${x.from} ${x.code} ${(itemInfo(x.code) || {}).jp || ''}`.toLowerCase().includes(q)));
  rows.sort((x, y) => gameOrder(x.code).localeCompare(gameOrder(y.code)));
  const kindOf = (x) => cat === '01' ? `${subName(x.code)} · ${MAKERS[x.code.slice(6, 8)] || ''}` : x.kind || subName(x.code);
  $('spawn-count-n').textContent = `${rows.length} item${rows.length === 1 ? '' : 's'}`;
  const pick = (x) => pickSpawnItem(x.code, `${x.name} (${kindOf(x)})`);
  $('spawn-items').replaceChildren(...(rows.length ? rows.map((x) => el('tr', {
      class: 'pick' + (x.code === $('spawn-code').value.toUpperCase() ? ' picked' : ''), 'data-code': x.code, tabindex: '0',
      title: `Use ${x.name}: puts ${x.code} in Item code`,
      onclick: () => pick(x), onkeydown: (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); pick(x); } } },
    el('td', { class: 'thumbcell' }, itemThumb(x.code)), el('td', {}, x.name), el('td', {}, kindOf(x)),
    el('td', {}, itemInfo(x.code) && itemInfo(x.code).rarity ? '★' + itemInfo(x.code).rarity : ''),
    el('td', { title: 'Required level: normal / extended / infinity' }, itemInfo(x.code) && itemInfo(x.code).lv ? itemInfo(x.code).lv.filter((v) => v != null).join(' / ') : ''),
    el('td', { class: 'muted' }, x.from || 'Game data'),
    el('td', {}, el('span', { class: 'mono codechip' }, x.code)),
    el('td', { class: 'usecell' }, el('button', { type: 'button', class: 'use', tabindex: '-1',
      onclick: (e) => { e.stopPropagation(); pick(x); } }, 'Use')))) :
    [el('tr', {}, el('td', { colspan: '8', class: 'muted' }, 'No items match.'))]));
}
// A row picked: its code in Item code (which flashes), the row marked, the Drop button next.
function pickSpawnItem(code, label) {
  const f = $('spawn-code');
  f.value = code;
  f.classList.remove('flash'); void f.offsetWidth; f.classList.add('flash');
  for (const r of $('spawn-items').querySelectorAll('tr.picked')) r.classList.remove('picked');
  const row = $('spawn-items').querySelector(`tr[data-code="${code}"]`);
  if (row) row.classList.add('picked');
  $('spawn-msg').textContent = `Picked ${label}: ${code}. Choose the player and press Drop.`;
  $('spawn-msg').className = 'note ok';
}
$('spawn-code').addEventListener('input', () => {   // typed by hand: the mark follows the code
  for (const r of $('spawn-items').querySelectorAll('tr.picked')) r.classList.remove('picked');
  const row = $('spawn-items').querySelector(`tr[data-code="${$('spawn-code').value.toUpperCase()}"]`);
  if (row) row.classList.add('picked');
});
$('spawn-cat').addEventListener('change', renderSpawnItems);
$('spawn-sub').addEventListener('change', renderSpawnItems);
$('spawn-q').addEventListener('input', renderSpawnItems);
renderSpawnCats();
renderSpawnItems();
$('spawn-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const m = $('spawn-msg');
  try {
    const r = await api('POST', 'spawn', { session: Number($('spawn-player').value), item: $('spawn-code').value.toUpperCase(), count: Number($('spawn-count').value) });
    m.textContent = r.message; m.className = 'note ok';
    setTimeout(checkSpawn, 1500);
  } catch (err) { m.textContent = err.message; m.className = 'note bad'; }
});
async function checkSpawn() {
  const r = await act(api('GET', 'spawn'), true);
  if (r) { $('spawn-msg').textContent = 'Last answer from the game: ' + r.message; $('spawn-msg').className = 'note'; }
}
$('spawn-check').addEventListener('click', checkSpawn);

// ---- broadcast -----------------------------------------------------------------------
function preview() { const p = $('ann-preview'); p.textContent = $('ann-text').value || 'Your announcement'; p.style.color = $('ann-color').value; }
$('ann-text').addEventListener('input', preview);
$('ann-color').addEventListener('input', preview);
$('announce-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const r = await act(api('POST', 'announce', { text: $('ann-text').value, color: $('ann-color').value }));
  if (r) $('ann-text').value = '';
  preview();
});

// ---- audit -------------------------------------------------------------------------------
async function loadAudit() {
  const rows = await act(api('GET', 'audit?limit=200&q=' + encodeURIComponent($('audit-q').value)), true);
  if (!rows) return;
  $('audit').replaceChildren(...rows.map((a) => el('tr', {},
    el('td', {}, when(a.time)), el('td', {}, a.admin), el('td', {}, el('span', { class: 'badge' }, a.action)),
    el('td', { class: 'mono' }, a.target || ''), el('td', { class: 'details' }, a.details ? JSON.stringify(a.details) : ''))));
}
$('audit-q').addEventListener('input', () => { clearTimeout(loadAudit.t); loadAudit.t = setTimeout(loadAudit, 250); });

// ---- console ---------------------------------------------------------------------------------
$('console-form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const cmd = $('console-in').value.trim();
  if (!cmd) return;
  const out = $('console-out');
  out.append(el('span', { class: 'muted' }, '> ' + cmd + '\n'));
  $('console-in').value = '';
  try { const r = await api('POST', 'rcon', { command: cmd }); out.append((r.message || '') + '\n'); }
  catch (err) { out.append(el('span', { class: 'error' }, err.message + '\n')); }
  out.scrollTop = out.scrollHeight;
});

// ---- boot ---------------------------------------------------------------------------------------
preview();
if (token) start(); else { $('login').hidden = false; }
