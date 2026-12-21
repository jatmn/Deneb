// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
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
    if (sel === '.hextra-tabs-panel') return this.classList.contains('hextra-tabs-panel');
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

function createHarness({ clipboard, execCommand = () => true, hash = '', readyState = 'complete' } = {}) {
  const docRoot = new FakeElement('html');
  const body = docRoot.appendChild(new FakeElement('body'));
  const timers = [];
  let nextTimerId = 1;
  const downloads = [];
  const execCalls = [];
  const winListeners = new Map();

  const findById = (node, id) => {
    for (const child of node.children) {
      if (child.getAttribute('id') === id) return child;
      const found = findById(child, id);
      if (found) return found;
    }
    return null;
  };

  const document = {
    readyState,
    body,
    addEventListener(type, fn) { docRoot.addEventListener(type, fn); },
    dispatch(type) { docRoot.dispatch(type); },
    getElementById(id) { return findById(docRoot, id); },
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
    location: { hash },
    addEventListener(type, fn) {
      if (!winListeners.has(type)) winListeners.set(type, []);
      winListeners.get(type).push(fn);
    },
    dispatch(type) {
      for (const fn of winListeners.get(type) || []) fn();
    },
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

  return { body, document, window: windowObj, boot, timers, flushTimers, downloads, blobs, execCalls };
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

test('touchscreen gallery counts match the published examples and their categories', () => {
  const guide = readFileSync(new URL('../website/content/docs/touchscreen.md', import.meta.url), 'utf8');
  const cards = [...guide.matchAll(/<article class="deneb-screen" data-category="([^"]+)">/g)];
  const counts = new Map([['all', cards.length]]);
  for (const [, category] of cards) counts.set(category, (counts.get(category) ?? 0) + 1);
  for (const [, category, count] of guide.matchAll(/data-filter="([^"]+)"[^>]*>[^<]*\((\d+)\)/g)) {
    assert.equal(Number(count), counts.get(category), category);
    counts.delete(category);
  }
  assert.equal(counts.size, 0, 'each group needs a filter');
  assert.ok(guide.includes('Showing ' + cards.length + ' of ' + cards.length));
  assert.ok(guide.includes('href="/images/screens/lan-history.png"'));
});

test('every touchscreen capture is a native 320×240 PNG linked from the guide', () => {
  const dir = new URL('../docs/touchscreen-screens/', import.meta.url);
  const guide = readFileSync(new URL('../website/content/docs/touchscreen.md', import.meta.url), 'utf8');
  const linked = new Set([...guide.matchAll(/\/images\/screens\/([a-z0-9-]+\.png)/g)].map(match => match[1]));
  const images = readdirSync(dir).filter(name => name.endsWith('.png'));
  assert.deepEqual(linked, new Set(images));
  for (const name of images) {
    const png = readFileSync(new URL(name, dir));
    assert.equal(png.subarray(0, 8).toString('hex'), '89504e470d0a1a0a', name);
    assert.equal(png.readUInt32BE(16), 320, name);
    assert.equal(png.readUInt32BE(20), 240, name);
  }
});

test('gallery filter combines category and search query and handles both positive matches and empty state', () => {
  const h = createHarness();
  const g = buildGallery(h.body);
  h.boot();

  g.btnPrint.click();
  assert.equal(g.cards[0].card.hidden, false);
  assert.equal(g.cards[1].card.hidden, false);
  assert.equal(g.cards[2].card.hidden, true);
  assert.equal(g.btnPrint.classList.contains('is-active'), true);
  assert.equal(g.btnAll.classList.contains('is-active'), false);

  // Positive match: known title/caption inside selected category stays visible.
  g.search.value = 'Status';
  g.search.dispatch('input');
  assert.equal(g.count.textContent, 'Showing 1 of 3');
  assert.equal(g.cards[0].card.hidden, true);
  assert.equal(g.cards[1].card.hidden, false);
  assert.equal(g.cards[2].card.hidden, true);
  assert.equal(g.empty.hidden, true);

  // Switching category to settings excludes Status even though it matches the query.
  g.btnSet.click();
  assert.equal(g.count.textContent, 'Showing 0 of 3');
  assert.equal(g.empty.hidden, false);

  // Positive match in settings category.
  g.search.value = 'network';
  g.search.dispatch('input');
  assert.equal(g.count.textContent, 'Showing 1 of 3');
  assert.equal(g.cards[2].card.hidden, false);
  assert.equal(g.empty.hidden, true);

  // Negative case: nonexistent query reveals empty state.
  g.search.value = 'nonexistent-screen';
  g.search.dispatch('input');
  assert.equal(g.count.textContent, 'Showing 0 of 3');
  assert.equal(g.empty.hidden, false);
});

function visibleText(html) {
  return html.replace(/<[^>]*>/g, ' ').replace(/&amp;/g, '&').replace(/\s+/g, ' ').trim();
}

function buildPublishedGallery(body) {
  const guide = readFileSync(new URL('../website/content/docs/touchscreen.md', import.meta.url), 'utf8');
  const bar = body.appendChild(new FakeElement('div', { 'data-screen-filters': '' }));
  const buttons = {};
  for (const [, group] of guide.matchAll(/data-filter="([^"]+)"/g)) {
    buttons[group] = bar.appendChild(new FakeElement('button', { 'data-filter': group }, group));
  }
  const search = bar.appendChild(new FakeElement('input', { 'data-screen-search': '' }));
  const count = body.appendChild(new FakeElement('span', { 'data-screen-count': '' }));
  const catalog = body.appendChild(new FakeElement('div', { class: 'deneb-catalog' }));
  const cards = [];
  const articles = /<article class="deneb-screen" data-category="([^"]+)">([\s\S]*?)<\/article>/g;
  for (const [, category, inner] of guide.matchAll(articles)) {
    const [, attrs, zoomInner] = inner.match(/<a class="deneb-zoom" ([^>]*)>([\s\S]*?)<\/a>/);
    const attr = (name) => attrs.match(new RegExp(`${name}="([^"]*)"`))[1];
    const card = catalog.appendChild(new FakeElement('article', { class: 'deneb-screen', 'data-category': category }));
    // Only text nodes count toward the search, as with the browser's textContent; attributes do not.
    const link = card.appendChild(new FakeElement('a', {
      class: 'deneb-zoom',
      href: attr('href'),
      'data-title': attr('data-title'),
      'data-caption': attr('data-caption'),
    }, visibleText(zoomInner)));
    link.appendChild(new FakeElement('img'));
    const after = inner.slice(inner.indexOf('</a>') + 4);
    card.appendChild(new FakeElement('div', {}, visibleText(after)));
    cards.push({ card, link, href: attr('href') });
  }
  return { buttons, search, count, cards };
}

