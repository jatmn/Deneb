/* SPDX-License-Identifier: MPL-2.0 */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const context = {};
vm.createContext(context);
vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/ui.js'), 'utf8'), context);
const ui = context.Deneb.ui;
const idle = {status: 'idle', connected: true, is_printing: false, is_paused: false, has_error: false};
/* Motion controls follow the backend's manual admission while a queued
 * operation (for example Home after its RPC returned) still runs. */
assert.equal(ui.motionAllowed(Object.assign({}, idle, {manual_action_allowed: false})), false);
assert.equal(ui.motionAllowed(Object.assign({}, idle, {manual_action_allowed: true})), true);
assert.equal(ui.motionAllowed(idle), true, 'older status without the field keeps prior behavior');

/* Live events should update the open controls without repeatedly announcing
 * the same status. Keep the newest position when returning from another tab. */
const jog = {disabled: true};
let announcements = 0;
const fields = {
    'status-dot': {},
    'status-text': {
        get textContent() { return this.value; },
        set textContent(value) { this.value = value; announcements++; }
    },
    'motion-pos-x': {},
    'motion-note': {classList: {toggle() {}}}
};
context.document = {
    getElementById: id => fields[id] || null,
    querySelectorAll: selector => selector === '[data-motion-btn]' ? [jog] : []
};
context.Deneb.i18n = {t: (key, fallback) => fallback};
ui.currentPage = 'control';
ui.updateStatus({...idle, pos_x: 12});
assert.equal(jog.disabled, false);
assert.equal(fields['motion-pos-x'].textContent, '12.0');
ui.updateStatus({...idle, pos_x: 13, manual_action_allowed: false});
assert.equal(announcements, 1);
assert.equal(jog.disabled, true);
assert.equal(fields['motion-pos-x'].textContent, '13.0');
ui.currentPage = 'settings';
ui.updateStatus({...idle, status: 'paused', pos_x: 14});
assert.equal(fields['status-text'].textContent, 'paused');
assert.equal(fields['motion-pos-x'].textContent, '13.0');
context.window = {scrollTo() {}};
context.Deneb.i18n.apply = () => {};
fields.content = {};
ui.setTrustedStaticHtml = (content, html) => {
    assert.equal(content, fields.content);
    assert.match(html, /id="motion-pos-x"/);
    fields['motion-pos-x'] = {};
};
ui.showPage('control');
assert.equal(fields['motion-pos-x'].textContent, '14.0');
assert.equal(jog.disabled, true);

ui.currentPage = 'status';
fields['progress-fill'] = {style: {}};
fields['abort-print-btn'] = {disabled: true};
const heating = Object.assign({}, idle, {status: 'heating', native_stop_allowed: true});
assert.equal(ui.motionAllowed(heating), false, 'standalone heat must not allow travel');
ui.updateStatus(heating);
assert.equal(fields['abort-print-btn'].disabled, false, 'standalone heat remains stoppable');
ui.updateStatus(idle);
assert.equal(fields['abort-print-btn'].disabled, true);
fields['connection-help'] = {};
ui.updateStatus({status: 'offline', connected: false, serviceUnavailable: true});
assert.equal(fields.content.hidden, true);
assert.equal(fields['connection-help'].hidden, false);
ui.updateStatus(idle);
assert.equal(fields.content.hidden, false);
assert.equal(fields['connection-help'].hidden, true);
// Live updates also work in the read-only dashboard, which omits Stop.
context.Deneb.ramPreview = true;
assert.doesNotMatch(ui.pages.status(), /abort-print-btn/);
delete fields['abort-print-btn'];
fields['nozzle-temp'] = {};
ui.updateStatus({...idle, nozzle_temp_cur: 22});
ui.updateStatus({...idle, nozzle_temp_cur: 23});
assert.equal(fields['nozzle-temp'].textContent, '23.0');
context.Deneb.ramPreview = false;
assert.match(ui.pages.status(), /abort-print-btn/);
// Render with the exact Web resources served by the locale endpoint.
context.localStorage = {getItem: () => null};
vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/i18n.js'), 'utf8'), context);
const locales = path.join(__dirname, '../www/locales');
const catalogs = fs.readdirSync(locales).filter(name => name.endsWith('.json'));
assert.ok(catalogs.includes('en.json'));
for (const name of catalogs) {
    const strings = JSON.parse(fs.readFileSync(path.join(locales, name), 'utf8'));
    assert.ok(strings['status.heating'] && strings['web.setup.pair'] && strings['web.settings.retry'], name);
    assert.deepEqual(Object.keys(strings).sort(), Object.keys(require('../www/locales/en.json')).sort());
    if (!name.startsWith('en')) {
        assert.notEqual(strings['web.nav.settings'], 'Settings', name);
        assert.notEqual(strings['web.control.confirm_abort'], 'Are you sure you want to cancel the print?', name);
    }
    context.Deneb.i18n.strings = strings;
    ui.updateStatus(heating);
    assert.equal(fields['status-text'].textContent, strings['status.heating'], name);
}

