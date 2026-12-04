// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const LIGHTBOX_SOURCE = readFileSync(
  fileURLToPath(new URL('../website/assets/js/lightbox.js', import.meta.url)),
  'utf8',
);

function makeClassList(initial = []) {
  const set = new Set(initial);
  return {
    add(name) { set.add(name); },
    remove(name) { set.delete(name); },
    contains(name) { return set.has(name); },
    toggle(name, force) {
      if (force === undefined) {
        if (set.has(name)) { set.delete(name); return false; }
        set.add(name); return true;
      }
      if (force) set.add(name); else set.delete(name);
      return Boolean(force);
    },
  };
}

class FakeElement {
  constructor(tag, attrs = {}, text = '') {
    this.tagName = tag.toUpperCase();
    this.attributes = new Map();
    this.children = [];
    this.parentNode = null;
    this.listeners = new Map();
    this.hidden = false;
    this.disabled = false;
    this.open = false;
    this.value = '';
    this.href = '';
    this.src = '';
    this.alt = '';
    this.download = '';
    this.style = {};
    this._text = text;
    this.classList = makeClassList();
    for (const [k, v] of Object.entries(attrs)) {
      if (k === 'class') {
        for (const c of String(v).split(/\s+/).filter(Boolean)) this.classList.add(c);
      } else if (k === 'value') {
        this.value = v;
      } else if (k === 'href') {
        this.href = v;
      } else if (k === 'hidden') {
        this.hidden = Boolean(v);
      } else {
        this.attributes.set(k, String(v));
      }
    }
  }

  get className() { return ''; }
  set className(val) {
    this.classList = makeClassList(String(val).split(/\s+/).filter(Boolean));
  }

  get textContent() {
    if (this.children.length === 0) return this._text;
    return this._text + this.children.map((c) => c.textContent).join(' ');
  }

  set textContent(val) {
    this._text = String(val);
    this.children = [];
  }

  appendChild(child) {
    child.parentNode = this;
    this.children.push(child);
    return child;
  }

  removeChild(child) {
    const idx = this.children.indexOf(child);
    if (idx !== -1) this.children.splice(idx, 1);
    child.parentNode = null;
    return child;
  }

  setAttribute(k, v) { this.attributes.set(k, String(v)); }
  getAttribute(k) { return this.attributes.has(k) ? this.attributes.get(k) : null; }

  addEventListener(type, fn) {
    if (!this.listeners.has(type)) this.listeners.set(type, []);
    this.listeners.get(type).push(fn);
  }

  dispatch(type, event = {}) {
    const ev = {
      target: this,
      defaultPrevented: false,
      preventDefault() { this.defaultPrevented = true; },
      ...event,
    };
    let cur = this;
    while (cur) {
      for (const fn of cur.listeners.get(type) || []) fn(ev);
      cur = cur.parentNode;
    }
    return ev;
  }

  matches(sel) {
    if (sel === 'img') return this.tagName === 'IMG';
    if (sel === 'a.deneb-zoom') return this.tagName === 'A' && this.classList.contains('deneb-zoom');
    if (sel === '.deneb-screen') return this.classList.contains('deneb-screen');
    if (sel === '.deneb-catalog .deneb-screen') {
      return this.classList.contains('deneb-screen') && Boolean(this.closest('.deneb-catalog'));
    }
    if (sel === '.deneb-catalog') return this.classList.contains('deneb-catalog');
    if (sel === 'h3') return this.tagName === 'H3';
    if (sel === 'p') return this.tagName === 'P';
    if (sel === '.deneb-zoom-title') return this.classList.contains('deneb-zoom-title');
    if (sel === '.deneb-zoom-count') return this.classList.contains('deneb-zoom-count');
    if (sel === '.deneb-zoom-caption') return this.classList.contains('deneb-zoom-caption');
    if (sel === '.deneb-zoom-nav') return this.classList.contains('deneb-zoom-nav');
    if (sel === '[data-step="-1"]') return this.getAttribute('data-step') === '-1';
    if (sel === '[data-step="1"]') return this.getAttribute('data-step') === '1';
    if (sel === 'button[data-filter]') return this.tagName === 'BUTTON' && this.getAttribute('data-filter') !== null;
    if (sel === 'button[data-preset]') return this.tagName === 'BUTTON' && this.getAttribute('data-preset') !== null;
    const attrMatch = sel.match(/^\[([a-z0-9-]+)\]$/i);
    if (attrMatch) return this.getAttribute(attrMatch[1]) !== null;
    return false;
  }