test('searching the published gallery for setup keeps every first-run screen in order and reachable in the lightbox', () => {
  const firstRun = [
    ['/images/screens/setup-welcome.png', 'Welcome to Deneb'],
    ['/images/screens/setup-ready.png', 'Print storage ready'],
    ['/images/screens/setup-network.png', 'Use a trusted network'],
    ['/images/screens/setup-unsaved.png', 'Setup could not be saved'],
  ];
  for (const group of ['all', 'settings']) {
    const h = createHarness();
    const g = buildPublishedGallery(h.body);
    h.boot();
    const dialog = h.body.children.find((c) => c.tagName === 'DIALOG');
    const titleEl = dialog.querySelector('.deneb-zoom-title');
    const captionEl = dialog.querySelector('.deneb-zoom-caption');
    const countEl = dialog.querySelector('.deneb-zoom-count');
    const nextBtn = dialog.querySelector('[data-step="1"]');

    g.buttons[group].click();
    g.search.value = 'setup';
    g.search.dispatch('input');
    const shown = g.cards.filter((c) => !c.card.hidden).map((c) => c.href);
    const wanted = firstRun.map(([href]) => href);
    assert.deepEqual(shown.filter((href) => wanted.includes(href)), wanted, group);

    const first = shown.indexOf(wanted[0]);
    g.cards.find((c) => c.href === wanted[0]).link.dispatch('click');
    assert.equal(dialog.open, true);
    for (const [i, [, title]] of firstRun.entries()) {
      if (i > 0) nextBtn.click();
      assert.equal(titleEl.textContent, title, group);
      assert.equal(countEl.textContent, `${first + i + 1} / ${shown.length}`, group);
      assert.match(captionEl.textContent, /setup/i, `${group}: ${title} zoom caption`);
    }
  }
});