// Only the visible current job changes on a status event. Count writes, not
// just equal output, so a renderer that rebuilds the row fails this test.
let writes = 0;
function element() {
    let text = '';
    let width;
    return {
        childNodes: [],
        get firstChild() { return this.childNodes[0]; },
        get textContent() { return text; },
        set textContent(value) { writes++; this.childNodes = []; text = value; },
        style: {
            get width() { return width; },
            set width(value) { writes++; width = value; }
        },
        appendChild(child) { writes++; this.childNodes.push(child); },
        setAttribute(name, value) { this[name] = value; },
        getAttribute(name) { return this[name]; }
    };
}
fields['jobs-current'] = element();
context.document.createElement = element;
ui.currentPage = 'jobs';
const print = {...idle, is_printing: true, status: 'printing', progress: 0.4,
    name: 'part', time_left: 200, time_total: 400};
ui.updateStatus(print);
const row = fields['jobs-current'].firstChild;
writes = 0;
ui.updateStatus({...print, time_left: 199});
assert.equal(writes, 0);
ui.updateStatus({...print, progress: 0.45, is_paused: true});
assert.equal(fields['jobs-current'].firstChild, row);
assert.equal(row.childNodes[1].textContent, 'paused');
assert.equal(row.firstChild.childNodes[2].firstChild.style.width, '45%');
ui.updateStatus(idle);
assert.equal(fields['jobs-current'].firstChild.className, 'jobs-empty');
writes = 0;
ui.updateStatus(idle);
assert.equal(writes, 0);

