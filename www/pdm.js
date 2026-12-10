// PDM page: the configuration (which base CAN ID to listen to, the channel names), the live
// state of the 16 channels and the on/off switches. The protocol and the JSON format are in
// common/config/pdm.h; the same switches are the "pdm" widgets of the dash screens.

const $ = (id) => document.getElementById(id);
const CH = 16;

let cfg = null;      // the configuration being edited: {enabled, base_id, timeout, names[16]}
let loaded = '';     // ... and as it is on the dash
let state = null;    // the last /api/pdm/state reply
let pollTimer = null;

const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

function parseId(s) {
  s = String(s).trim();
  if (s === '') return NaN;
  const n = /^0x/i.test(s) ? parseInt(s, 16) : parseInt(s, 10);
  return Number.isFinite(n) ? n : NaN;
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
function collect() {
  return {
    version: 1,
    enabled: $('enabled').checked,
    base_id: $('base').value.trim(),
    timeout: Number($('timeout').value) || 1500,
    names: [...document.querySelectorAll('#channels input[data-name]')].map((el) => el.value.trim()),
  };
}

function validate(c) {
  const id = parseId(c.base_id);
  if (Number.isNaN(id) || id < 0 || id > 0x7EE) return t('pdm_e_base');
  if (!(c.timeout >= 100 && c.timeout <= 60000)) return t('pdm_e_timeout');
  if (c.names.some((n) => n.length > 15)) return t('pdm_e_name');
  return null;
}

function toJson(c) {
  const id = parseId(c.base_id);
  return JSON.stringify({ version: 1, enabled: c.enabled, base_id: '0x' + id.toString(16).toUpperCase(), timeout: c.timeout,
                          names: c.names.map((n, i) => n || 'CH' + (i + 1)) });
}

function fill(c) {
  $('enabled').checked = !!c.enabled;
  $('base').value = typeof c.base_id === 'number' ? '0x' + c.base_id.toString(16).toUpperCase() : String(c.base_id || '0x600');
  $('timeout').value = c.timeout === undefined ? 1500 : c.timeout;
  const names = c.names || [];
  document.querySelectorAll('#channels input[data-name]').forEach((el, i) => { el.value = names[i] || 'CH' + (i + 1); });
}

async function load() {
  const r = await api('GET', '/api/pdm');
  if (!r.ok) { toast(t('pdm_err_load'), false); return; }
  cfg = typeof r.data === 'string' ? JSON.parse(r.data) : r.data;
  loaded = toJson({ enabled: !!cfg.enabled, base_id: String(cfg.base_id), timeout: cfg.timeout, names: normNames(cfg.names) });
  fill(cfg);
}

function normNames(names) {
  const out = [];
  for (let i = 0; i < CH; i++) out.push((names && names[i]) || 'CH' + (i + 1));
  return out;
}

async function save() {
  const c = collect();
  const err = validate(c);
  if (err) { toast(err, false); return; }
  const json = toJson(c);
  const r = await api('POST', '/api/pdm', json);
  if (!r.ok) { toast(errText(r), false); return; }
  loaded = json;
  toast(t('pdm_applied'));
  poll();
}

async function resetDefaults() {
  if (!confirm(t('pdm_confirm_defaults'))) return;
  const r = await api('POST', '/api/pdm/reset');
  if (!r.ok) { toast(errText(r), false); return; }
  await load();
  toast(t('pdm_applied'));
}

// ---------------------------------------------------------------------------
// The channels table and the live state
// ---------------------------------------------------------------------------
function buildRows() {
  $('channels').innerHTML = Array.from({ length: CH }, (_, i) => {
    const n = i + 1;
    return `<tr data-ch="${n}">` +
      `<td class="text-muted">${n}</td>` +
      `<td><input class="form-control form-control-sm" data-name maxlength="15" style="min-width:8rem"></td>` +
      `<td><span class="badge text-bg-secondary" data-state>-</span></td>` +
      `<td data-current>-</td>` +
      `<td data-error></td>` +
      `<td><div class="form-check form-switch mb-0"><input class="form-check-input" type="checkbox" data-switch data-ch="${n}"></div></td>` +
      `</tr>`;
  }).join('');
  document.querySelectorAll('#channels [data-switch]').forEach((el) => {
    el.addEventListener('change', () => toggle(Number(el.dataset.ch), el.checked));
  });
  stackLabels($('chTable'));   // the rows become cards on a phone
}

const MODE_KEYS = ['pdm_off', 'pdm_on', 'pdm_blink'];
const MODE_CLASS = ['text-bg-secondary', 'text-bg-success', 'text-bg-info'];

function renderState() {
  const enabled = state ? state.enabled : false;
  const chs = state && state.ch ? state.ch : [];
  document.querySelectorAll('#channels tr').forEach((tr, i) => {
    const st = chs[i] || {};
    const badge = tr.querySelector('[data-state]');
    const cur = tr.querySelector('[data-current]');
    const err = tr.querySelector('[data-error]');
    const sw = tr.querySelector('[data-switch]');
    if (!enabled || !st.valid) {
      badge.className = 'badge text-bg-secondary';
      badge.textContent = t(enabled ? 'pdm_nodata' : 'pdm_disabled');
      cur.textContent = '-';
      err.textContent = '';
    } else {
      badge.className = 'badge ' + (st.err ? 'text-bg-danger' : MODE_CLASS[st.mode & 3]);
      badge.textContent = st.err ? '' : t(MODE_KEYS[st.mode & 3]);
      cur.textContent = st.a.toFixed(2) + ' A';
      err.textContent = st.err ? t('pdm_err_' + st.err) : '';
      err.className = st.err ? 'text-danger' : '';
    }
    sw.checked = !!(st.valid && (st.mode === 1 || st.mode === 2));
    sw.disabled = !enabled;
  });

  const sys = state && state.sys ? state.sys : {};
  const badge = $('sysBadge');
  badge.className = 'badge ms-auto ' + (sys.valid ? 'text-bg-success' : 'text-bg-secondary');
  badge.textContent = t(sys.valid ? 'pdm_live' : 'pdm_nodata');
  const faults = [];
  for (let i = 0; i < CH; i++) if (sys.faults && (sys.faults >> i) & 1) faults.push('CH' + (i + 1));
  $('sys').innerHTML = sys.valid
    ? `<dt>${t('pdm_batt')}</dt><dd>${sys.batt.toFixed(2)} V</dd>` +
      `<dt>${t('pdm_temps')}</dt><dd>${sys.mcu} / ${sys.ext} °C</dd>` +
      `<dt>${t('pdm_faults')}</dt><dd>${faults.length ? esc(faults.join(', ')) : t('pdm_no_faults')}</dd>`
    : `<dt>${t('pdm_sys')}</dt><dd>${t(enabled ? 'pdm_nodata' : 'pdm_disabled')}</dd>`;
  $('chState').textContent = enabled ? '' : t('pdm_disabled_hint');
}

async function poll() {
  const r = await api('GET', '/api/pdm/state');
  if (r.ok) {
    state = r.data;
    renderState();
  }
}

async function toggle(ch, on) {
  const r = await api('POST', '/api/pdm/set', { ch, on });
  if (!r.ok) {
    toast(errText(r), false);
  }
  setTimeout(poll, 250);  // the state frame catches up with the command
  poll();
}

// ---------------------------------------------------------------------------
function onLangChange() { renderState(); }

window.addEventListener('DOMContentLoaded', () => {
  navbar('/pdm.html');
  buildRows();
  load();
  poll();
  pollTimer = setInterval(poll, 1000);
  $('save').addEventListener('click', save);
  $('saveNames').addEventListener('click', save);
  $('defaults').addEventListener('click', resetDefaults);
  document.addEventListener('visibilitychange', () => {
    clearInterval(pollTimer);
    if (!document.hidden) { poll(); pollTimer = setInterval(poll, 1000); }
  });
});