  closest(sel) {
    let cur = this;
    while (cur) {
      if (cur.matches(sel)) return cur;
      cur = cur.parentNode;
    }
    return null;
  }

  querySelectorAll(sel) {
    const found = [];
    const walk = (node) => {
      for (const child of node.children) {
        if (child.matches(sel)) found.push(child);
        walk(child);
      }
    };
    walk(this);
    return found;
  }

  querySelector(sel) { return this.querySelectorAll(sel)[0] || null; }

  set innerHTML(html) {
    this.children = [];
    if (html.includes('deneb-zoom-shell')) {
      const shell = this.appendChild(new FakeElement('div', { class: 'deneb-zoom-shell' }));
      shell.appendChild(new FakeElement('span', { class: 'deneb-zoom-title' }));
      shell.appendChild(new FakeElement('span', { class: 'deneb-zoom-count' }));
      shell.appendChild(new FakeElement('img'));
      shell.appendChild(new FakeElement('p', { class: 'deneb-zoom-caption' }));
      const nav = shell.appendChild(new FakeElement('div', { class: 'deneb-zoom-nav' }));
      nav.appendChild(new FakeElement('button', { 'data-step': '-1' }));
      nav.appendChild(new FakeElement('button', { 'data-step': '1' }));
    }
  }

  select() {}
  click() { this.dispatch('click'); }
}

function createHarness({ clipboard, execCommand = () => true } = {}) {
  const docRoot = new FakeElement('html');
  const body = docRoot.appendChild(new FakeElement('body'));
  const timers = [];
  let nextTimerId = 1;
  const downloads = [];
  const execCalls = [];

  const document = {
    readyState: 'complete',
    body,
    addEventListener(type, fn) { docRoot.addEventListener(type, fn); },
    querySelector(sel) { return docRoot.querySelector(sel); },
    querySelectorAll(sel) { return docRoot.querySelectorAll(sel); },
    createElement(tag) {
      const el = new FakeElement(tag);
      if (tag === 'dialog') {
        el.showModal = () => { el.open = true; };
        el.close = () => { el.open = false; };
      }
      if (tag === 'a') {
        el.click = () => { downloads.push({ download: el.download, href: el.href }); };
      }
      return el;
    },
    execCommand(cmd) {
      execCalls.push(cmd);
      return execCommand(cmd);
    },
  };

  const windowObj = {
    setTimeout(fn, delay) {
      const id = nextTimerId++;
      timers.push({ id, fn, delay, cleared: false });
      return id;
    },
    clearTimeout(id) {
      for (const t of timers) if (t.id === id) t.cleared = true;
    },
  };

  const blobs = [];
  class FakeBlob {
    constructor(parts) { this.text = parts.join(''); }
  }
  const URLObj = {
    createObjectURL(blob) {
      const url = `blob:test/${blobs.length}`;
      blobs.push(blob);
      return url;
    },
    revokeObjectURL() {},
  };

  const context = vm.createContext({
    document,
    window: windowObj,
    navigator: clipboard ? { clipboard } : {},
    Blob: FakeBlob,
    URL: URLObj,
  });

  function boot() {
    vm.runInContext(LIGHTBOX_SOURCE, context);
  }

  function flushTimers() {
    for (const t of timers.splice(0)) {
      if (!t.cleared) t.fn();
    }
  }

  return { body, document, boot, timers, flushTimers, downloads, blobs, execCalls };
}

function buildGallery(body) {
  const bar = body.appendChild(new FakeElement('div', { 'data-screen-filters': '' }));
  const btnAll = bar.appendChild(new FakeElement('button', { 'data-filter': 'all', class: 'is-active' }, 'All'));
  const btnPrint = bar.appendChild(new FakeElement('button', { 'data-filter': 'printing' }, 'Printing'));
  const btnSet = bar.appendChild(new FakeElement('button', { 'data-filter': 'settings' }, 'Settings'));
  const search = bar.appendChild(new FakeElement('input', { 'data-screen-search': '' }));
  const count = body.appendChild(new FakeElement('span', { 'data-screen-count': '' }));
  const empty = body.appendChild(new FakeElement('p', { 'data-screen-empty': '', hidden: true }));

  const catalog = body.appendChild(new FakeElement('div', { class: 'deneb-catalog' }));
  const addCard = (cat, href, title, desc) => {
    const card = catalog.appendChild(new FakeElement('article', { class: 'deneb-screen', 'data-category': cat }));
    const link = card.appendChild(new FakeElement('a', {
      class: 'deneb-zoom',
      href,
      'data-title': title,
      'data-caption': desc,
    }));
    link.appendChild(new FakeElement('img'));
    card.appendChild(new FakeElement('h3', {}, title));
    card.appendChild(new FakeElement('p', {}, desc));
    return { card, link };
  };

  const c1 = addCard('printing', '/images/screens/home.png', 'Home', 'Root menu');
  const c2 = addCard('printing', '/images/screens/status.png', 'Status', 'Print progress');
  const c3 = addCard('settings', '/images/screens/network.png', 'Network', 'Wi-Fi import');

  return { bar, btnAll, btnPrint, btnSet, search, count, empty, cards: [c1, c2, c3] };
}