test('the setup network card states the installed warning without the screenshot', () => {
  const locale = readFileSync(new URL('../ui/src/locale.c', import.meta.url), 'utf8');
  const [, warning] = locale.match(/\{"setup\.trust", "([^"]*)"\}/);
  const [, password] = warning.match(/default root password \((\w+)\)/);
  const h = createHarness();
  const g = buildPublishedGallery(h.body);
  h.boot();
  const dialog = h.body.children.find((c) => c.tagName === 'DIALOG');
  const card = g.cards.find((c) => c.href === '/images/screens/setup-network.png');
  card.link.dispatch('click');
  const zoom = dialog.querySelector('.deneb-zoom-caption').textContent;
  const visible = card.card.children[1].textContent;
  for (const [where, text] of [['zoom caption', zoom], ['card text', visible]]) {
    assert.match(text, /anyone on the local network can send (print )?jobs/i, where);
    assert.match(text, /Open Access[^.]*enable SSH/, where);
    assert.match(text, new RegExp(`change the default root password \\(${password}\\)`, 'i'), where);
    assert.match(text, /Tap Finish to save setup/, where);
  }
});

test('builders reject malformed network syntax and firmware parser buffer overruns', () => {
  const h = createHarness();
  const wifi = buildNetForm(h.body, 'wifi');
  const eth = buildNetForm(h.body, 'eth');
  h.boot();

  // An SSID is at most 32 bytes. Count UTF-8 bytes, not UTF-16 units.
  wifi.fields.ssid.value = 'é'.repeat(16); // 32 UTF-8 bytes
  wifi.fields.ssid.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, false);
  wifi.fields.ssid.value = 'é'.repeat(16) + 'x'; // 33 UTF-8 bytes
  wifi.fields.ssid.dispatch('input');
  assert.equal(wifi.copyBtn.disabled, true);
  assert.equal(wifi.dlBtn.disabled, true);
  assert.equal(wifi.status.classList.contains('is-error'), true);

  // Restore valid SSID and verify invalid country code, bad IPv4, bad netmask, bad DNS, bad hostname, bad NTP.
  wifi.fields.ssid.value = 'ValidNet';
  wifi.fields.country.value = 'U';
  wifi.fields.country.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.country.value = 'US';
  wifi.fields.encryption.value = 'none';
  wifi.fields.password.value = 'secret';
  wifi.fields.encryption.dispatch('change');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.password.value = '';
  wifi.fields.encryption.value = 'psk2';
  wifi.fields.encryption.dispatch('change');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.presets.static.click();
  assert.equal(wifi.dlBtn.disabled, false);

  wifi.fields.ip.value = '999.168.1.1';
  wifi.fields.ip.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.ip.value = '10.0.0.50';
  wifi.fields.netmask.value = '255.0.255.0'; // non-contiguous mask
  wifi.fields.netmask.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.netmask.value = '255.255.255.0';
  wifi.fields.dns.value = '10.0.0.1 not-an-ip';
  wifi.fields.dns.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.dns.value = '10.0.0.1';
  wifi.fields.hostname.value = 'bad host!';
  wifi.fields.hostname.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.hostname.value = 'Printer-3D-01';
  wifi.fields.ntp.value = 'bad ntp/host';
  wifi.fields.ntp.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.ntp.value = '0.us.pool.ntp.org 1.us.pool.ntp.org';
  wifi.fields.ntp.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, false);

  // Ethernet malformed gateway blocks export.
  eth.fields.gateway.value = '192.168.1';
  eth.fields.gateway.dispatch('input');
  assert.equal(eth.copyBtn.disabled, true);
  assert.equal(eth.dlBtn.disabled, true);
});