async function settings() {
    context.document.addEventListener = () => {};
    vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/release_check.js'), 'utf8'), context);
    vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/app.js'), 'utf8'), context);
    const app = context.Deneb;
    ui.currentPage = 'settings';
    const toggle = fields['auth-toggle'] = element();
    const retry = fields['settings-retry'] = element();
    const pair = fields['pair-label'] = element();
    fields['new-password'] = {value: 'example'};
    let resolveOld;
    let saves = 0;
    app.api = {
        get: () => new Promise(resolve => { resolveOld = resolve; }),
        post: async (url, body) => {
            assert.equal(url, '/deneb/setup');
            assert.equal(body.auth_required, false);
            saves++;
            return {};
        }
    };
    const first = app.loadSettings();
    assert.equal(toggle.disabled, true);
    app.api.get = async () => ({auth_enabled: true, pairing_required: true});
    await app.loadSettings();
    resolveOld({auth_enabled: false, pairing_required: false});
    await first;
    assert.equal(toggle['aria-pressed'], 'true');
    assert.equal(pair.hidden, false);
    app.api.get = async () => ({auth_enabled: false});
    const save = app.toggleAuth();
    app.toggleAuth();
    await save;
    assert.equal(saves, 1);
    assert.equal(toggle['aria-pressed'], 'false');
    assert.equal(pair.hidden, true);
    for (const get of [async () => ({}), async () => { throw Error('offline'); }]) {
        app.api.get = get;
        await app.loadSettings();
        assert.equal(toggle.disabled, true);
        assert.equal(retry.hidden, false);
        app.toggleAuth();
        assert.equal(saves, 1);
    }
    assert.match(ui.pages.settings(), /id="settings-retry"[^>]*onclick="Deneb.loadSettings\(\)"/);
    app.api.get = async () => ({auth_enabled: true});
    await app.loadSettings();
    assert.equal(toggle.disabled, false);
    assert.equal(retry.hidden, true);
    assert.equal(toggle['aria-pressed'], 'true');

    for (const id of ['ssh-card', 'sd-card', 'sd-preview', 'ssh-toggle', 'ssh-save',
            'ssh-result', 'ssh-pair-label', 'ssh-password', 'ssh-confirm', 'ssh-pair']) {
        fields[id] = element();
    }
    let read = 0;
    const updates = [];
    let ssh = false;
    app.api.get = async (url) => {
        if (url === '/deneb/config') return {auth_enabled: false, pairing_required: true, image_admin: true};
        assert.equal(url, '/deneb/admin');
        read++;
        return {ssh, data_mib: 4096, logs_mib: 256};
    };
    app.api.put = async (url, value) => {
        updates.push([url, value]);
        if (url.endsWith('/ssh')) ssh = value === 'on';
        return {saved: true};
    };
    context.window.location = {protocol: 'http:'};
    const release = fields['release-card'] = element();
    fields['release-check'] = element();
    const releaseResult = fields['release-result'] = element();
    let htmlWrites = 0;
    Object.defineProperty(releaseResult, 'innerHTML', {set() { htmlWrites++; }});
    let checks = 0;
    app.api.post = async (url, body) => {
        checks++;
        assert.equal(url, '/deneb/admin/release');
        assert.equal(body, 'check');
        return { result: 'newer', stable: '1.10.0' };
    };
    await app.loadSettings();
    assert.equal(release.hidden, true);
    app.checkRelease();
    assert.equal(fields['ssh-card'].hidden, true);
    assert.equal(read, 0);
    context.window.location.protocol = 'https:';
    await app.loadSettings();
    assert.equal(fields['ssh-card'].hidden, false);
    assert.equal(release.hidden, false);
    assert.equal(checks, 0, 'opening Settings must not contact the release service');
    const checking = app.checkRelease();
    app.checkRelease();
    await checking;
    assert.equal(checks, 1);
    assert.match(releaseResult.textContent, /1\.10\.0$/);
    app.api.post = async () => ({result: 'newer', stable: '<img>'});
    await app.checkRelease();
    assert.equal(releaseResult.textContent, app.i18n.t('web.release.failed'));
    assert.equal(htmlWrites, 0);
    assert.deepEqual(releaseResult.childNodes, []);
    assert.equal(fields['release-check'].disabled, false);
    assert.equal(fields['ssh-pair-label'].hidden, false);
    assert.equal(fields['ssh-toggle']['aria-pressed'], 'false');
    assert.equal(fields['sd-preview'].textContent, '4096 MiB / 256 MiB');
    const pending = app.saveSSH(false);
    app.saveSSH(false);
    await pending;
    assert.deepEqual(updates, [['/deneb/admin/ssh', 'on']]);
    assert.equal(fields['ssh-toggle']['aria-pressed'], 'true');
    fields['ssh-pair'].value = 'fixture';
    fields['ssh-password'].value = 'fixture value';
    fields['ssh-confirm'].value = 'mismatch';
    await app.saveSSH(true);
    assert.equal(updates.length, 1);
    fields['ssh-confirm'].value = 'fixture value';
    await app.saveSSH(true);
    assert.deepEqual(updates[1], ['/deneb/admin/password', 'fixture\nfixture value']);
    for (const id of ['ssh-password', 'ssh-confirm', 'ssh-pair']) assert.equal(fields[id].value, '');
    app.ui.showError = () => {};
    fields['ssh-pair'].value = 'fixture';
    fields['ssh-password'].value = fields['ssh-confirm'].value = 'fixture value';
    app.api.put = async () => { throw Object.assign(new Error(), {rejected: true, pairingConsumed: true}); };
    await app.saveSSH(true);
    assert.equal(fields['ssh-result'].textContent, app.i18n.t('web.ssh.new_pair'));
    assert.equal(fields['ssh-pair'].value, '');
    for (const rejected of [true, false]) {
        app.api.put = async () => { throw Object.assign(new Error(), {rejected}); };
        await app.saveSSH(false);
        assert.equal(fields['ssh-result'].textContent,
            app.i18n.t(rejected ? 'web.settings.retry' : 'web.ssh.unknown'));
    }
    app.api.get = async () => ({auth_enabled: true});
    await app.loadSettings();
    assert.equal(fields['ssh-card'].hidden, true);
    assert.equal(fields['sd-card'].hidden, true);
}