function buildNetForm(body, kind) {
  const root = body.appendChild(new FakeElement('div', { 'data-net-builder': kind }));
  const presets = {};
  const presetNames = kind === 'wifi' ? ['wpa2', 'static', 'wpa3', 'open'] : ['static', 'full', 'dhcp'];
  for (const name of presetNames) {
    presets[name] = root.appendChild(new FakeElement('button', {
      'data-preset': name,
      class: name === presetNames[0] ? 'is-active' : '',
      'aria-pressed': name === presetNames[0] ? 'true' : 'false',
    }, name));
  }

  const fields = {};
  const fieldDefs = kind === 'wifi'
    ? { ssid: 'MyHomeWiFi', password: 'MySecretPassword', encryption: 'auto', country: 'US', hostname: '', ip: '', netmask: '', gateway: '', dns: '', ntp: '' }
    : { hostname: '', ip: '192.168.1.100', netmask: '255.255.255.0', gateway: '192.168.1.1', dns: '8.8.8.8', ntp: '' };
  for (const [name, value] of Object.entries(fieldDefs)) {
    fields[name] = root.appendChild(new FakeElement('input', { 'data-field': name, value }));
  }

  const copyBtn = root.appendChild(new FakeElement('button', { 'data-builder-copy': '', 'data-label': 'Copy' }, 'Copy'));
  const dlBtn = root.appendChild(new FakeElement('button', { 'data-builder-download': '' }, 'Download'));
  const output = root.appendChild(new FakeElement('pre', { 'data-builder-output': '' }));
  const status = root.appendChild(new FakeElement('p', { 'data-builder-status': '', hidden: true }));
  return { root, presets, fields, copyBtn, dlBtn, output, status };
}

test('lightbox opens, steps with prev/next and arrow keys, and hides nav for a single visible screen', () => {
  const h = createHarness();
  const g = buildGallery(h.body);
  h.boot();

  const dialog = h.body.children.find((c) => c.tagName === 'DIALOG');
  assert.ok(dialog);
  const titleEl = dialog.querySelector('.deneb-zoom-title');
  const countEl = dialog.querySelector('.deneb-zoom-count');
  const navEl = dialog.querySelector('.deneb-zoom-nav');
  const nextBtn = dialog.querySelector('[data-step="1"]');

  const ev = g.cards[0].link.dispatch('click');
  assert.equal(ev.defaultPrevented, true);
  assert.equal(dialog.open, true);
  assert.equal(titleEl.textContent, 'Home');
  assert.equal(countEl.textContent, '1 / 3');
  assert.equal(navEl.hidden, false);

  nextBtn.click();
  assert.equal(titleEl.textContent, 'Status');
  assert.equal(countEl.textContent, '2 / 3');

  dialog.dispatch('keydown', { key: 'ArrowLeft' });
  assert.equal(titleEl.textContent, 'Home');

  dialog.dispatch('click');
  assert.equal(dialog.open, false);

  // Filter down to a single screen and verify single-screen nav hides cleanly.
  g.btnSet.click();
  assert.equal(g.count.textContent, 'Showing 1 of 3');
  g.cards[2].link.dispatch('click');
  assert.equal(titleEl.textContent, 'Network');
  assert.equal(countEl.textContent, '');
  assert.equal(navEl.hidden, true);
});

test('gallery filter combines category and search query and shows empty state when nothing matches', () => {
  const h = createHarness();
  const g = buildGallery(h.body);
  h.boot();

  g.btnPrint.click();
  assert.equal(g.cards[0].card.hidden, false);
  assert.equal(g.cards[1].card.hidden, false);
  assert.equal(g.cards[2].card.hidden, true);
  assert.equal(g.btnPrint.classList.contains('is-active'), true);
  assert.equal(g.btnAll.classList.contains('is-active'), false);

  g.search.value = 'nonexistent-screen';
  g.search.dispatch('input');
  assert.equal(g.count.textContent, 'Showing 0 of 3');
  assert.equal(g.empty.hidden, false);
});