test('clipboard writes are serialized so newer configs commit last and edits cancel pending copies', async () => {
  const written = [];
  const resolvers = [];
  const rejectors = [];
  const clipboard = {
    writeText(text) {
      written.push(text);
      return new Promise((res, rej) => {
        resolvers.push(res);
        rejectors.push(rej);
      });
    },
  };

  const h = createHarness({ clipboard, execCommand: () => true });
  const f = buildNetForm(h.body, 'eth');
  h.boot();

  // First copy starts immediately with ip=192.168.1.100.
  f.copyBtn.click();
  assert.equal(written.length, 1);
  assert.equal(written[0].includes('ip=192.168.1.100'), true);

  // Edit field while copy #1 is still in flight -> cancels copy #1.
  f.fields.ip.value = '192.168.1.101';
  f.fields.ip.dispatch('input');

  // Start copy #2 with ip=192.168.1.101 -> queued until copy #1 settles (never concurrent).
  f.copyBtn.click();
  assert.equal(written.length, 1);

  // Settle copy #1 with rejection -> must NOT run execCommand fallback for stale text; dispatches copy #2 instead.
  rejectors[0](new Error('denied'));
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(h.execCalls.length, 0);
  assert.equal(written.length, 2);
  assert.equal(written[1].includes('ip=192.168.1.101'), true);

  // Resolve copy #2 -> feedback shows Copied ✓ and resets after timer.
  resolvers[1]();
  await Promise.resolve();
  assert.equal(f.copyBtn.textContent, 'Copied ✓');

  // Editing while feedback is shown resets button immediately; timer no longer clobbers later state.
  f.fields.ip.value = '192.168.1.102';
  f.fields.ip.dispatch('input');
  assert.equal(f.copyBtn.textContent, 'Copy');
  h.flushTimers();
  assert.equal(f.copyBtn.textContent, 'Copy');

  // Verify field edit during a pending copy suppresses fallback AND feedback when the stale write rejects.
  f.copyBtn.click();
  assert.equal(written.length, 3);
  f.presets.full.click();
  rejectors[2](new Error('denied'));
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(h.execCalls.length, 0);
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

test('wifi builder enforces WPA/WPA2 PSK format and normalizes tabbed DNS/NTP lists to spaces', () => {
  const h = createHarness();
  const wifi = buildNetForm(h.body, 'wifi');
  const eth = buildNetForm(h.body, 'eth');
  h.boot();

  // Auto + short password infers psk2 -> must be rejected.
  wifi.fields.encryption.value = 'auto';
  wifi.fields.password.value = 'short';
  wifi.fields.password.dispatch('input');
  assert.equal(wifi.copyBtn.disabled, true);
  assert.equal(wifi.dlBtn.disabled, true);
  assert.equal(wifi.status.classList.contains('is-error'), true);

  // Explicit psk also rejects <8 chars and >63 non-hex chars, accepts 64-digit hex PSK.
  wifi.fields.encryption.value = 'psk';
  wifi.fields.encryption.dispatch('change');
  assert.equal(wifi.dlBtn.disabled, true);

  wifi.fields.password.value = 'a'.repeat(64); // valid 64-hex PSK
  wifi.fields.password.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, false);

  wifi.fields.password.value = 'z'.repeat(64); // 64 non-hex chars -> invalid
  wifi.fields.password.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, true);

  // WEP takes 5 or 13 characters, or 10 or 26 hex digits.
  wifi.fields.encryption.value = 'wep';
  wifi.fields.encryption.dispatch('change');
  for (const [key, ok] of [['abcd', false], ['abcde', true], ['abcdefghijklm', true],
                           ['0123456789', true], ['012345678g', false], ['a'.repeat(26), true]]) {
    wifi.fields.password.value = key;
    wifi.fields.password.dispatch('input');
    assert.equal(wifi.dlBtn.disabled, !ok, key);
  }

  // Pasted tabs in DNS and NTP are normalized to single spaces for firmware strtok(" ,;").
  wifi.fields.encryption.value = 'auto';
  wifi.fields.password.value = 'ValidPass123';
  wifi.fields.ip.value = '10.0.0.50';
  wifi.fields.dns.value = '1.1.1.1\t8.8.8.8,9.9.9.9';
  wifi.fields.ntp.value = '0.us.pool.ntp.org\t1.us.pool.ntp.org';
  wifi.fields.ntp.dispatch('input');
  assert.equal(wifi.dlBtn.disabled, false);
  assert.equal(wifi.output.textContent.includes('dns=1.1.1.1 8.8.8.8 9.9.9.9\n'), true);
  assert.equal(wifi.output.textContent.includes('ntp=0.us.pool.ntp.org 1.us.pool.ntp.org\n'), true);
  assert.equal(wifi.output.textContent.includes('\t'), false);

  eth.fields.dns.value = '8.8.8.8\t8.8.4.4';
  eth.fields.ntp.value = '0.us.pool.ntp.org\t1.us.pool.ntp.org';
  eth.fields.ntp.dispatch('input');
  assert.equal(eth.dlBtn.disabled, false);
  assert.equal(eth.output.textContent.includes('dns=8.8.8.8 8.8.4.4\n'), true);
  assert.equal(eth.output.textContent.includes('ntp=0.us.pool.ntp.org 1.us.pool.ntp.org\n'), true);
  assert.equal(eth.output.textContent.includes('\t'), false);
});