async function language() {
    const i18n = context.Deneb.i18n;
    const select = fields['lang-select'] = {};
    const label = {getAttribute: () => 'web.nav.settings'};
    context.document.documentElement = {};
    context.document.querySelectorAll = selector => selector === '[data-i18n]' ? [label] : [];
    let stored;
    context.localStorage.setItem = (key, value) => { stored = [key, value]; };
    const response = lang => ({ok: true, json: () => require('../www/locales/' + lang + '.json')});
    let finish;
    context.fetch = () => new Promise(resolve => { finish = resolve; });
    const first = i18n.load('de');
    context.fetch = async url => response(url.split('/').pop());
    await i18n.load('fr');
    finish(response('de'));
    await first;
    assert.deepEqual(stored, ['deneb_lang', 'fr']);
    assert.equal(label.textContent, 'Réglages');
    assert.equal(context.document.documentElement.lang, 'fr');
    assert.equal(select.value, 'fr');
    select.value = '';
    i18n.apply();
    assert.equal(select.value, 'fr');
}
settings().then(language).then(() => console.log('Dashboard checks passed'))
    .catch(error => { console.error(error); process.exitCode = 1; });

// A bookmarked control route must stay read-only even before version returns.
async function previewNavigation() {
    const links = ['status', 'jobs', 'control', 'settings', 'about'].map(page =>
        ({dataset: {page}, remove() { this.removed = true; }}));
    const pages = [];
    const preview = {
        document: {
            body: {hasAttribute: attr => attr === 'data-ram-preview'},
            addEventListener() {},
            querySelectorAll: selector => selector === 'nav a' ? links : []
        },
        window: {location: {hash: '#/jobs'}, addEventListener() {}},
        Deneb: {
            api: {get: async () => ({setup_complete: false}), connectSSE() {}, onStatus() {}, pollStatus() {}},
            i18n: {load() {}},
            ui: {pages: ui.pages, showPage(page) { pages.push(page); }}
        }
    };
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/app.js'), 'utf8'), preview);
    preview.Deneb.init();
    await Promise.resolve();
    assert.equal(preview.window.location.hash, '#/jobs');
    assert.deepEqual(links.filter(link => !link.removed).map(link => link.dataset.page), ['status', 'about']);
    const labels = {'about-version': {}, 'about-platform': {}};
    preview.document.getElementById = id => labels[id];
    let version = {deneb_version: 'abc123', image_platform: 'OpenWrt test / Linux 6'};
    preview.Deneb.api.get = async url => {
        assert.equal(url, '/deneb/version');
        return version;
    };
    preview.window.location.hash = '#/about';
    preview.Deneb.route();
    await Promise.resolve();
    assert.equal(pages.pop(), 'about');
    assert.equal(labels['about-version'].textContent, 'Deneb RAM  abc123');
    assert.equal(labels['about-platform'].textContent, 'OpenWrt test / Linux 6');
    assert.match(ui.pages.about(), /id="about-platform"/);
    version = {};
    preview.Deneb.loadAbout();
    await Promise.resolve();
    assert.equal(labels['about-version'].textContent, 'Deneb RAM  --');
    assert.equal(labels['about-platform'].textContent, '');

    preview.Deneb.loadAbout = () => {};
    for (const name of ['control', 'settings', 'setup', 'about']) {
        preview.window.location.hash = '#/' + name;
        preview.Deneb.route();
    }
    assert.deepEqual(pages, ['status', 'status', 'status', 'status', 'about']);
}
previewNavigation().catch(error => { console.error(error); process.exitCode = 1; });