test('wifi builder blocks blank SSID, omits static-only fields in DHCP mode, and clears stale presets on edit', () => {
  const h = createHarness();
  const f = buildNetForm(h.body, 'wifi');
  h.boot();

  // Clearing SSID disables export and avoids emitting an invalid config without ssid=.
  f.fields.ssid.value = '   ';
  f.fields.ssid.dispatch('input');
  assert.equal(f.copyBtn.disabled, true);
  assert.equal(f.dlBtn.disabled, true);
  assert.equal(f.output.textContent.includes('password='), false);
  assert.equal(f.status.hidden, false);
  assert.equal(f.status.classList.contains('is-error'), true);
  assert.equal(f.presets.wpa2.classList.contains('is-active'), false);
  assert.equal(f.presets.wpa2.getAttribute('aria-pressed'), 'false');

  f.dlBtn.click();
  assert.equal(h.downloads.length, 0);

  // Restore SSID, enter custom DNS without static IP -> omitted with DHCP warning.
  f.fields.ssid.value = 'WorkshopNet';
  f.fields.dns.value = '1.1.1.1';
  f.fields.dns.dispatch('input');
  assert.equal(f.copyBtn.disabled, false);
  assert.equal(f.output.textContent.includes('ssid=WorkshopNet'), true);
  assert.equal(f.output.textContent.includes('dns='), false);
  assert.equal(f.status.hidden, false);
  assert.equal(f.status.classList.contains('is-warn'), true);

  // Static preset sets active button and includes DNS; subsequent edit clears preset indicator.
  f.presets.static.click();
  assert.equal(f.presets.static.classList.contains('is-active'), true);
  assert.equal(f.output.textContent.includes('ip=10.0.0.50'), true);
  assert.equal(f.output.textContent.includes('dns=10.0.0.1 8.8.8.8'), true);
  assert.equal(f.status.hidden, true);

  f.fields.hostname.value = 'CustomPrinter';
  f.fields.hostname.dispatch('input');
  assert.equal(f.presets.static.classList.contains('is-active'), false);
  assert.equal(f.presets.static.getAttribute('aria-pressed'), 'false');
});

test('ethernet builder omits DNS/netmask/gateway when IP is cleared and supports DHCP reset preset', () => {
  const h = createHarness();
  const f = buildNetForm(h.body, 'eth');
  h.boot();

  f.fields.ip.value = '';
  f.fields.ip.dispatch('input');
  assert.equal(f.copyBtn.disabled, false);
  assert.equal(f.output.textContent.includes('dns='), false);
  assert.equal(f.output.textContent.includes('netmask='), false);
  assert.equal(f.output.textContent.includes('gateway='), false);
  assert.equal(f.status.classList.contains('is-warn'), true);

  f.presets.dhcp.click();
  assert.equal(f.output.textContent, '# Omit ip= to reset Ethernet to DHCP\n');
  assert.equal(f.status.hidden, true);
});

test('copy falls back to execCommand when Clipboard API rejects and ignores stale overlapping copy callbacks', async () => {
  let rejectFirst;
  let resolveSecond;
  let calls = 0;
  const clipboard = {
    writeText() {
      calls += 1;
      if (calls === 1) {
        return new Promise((_res, rej) => { rejectFirst = rej; });
      }
      return new Promise((res) => { resolveSecond = res; });
    },
  };

  const h = createHarness({ clipboard, execCommand: () => true });
  const f = buildNetForm(h.body, 'eth');
  h.boot();

  // Start first copy, then immediately start a second copy before first settles.
  f.copyBtn.click();
  f.copyBtn.click();

  // Resolve the newer second copy first -> button shows Copied ✓.
  resolveSecond();
  await Promise.resolve();
  assert.equal(f.copyBtn.textContent, 'Copied ✓');

  // Now reject the stale first copy -> must not trigger fallback or overwrite button.
  rejectFirst(new Error('denied'));
  await Promise.resolve();
  assert.equal(h.execCalls.length, 0);
  assert.equal(f.copyBtn.textContent, 'Copied ✓');

  h.flushTimers();
  assert.equal(f.copyBtn.textContent, 'Copy');

  // Verify non-overlapping Clipboard API rejection uses the execCommand fallback.
  const h2 = createHarness({
    clipboard: { writeText: () => Promise.reject(new Error('denied')) },
    execCommand: () => true,
  });
  const f2 = buildNetForm(h2.body, 'eth');
  h2.boot();
  f2.copyBtn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.deepEqual(h2.execCalls, ['copy']);
  assert.equal(f2.copyBtn.textContent, 'Copied ✓');
});