test('OS fragment hash waits for DOMContentLoaded after deferred Hextra tabs init and handles hashchange', () => {
  // Mirror production order: lightbox.js (defer in <head>) runs with readyState='interactive'
  // BEFORE Hextra's main.js (defer in <body>) restores saved OS preference and attaches click handlers.
  const h = createHarness({ hash: '#windows-with-debian-wsl-2', readyState: 'interactive' });
  const scrolled = [];
  const clicked = [];

  const tabLinux = h.body.appendChild(new FakeElement('button', {
    id: 'tabs-tab-0',
    class: 'hextra-tabs-toggle',
    'data-state': 'selected',
  }, 'Native Debian / Linux'));
  const tabWin = h.body.appendChild(new FakeElement('button', {
    id: 'tabs-tab-1',
    class: 'hextra-tabs-toggle',
  }, 'Windows PowerShell'));

  const panelLinux = h.body.appendChild(new FakeElement('div', {
    class: 'hextra-tabs-panel',
    'aria-labelledby': 'tabs-tab-0',
  }));
  const hLinux = panelLinux.appendChild(new FakeElement('h3', { id: 'native-debianlinux' }, 'Native Debian/Linux'));
  hLinux.scrollIntoView = () => { scrolled.push('native-debianlinux'); };

  const panelWin = h.body.appendChild(new FakeElement('div', {
    class: 'hextra-tabs-panel',
    'aria-labelledby': 'tabs-tab-1',
  }));
  const hWin = panelWin.appendChild(new FakeElement('h3', { id: 'windows-with-debian-wsl-2' }, 'Windows with Debian WSL 2'));
  hWin.scrollIntoView = () => { scrolled.push('windows-with-debian-wsl-2'); };

  // 1. lightbox.js executes first (before Hextra installs tab handlers) -> must NOT click yet.
  h.boot();
  assert.deepEqual(clicked, []);
  assert.deepEqual(scrolled, []);

  // 2. Hextra's tabs.js runs next: restores saved Linux tab and installs click listeners.
  tabLinux.setAttribute('data-state', 'selected');
  tabWin.setAttribute('data-state', '');
  tabLinux.addEventListener('click', () => {
    clicked.push('linux');
    tabLinux.setAttribute('data-state', 'selected');
    tabWin.setAttribute('data-state', '');
  });
  tabWin.addEventListener('click', () => {
    clicked.push('windows');
    tabWin.setAttribute('data-state', 'selected');
    tabLinux.setAttribute('data-state', '');
  });

  // 3. DOMContentLoaded fires after all deferred scripts -> activates Windows tab and scrolls.
  h.document.dispatch('DOMContentLoaded');
  assert.deepEqual(clicked, ['windows']);
  assert.deepEqual(scrolled, ['windows-with-debian-wsl-2']);
  assert.equal(tabWin.getAttribute('data-state'), 'selected');

  // 4. Subsequent hashchange switches back to Linux tab and scrolls to Linux anchor.
  h.window.location.hash = '#native-debianlinux';
  h.window.dispatch('hashchange');
  assert.deepEqual(clicked, ['windows', 'linux']);
  assert.deepEqual(scrolled, ['windows-with-debian-wsl-2', 'native-debianlinux']);
  assert.equal(tabLinux.getAttribute('data-state'), 'selected');
});
