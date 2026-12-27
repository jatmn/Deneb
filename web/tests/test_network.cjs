// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const { Blob } = require('node:buffer');

const fields = Object.create(null);
function field(id) { return fields[id] || (fields[id] = {hidden: true}); }
const location = {protocol: 'http:'};
let confirmed = false, admin = false, usb = false, clicked = false, blob, revoked;
let reply = {saved: true, reload: true};
let storage = () => Promise.resolve({free_bytes: 1 << 30});
const questions = [];
const calls = [], transfers = [];
class FakeRequest {
    constructor() { this.upload = {}; this.headers = {}; }
    open(method, url) { assert.equal(method, 'POST'); assert.equal(url, '/api/v1/print_job'); }
    setRequestHeader(name, value) { this.headers[name] = value; }
    send(data) { assert.ok(data.file); transfers.push(this); }
    abort() { this.onabort(); }
}
const receipts = new Map(), timers = new Map();
let now = 0;
function advance(ms) {
    now += ms;
    for (const [fn, when] of timers) {
        if (when <= now) {
            timers.delete(fn);
            fn();
        }
    }
}
let reserved = 0;
const context = {
    window: {location, Promise, Uint8Array, AbortController, crypto: require('node:crypto').webcrypto},
    localStorage: {
        getItem: key => receipts.get(key),
        setItem: (key, value) => receipts.set(key, value),
        removeItem: key => receipts.delete(key)
    }, confirm: question => { questions.push(question); return confirmed; }, Blob,
    XMLHttpRequest: FakeRequest,
    FormData: class { append(key, file) { assert.equal(key, 'file'); this.file = file; } },
    setTimeout(fn, delay) {
        if (delay === 1000) fn();
        else timers.set(fn, now + delay);
        return fn;
    },
    clearTimeout: fn => timers.delete(fn),
    URL: {createObjectURL(data) { blob = data; return 'blob:fixture'; }, revokeObjectURL(url) { revoked = url; }},
    document: {
        getElementById: field,
        createElement(tag) {
            assert.equal(tag, 'a');
            return {click() {
                assert.equal(this.download, 'deneb-diagnostics.json');
                assert.equal(this.href, 'blob:fixture');
                clicked = true;
            }};
        }
    },
    Deneb: {
        i18n: {t: key => key, strings: {}},
        api: {
            token: 'fixture',
            async post(url, body) {
                assert.equal(url, '/deneb/admin/upload');
                assert.equal(body, 'reserve');
                return {key: String(++reserved).padStart(32, '0')};
            },
            put(url, body) {
                calls.push([url, body]);
                return Promise.resolve(reply);
            },
            get(url) {
                if (url === '/deneb/config') return Promise.resolve({image_admin: admin, usb_jobs: usb});
                if (url === '/deneb/notices') return Promise.resolve({print_interrupted: null, update: null});
                if (url === '/deneb/admin/storage') return storage();
                assert.equal(url, '/deneb/admin/diagnostics');
                return Promise.resolve({schema: 2, connected: 0});
            }
        }
    }
};
for (const name of ['ui', 'network'])
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/' + name + '.js'), 'utf8'), context);
const client = context.Deneb.network;

// A copy attempt drops the rows of a nested second page but keeps its
// outcome. Refresh offers the same folder page with fresh identities.
// Each later save asks again and nothing is ever resent on its own.
async function usbFolderRefresh(dir, seen, copies) {
    const usbList = field('usb-list'), result = field('usb-result');
    const listing = context.Deneb.api.post, element = context.document.createElement;
    const nested = dir.name + '/Sub', card = field('usb-card');
    let rows = [], drive = 'a', scan = '', copy = async () => ({saved: true, name: 'copy.gcode'});
    const focusable = target => { target.focus = () => { context.document.activeElement = target; }; return target; };
    context.document.createElement = () => focusable({setAttribute(key, value) { this[key] = value; }});
    for (const id of ['usb-read', 'usb-up', 'usb-reload']) focusable(field(id));
    usbList.appendChild = row => { rows.push(row); usbList.row = row; };
    Object.defineProperty(usbList, 'textContent', {configurable: true, get: () => '',
        set(value) { assert.equal(value, ''); rows = []; }});
    usbList.querySelector = selector => (assert.equal(selector, 'button'), rows.length ? rows[0].print : null);
    context.document.body = {};
    card.contains = target => target === context.document.body || Object.values(fields).includes(target) ||
        rows.some(row => row.print === target);
    const part = n => ({name: 'part' + n + '.gcode', bytes: 10, id: drive.repeat(64)});
    context.Deneb.api.post = async (url, body) => {
        assert.equal(url, '/deneb/admin/usb');
        seen.push(body);
        if (scan) throw Object.assign(new Error(), {rejected: true, reason: scan});
        if (body === '0\n' + dir.name) return {files: [{folder: true, name: 'Sub'}], more: false};
        assert.ok(body === '0\n' + nested || body === '8\n' + nested, body);
        return body[0] === '0' ? {files: Array.from({length: 8}, (_, i) => part(i)), more: true} :
            {files: [part(8), part(9)], more: false};
    };
    context.Deneb.api.put = (url, body) => { copies.push([url, body]); return copy(); };
    const reload = field('usb-reload'), active = () => context.document.activeElement;
    await client.usb(0, dir.name);
    await rows[0].print.onclick();
    await field('usb-next').onclick();
    assert.deepEqual(seen.slice(-3), ['0\n' + dir.name, '0\n' + nested, '8\n' + nested]);
    assert.equal(rows.length, 2);
    assert.ok(reload.hidden);
    const pick = async (target, expected) => {
        const count = copies.length;
        context.document.activeElement = target;
        await target.onclick();
        assert.equal(questions.at(-1), 'web.usb.confirm\n' + nested + '/part9.gcode');
        const selection = drive.repeat(64) + '\n' + nested + '/part9.gcode';
        assert.deepEqual(copies.slice(count), [['/deneb/admin/usb', selection]]);
        assert.equal(result.textContent, expected);
        assert.equal(field('usb-path').textContent, '/' + nested);
        assert.equal(rows.length, 0);
        assert.ok(field('usb-prev').hidden && field('usb-next').hidden);
        assert.ok(!reload.hidden && !field('usb-up').hidden);
        assert.equal(active(), reload);
        // The old row belongs to a closed page and cannot copy again.
        await target.onclick();
        assert.equal(copies.length, count + 1);
    };
    // Refresh with the keyboard and land on the first fresh row.
    const refresh = async () => {
        context.document.activeElement = reload;
        await reload.onclick();
        assert.equal(seen.at(-1), '8\n' + nested);
    };
    await pick(rows[1].print, 'web.usb.saved copy.gcode');
    drive = 'b';
    await refresh();
    assert.equal(rows.length, 2);
    assert.equal(result.textContent, '9–10');
    assert.ok(reload.hidden && !field('usb-prev').hidden && field('usb-next').hidden);
    assert.equal(active(), rows[0].print);
    confirmed = false;
    let count = copies.length;
    await rows[1].print.onclick();
    assert.equal(questions.at(-1), 'web.usb.confirm\n' + nested + '/part9.gcode');
    assert.equal(copies.length, count);
    assert.equal(rows.length, 2);
    confirmed = true;
    copy = async () => { throw Object.assign(new Error(), {rejected: true, reason: 'exists'}); };
    await pick(rows[1].print, 'web.usb.exists');
    // A changed or removed drive keeps Refresh until a page lists again.
    for (const reason of ['changed', 'absent']) {
        scan = reason;
        await refresh();
        assert.equal(result.textContent, 'web.usb.' + reason);
        assert.equal(rows.length, 0);
        assert.ok(!reload.hidden && !field('usb-up').hidden);
        assert.equal(active(), reload);
    }
    scan = '';
    drive = 'c';
    count = copies.length;
    await refresh();
    assert.equal(rows.length, 2);
    assert.ok(reload.hidden);
    assert.equal(active(), rows[0].print);
    assert.equal(copies.length, count);
    delete usbList.textContent;
    delete usbList.querySelector;
    delete card.contains;
    delete context.document.activeElement;
    delete context.document.body;
    context.document.createElement = element;
    context.Deneb.api.post = listing;
}

async function closedUploads() {
    // Reload the production clients while retaining only the browser journal.
    const reload = () => {
        for (const name of ['api', 'network'])
            vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/' + name + '.js'), 'utf8'), context);
    };
    reload();
    location.hash = '#/jobs';
    context.Deneb.api.setToken('fixture');
    context.Deneb.ui.lastStatus = {connected: true, status: 'idle'};
    const account = field('upload-account');
    const file = {name: 'test.gcode', size: 10, arrayBuffer: async () => Buffer.from('fresh part')};
    let issued = 0;
    const queue = {current: null, pending: []};
    context.fetch = async url => {
        const data = url === '/api/v1/deneb/admin/storage' ? {free_bytes: 1000} :
            url === '/api/v1/deneb/print_jobs' ? queue :
            url === '/api/v1/deneb/admin/upload' ? {key: (++issued).toString().repeat(32)} : assert.fail(url);
        return {ok: true, json: async () => data};
    };
    async function submit(status, response) {
        confirmed = true;
        field('upload-file').files = [file];
        const count = transfers.length;
        await context.Deneb.network.upload();
        assert.equal(transfers.length, count + 1);
        const xhr = transfers.at(-1);
        xhr.status = status;
        xhr.response = response;
        xhr.onload();
        return xhr.headers['Idempotency-Key'];
    }
    const key = await submit(503, {outcome: 'unknown'});
    const slot = [...receipts.keys()].find(k => receipts.get(k) === key);
    assert.match(slot, /^deneb-upload-/);
    const other = 'deneb-reprint-fixture';
    receipts.set(other, 'f'.repeat(32));
    reload();
    file.name = 'renamed.gcode';
    const closed = {outcome: 'reservation_closed'};
    for (const [status, data] of [[409, {}], [409, null], [200, null], [503, closed], [401, closed]]) {
        assert.equal(await submit(status, data), key);
        assert.ok(account.hidden);
        assert.equal(receipts.get(slot), key);
    }
    assert.equal(location.hash, '#/login');
    assert.equal(context.Deneb.api.afterLogin, '#/jobs');
    context.Deneb.api.setToken('replacement');
    location.hash = '#/jobs';
    assert.equal(await submit(409, closed), key);
    assert.equal(account.hidden, false);
    const oldAction = account.onclick;
    field('upload-file').onchange();
    assert.ok(account.hidden);
    assert.equal(await submit(409, closed), key);
    const requests = transfers.length, prompts = questions.length;
    await oldAction();
    queue.pending = [{}];
    await account.onclick();
    queue.pending = [];
    context.Deneb.ui.lastStatus.plate_waiting = true;
    await account.onclick();
    context.Deneb.ui.lastStatus.plate_waiting = false;
    assert.equal(questions.length, prompts);
    confirmed = false;
    await account.onclick();
    assert.equal(questions.at(-1), 'web.files.account_prompt\n' + file.name);
    assert.equal(receipts.get(slot), key);
    confirmed = true;
    const stale = account.onclick();
    receipts.set(slot, 'b'.repeat(32));
    await stale;
    assert.equal(receipts.get(slot), 'b'.repeat(32));
    receipts.set(slot, key);
    await account.onclick();
    context.Deneb.network.renderTransfer();
    assert.equal(field('upload-result').textContent, 'web.files.accounted');
    assert.ok(account.hidden);
    assert.equal(receipts.has(slot), false);
    assert.equal(receipts.get(other), 'f'.repeat(32));
    assert.equal(transfers.length, requests);
    assert.equal(issued, 1);
    assert.notEqual(await submit(201, {uuid: 'new job'}), key);
    assert.equal(receipts.has(slot), false);
}

async function run() {
    assert.match(client.controls(), /type="password"/);
    // Byte counts describe the bar outside the status region, which only
    // announces the phase and the result.
    assert.match(client.uploadControls(), /<progress [^>]*aria-describedby="upload-bytes"><\/progress><p id="upload-bytes">/);
    assert.match(client.uploadControls(), /<p role="status" id="upload-result">/);
    let announced = 0, announcement = '';
    Object.defineProperty(field('upload-result'), 'textContent', {
        get: () => announcement,
        set: value => { announced++; announcement = value; }
    });
    client.show(true);
    await client.loadUpload();
    assert.ok(field('client-settings').hidden && field('upload-card').hidden);
    location.protocol = 'https:';
    client.show(false);
    await client.loadUpload();
    assert.ok(field('client-settings').hidden && field('upload-card').hidden);
    await client.download();
    assert.ok(!clicked);
    // Nothing is claimed about free space before the first reading.
    field('upload-card').hidden = false;
    client.renderTransfer();
    assert.equal(field('upload-space').textContent, '');
    field('upload-card').hidden = true;
    admin = true;
    client.show(true);
    await client.loadUpload();
    assert.ok(!field('client-settings').hidden && !field('upload-card').hidden);
    assert.ok(field('usb-card').hidden);
    usb = true;
    await client.loadUpload();
    assert.equal(field('usb-card').hidden, false);
    const usable = storage;
    storage = () => Promise.reject(Object.assign(new Error(), {rejected: true, reason: 'too_small'}));
    await client.loadUpload();
    assert.equal(field('upload-space').textContent, 'web.card.too_small');
    // Coming back to Jobs waits for a new reading. A format in Settings keeps
    // it waiting, and the older advice may be to switch the printer off.
    let answerSpace;
    storage = () => new Promise(resolve => { answerSpace = resolve; });
    const returning = client.loadUpload();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(typeof answerSpace, 'function');
    assert.equal(field('upload-space').textContent, '');
    // Nor may that visit's reading, answered only after Jobs was opened once
    // more, bring such advice back before the new visit has its own.
    const answerOld = answerSpace;
    const readApi = context.Deneb.api.get;
    let answerConfig;
    context.Deneb.api.get = url => url === '/deneb/config' ?
        new Promise(resolve => { answerConfig = resolve; }) : readApi(url);
    const reopened = client.loadUpload();
    context.Deneb.api.get = readApi;
    answerOld(Promise.reject(Object.assign(new Error(), {rejected: true, reason: 'changed'})));
    await returning;
    assert.equal(field('upload-space').textContent, '');
    answerConfig({image_admin: true, usb_jobs: true});
    await new Promise(resolve => setImmediate(resolve));
    assert.notEqual(answerSpace, answerOld);
    assert.equal(field('upload-space').textContent, '');
    answerSpace({free_bytes: 0});
    await reopened;
    assert.equal(field('upload-space').textContent, 'web.upload.free 0 MiB');
    storage = usable;
    await client.loadUpload();
    assert.equal(field('upload-space').textContent, 'web.upload.free 1024 MiB');
    field('wifi-ssid').value = 'é'.repeat(17);
    field('wifi-password').value = 'Synthetic value';
    field('wifi-security').value = 'sae';
    confirmed = true;
    await client.save();
    assert.equal(field('wifi-result').textContent, 'web.wifi.invalid');
    field('wifi-ssid').value = 'Test test';
    confirmed = false;
    await client.save();
    assert.equal(calls.length, 0);
    confirmed = true;
    const saving = client.save();
    assert.equal(field('wifi-password').value, '');
    assert.ok(field('wifi-save').disabled);
    client.save();
    await saving;
    assert.deepEqual(calls, [['/deneb/admin/wifi', 'sae\nTest test\nSynthetic value']]);
    assert.equal(field('wifi-result').textContent, 'web.wifi.saved');
    reply = {saved: true, reload: false};
    field('wifi-password').value = 'Synthetic value';
    await client.save();
    assert.equal(field('wifi-result').textContent, 'web.wifi.reload');
    reply = null;
    field('wifi-password').value = 'Synthetic value';
    await client.save();
    assert.equal(field('wifi-result').textContent, 'web.wifi.unconfirmed');
    await client.download();
    assert.ok(clicked);
    assert.equal(revoked, 'blob:fixture');
    assert.deepEqual(JSON.parse(await blob.text()), {schema: 2, connected: 0});

    const get = context.Deneb.api.get;
    const diagnostics = field('diag-result');
    const read = field('diag-read');
    assert.match(client.controls(), /role="status" id="diag-result"/);
    assert.equal(field('diag-card').hidden, false);
    let answer, signal;
    context.Deneb.api.get = (path, abort) => {
        assert.equal(path, '/deneb/admin/diagnostics');
        signal = abort;
        return new Promise(resolve => { answer = resolve; });
    };
    const sample = {schema: 2, connected: 1, air_manager: 1, nozzle_deci_c: 2051,
        bed_deci_c: null, volume_deci_c: -23, sent: 74, ack: 71, resend: 3, reject: 4};
    const reading = client.readDiagnostics();
    assert(read.disabled);
    assert.equal(client.readDiagnostics(), undefined);
    answer(sample);
    await reading;
    assert.match(diagnostics.textContent, /web\.status\.nozzle · 205\.1 °C\nweb\.status\.bed · —/);
    assert.match(diagnostics.textContent, /web\.diag\.present\nweb\.diag\.volume · -2\.3 °C/);
    assert.match(diagnostics.textContent, /sent · 74\n.*ack · 71\n.*resend · 3\n.*reject · 4$/);
    async function refresh(data) {
        const task = client.readDiagnostics();
        assert.equal(diagnostics.textContent, 'web.diag.reading');
        answer(data);
        await task;
        assert(!read.disabled);
        return diagnostics.textContent;
    }
    assert.match(await refresh({...sample, air_manager: 0}), /absent\n.*volume · —/);
    assert.match(await refresh({schema: 2, connected: 0}), /read_at · [^\n]+\nweb.status.offline$/);
    for (const bad of [{schema: 1}, {connected: false}, {nozzle_deci_c: 5001},
        {ack: -1}, {bed_deci_c: '22'}, {volume_deci_c: 1.5}, {resend: 2 ** 31}]) {
        assert.equal(await refresh({...sample, ...bad}), 'web.diag.failed');
    }
    const timeout = client.readDiagnostics();
    advance(10000);
    assert(signal.aborted);
    answer(sample);
    await timeout;
    assert.equal(diagnostics.textContent, 'web.diag.failed');
    const stale = client.readDiagnostics();
    const late = answer;
    client.show(false);
    assert(signal.aborted && field('diag-card').hidden && !read.disabled);
    assert.equal(diagnostics.textContent, '');
    assert.equal(client.readDiagnostics(), undefined);
    client.show(true);
    const fresh = await refresh({...sample, sent: 91});
    late(sample);
    await stale;
    assert.equal(diagnostics.textContent, fresh);
    const lan = field('lan-result');
    const lanButton = field('lan-read');
    assert.equal(field('lan-card').hidden, false);
    assert.match(client.controls(), /role="status" id="lan-result"/);
    context.Deneb.api.get = (path, abort) => {
        assert.equal(path, '/deneb/admin/activity');
        signal = abort;
        return new Promise(resolve => { answer = resolve; });
    };
    async function attempts(events) {
        const task = client.readActivity();
        assert(lanButton.disabled && !read.disabled);
        assert.equal(client.readActivity(), undefined);
        assert.equal(lan.textContent, 'web.lan.reading');
        answer({events});
        await task;
        assert(!lanButton.disabled);
        return lan.textContent;
    }
    const event = {age_seconds: 0, group: 'cluster', method: 'DELETE', denied: false};
    assert.match(await attempts([]), /\nweb.lan.empty$/);
    assert.match(await attempts([event]), /0 s · Cura API DELETE/);
    context.window.Intl = Intl;
    const rows = await attempts([event, {...event, group: 'job', age_seconds: 75, method: 'PUT', denied: true},
        {...event, group: 'printer', age_seconds: 3600, method: 'POST'},
        {...event, group: 'settings', age_seconds: 86400}, {...event, age_seconds: 86401}]);
    assert.match(rows, /0 seconds ago · Cura API DELETE · web.lan.routed\n1 minute ago · web.lan.job PUT · web.lan.denied/);
    assert.match(rows, /1 hour ago · web.lan.printer POST.*\n1 day ago · web.nav.settings DELETE/);
    for (const bad of [null, {}, Array(6).fill(event), [null], [{...event, age_seconds: -1}],
        [{...event, age_seconds: 1.5}], [{...event, group: 'path'}], [{...event, method: 'GET'}],
        [{...event, denied: 'false'}]]) {
        assert.equal(await attempts(bad), 'web.lan.failed');
    }
    const slow = client.readActivity();
    advance(10000);
    assert(signal.aborted);
    answer({events: [event]});
    await slow;
    assert.equal(lan.textContent, 'web.lan.failed');
    const oldActivity = client.readActivity(), lateActivity = answer;
    client.show(false);
    assert(signal.aborted && field('lan-card').hidden && !lanButton.disabled);
    assert.equal(client.readActivity(), undefined);
    assert.equal(lan.textContent, '');
    client.show(true);
    const current = await attempts([]);
    lateActivity({events: [event]});
    await oldActivity;
    assert.equal(lan.textContent, current);
    context.Deneb.api.get = get;

    const file = {name: 'fixture.txt', size: 10, arrayBuffer: async () => Buffer.from('test model')};
    field('upload-file').files = [file];
    await client.upload();
    assert.equal(client.lastResult, 'web.upload.invalid');
    file.name = 'fixture.ufp';
    await client.upload();
    assert.equal(client.lastResult, 'web.upload.busy');
    context.Deneb.ui.lastStatus = {connected: true, status: 'idle', plate_waiting: true};
    await client.upload();
    assert.equal(transfers.length, 0);
    assert.equal(field('upload-start').disabled, true);
    delete context.Deneb.ui.lastStatus.plate_waiting;
    // An idle printer can start another job during the free-space read.
    field('upload-file').value = file.name;
    const beforeCheck = questions.length;
    const checking = client.upload();
    context.Deneb.ui.lastStatus.status = 'printing';
    await checking;
    assert.equal(questions.length, beforeCheck);
    assert.equal(transfers.length, 0);
    assert.equal(client.transfer, null);
    assert.equal(field('upload-result').textContent, 'web.upload.not_sent');
    assert.equal(field('upload-file').value, file.name);
    context.Deneb.ui.lastStatus.status = 'idle';

    const reserveUpload = client.reserveUpload;
    let checked = false;
    client.reserveUpload = async () => {
        checked = true;
        context.Deneb.ui.lastStatus.plate_waiting = true;
        return '1'.repeat(32);
    };
    confirmed = true;
    await client.upload();
    assert.ok(checked);
    assert.equal(transfers.length, 0);
    assert.equal(client.transfer, null);
    assert.equal(field('upload-result').textContent, 'web.upload.not_sent');
    assert.equal(field('upload-file').value, file.name);
    assert.equal(field('upload-file').files[0], file);
    client.reserveUpload = reserveUpload;
    delete context.Deneb.ui.lastStatus.plate_waiting;
    confirmed = false;
    await client.upload();
    assert.equal(transfers.length, 0);
    // Declining keeps the chosen file and sends nothing.
    assert.equal(client.transfer, null);
    assert.equal(client.lastResult, '');
    assert.equal(field('upload-file').files[0], file);
    assert.equal(questions.at(-1), 'web.upload.confirm\nfixture.ufp');
    questions.length = 0;
    // A G-code file larger than free print storage is refused before the
    // question, the reservation and the transfer. A UFP unpacks to an unknown
    // size, so it is only warned about.
    storage = () => Promise.resolve({free_bytes: 9});
    file.name = 'fixture.gcode';
    confirmed = true;
    await client.upload();
    assert.equal(client.lastResult, 'web.upload.too_large');
    assert.equal(field('upload-result').textContent, 'web.upload.too_large');
    assert.equal(field('upload-space').textContent, 'web.upload.free 0 MiB');
    assert.equal(questions.length, 0);
    assert.equal(reserved, 0);
    assert.equal(transfers.length, 0);
    field('upload-file').files = [file];
    file.name = 'fixture.ufp';
    confirmed = false;
    await client.upload();
    assert.equal(questions.at(-1), 'web.upload.confirm\nfixture.ufp\nweb.upload.may_not_fit');
    // An exact fit is allowed: the printer's room already excludes its reserve.
    storage = () => Promise.resolve({free_bytes: 10});
    file.name = 'fixture.gcode';
    await client.upload();
    assert.equal(questions.at(-1), 'web.upload.confirm\nfixture.gcode');
    // Unknown free space leaves the decision to the printer.
    for (const unknown of [() => Promise.reject(new Error('busy')), () => Promise.resolve({free_bytes: -1}),
        () => Promise.resolve({free_bytes: '10'})]) {
        storage = unknown;
        file.name = 'fixture.gcode';
        await client.upload();
        assert.equal(questions.at(-1), 'web.upload.confirm\nfixture.gcode');
        assert.equal(field('upload-space').textContent, 'web.upload.free_unknown');
    }
    // A card the printer cannot use is named under the file before anything
    // is asked or reserved. The chosen file stays for when it is fixed.
    const asked = questions.length;
    for (const [reason, text] of [['changed', 'web.card.changed'], ['missing', 'web.card.missing']]) {
        storage = () => Promise.reject(Object.assign(new Error(), {rejected: true, reason}));
        await client.upload();
        assert.equal(field('upload-space').textContent, text);
        assert.equal(field('upload-result').textContent, 'web.upload.not_sent');
        assert.equal(field('upload-file').files[0], file);
        assert.equal(client.transfer, null);
    }
    assert.equal(questions.length, asked);
    assert.equal(reserved, 0);
    storage = () => Promise.resolve({free_bytes: 1 << 30});
    file.name = 'fixture.ufp';
    assert.equal(transfers.length, 0);
    confirmed = true;
    // A late response after a timeout or explicit cancellation must never
    // persist a key or start the upload, even if the network ignores abort.
    const post = context.Deneb.api.post;
    for (const timeout of [true, false]) {
        let ready, resolveReply;
        const started = new Promise(resolve => { ready = resolve; });
        context.Deneb.api.post = (url, body, signal) => {
            ready(signal);
            return new Promise(resolve => { resolveReply = resolve; });
        };
        const pendingUpload = client.upload();
        const signal = await started;
        assert.equal(field('upload-cancel').disabled, false);
        assert.equal(field('upload-result').textContent, 'web.upload.preparing');
        assert.equal(field('upload-bytes').textContent, '');
        if (timeout) advance(30000);
        else client.cancel();
        assert.equal(client.transfer, null);
        assert.ok(signal.aborted);
        assert.equal(client.lastResult, 'web.upload.not_sent');
        resolveReply({key: 'f'.repeat(32)});
        await pendingUpload;
        assert.equal(field('upload-result').textContent, 'web.upload.not_sent');
        assert.equal(transfers.length, 0);
        assert.equal(receipts.size, 0);
    }
    context.Deneb.api.post = post;
    await Promise.all([client.upload(), client.upload()]);
    assert.equal(transfers.length, 1);
    const first = '1'.padStart(32, '0');
    assert.deepEqual(transfers[0].headers, {'X-Deneb-Request': '1', Authorization: 'Bearer fixture',
        'Idempotency-Key': first});
    assert.equal(field('upload-result').textContent, 'web.upload.sending');
    announced = 0;
    for (const loaded of [10, 11]) {
        transfers[0].upload.onprogress({lengthComputable: true, loaded: loaded << 20, total: 40 << 20});
    }
    assert.equal(field('upload-progress').value, 27);
    assert.equal(field('upload-bytes').textContent, '11.0 / 40.0 MiB');
    assert.equal(announced, 0);
    // A cancel during the transfer says so. The printer deletes the partial
    // body, but one that arrived just before the cancel may still start.
    client.cancel();
    assert.equal(client.lastResult, 'web.upload.cancelled');
    assert.equal(field('upload-result').textContent, 'web.upload.cancelled');
    assert.equal(field('upload-bytes').textContent, '');
    assert.equal(client.transfer, null);
    transfers[0].status = 201;
    transfers[0].response = {uuid: 'late'};
    transfers[0].onload();
    file.name = 'fixture.gcode';
    await client.upload();
    assert.equal(transfers[1].headers['Idempotency-Key'], first);
    transfers[1].upload.onload();
    client.cancel();
    assert.ok(field('upload-cancel').disabled && client.transfer);
    assert.equal(field('upload-result').textContent, 'web.upload.waiting');
    transfers[1].status = 507;
    transfers[1].onload();
    assert.equal(client.lastResult, 'web.upload.space');
    await client.upload();
    assert.equal(transfers[2].headers['Idempotency-Key'], first);
    assert.ok(!transfers[2].timeout);
    for (let i = 1; i <= 6; i++) {
        advance(25000);
        assert.ok(client.transfer);
        transfers[2].upload.onprogress({lengthComputable: true, loaded: i, total: 10});
    }
    transfers[2].upload.onload();
    advance(119999);
    assert.ok(client.transfer);
    advance(1);
    assert.equal(client.transfer, null);
    await client.upload();
    assert.equal(transfers[3].headers['Idempotency-Key'], first);
    assert.equal(reserved, 1);
    transfers[3].status = 201;
    transfers[3].response = {replayed: true, accepted: true};
    transfers[3].onload();
    assert.equal(receipts.size, 0);
    assert.equal(client.lastResult, 'web.upload.accepted');
    assert.equal(timers.size, 0);
    await client.upload();
    assert.notEqual(transfers[4].headers['Idempotency-Key'], first);
    advance(29000);
    transfers[4].upload.onprogress({lengthComputable: false, loaded: 0});
    advance(1000);
    assert.equal(client.transfer, null);
    assert.equal(client.lastResult, 'web.upload.unknown');
    // The printer refused the declared size before publishing this upload.
    await client.upload();
    assert.equal(transfers[5].headers['Idempotency-Key'], transfers[4].headers['Idempotency-Key']);
    transfers[5].status = 422;
    transfers[5].onload();
    assert.equal(field('upload-result').textContent, 'web.files.bounds_outside');
    assert.equal(receipts.size, 1);
    // A browser that cannot remember the key must not send the file.
    file.arrayBuffer = async () => Buffer.from('new model');
    context.localStorage.setItem = () => { throw new Error('storage disabled'); };
    await client.upload();
    assert.equal(client.transfer, null);
    assert.equal(client.lastResult, 'web.upload.not_sent');
    assert.equal(transfers.length, 6);
    await client.showJog();
    assert.equal(field('jog-card').hidden, false);
    const request = '9223372036859876543';
    const directions = [];
    context.Deneb.api.post = async (url, direction) => {
        assert.equal(url, '/deneb/admin/jog');
        directions.push(direction);
        return {request, target: 210};
    };
    confirmed = false;
    const count = calls.length;
    await client.jog(true);
    assert.equal(calls.length, count);
    assert.equal(questions.at(-1), 'web.jog.feed (210 °C)?\nweb.jog.motion', 'the head may move first');
    confirmed = true;
    reply = {accepted: true};
    const pending = client.jog(false);
    client.jog(true);
    await pending;
    assert.deepEqual(directions, ['feed', 'retract']);
    assert.deepEqual(calls.at(-1), ['/deneb/admin/jog', request]);
    assert.equal(field('jog-result').textContent, 'web.jog.accepted');
    const live = context.Deneb.ui.lastStatus;
    const offer = client.jog(false);
    assert.ok(field('jog-feed').disabled && field('jog-retract').disabled);
    context.Deneb.ui.lastStatus = {...live, connected: false};
    await offer;
    assert.equal(calls.length, count + 1, 'no confirmation PUT after losing the printer');
    assert.ok(field('jog-feed').disabled && field('jog-retract').disabled);
    await client.jog(true);
    assert.deepEqual(directions, ['feed', 'retract', 'retract']);
    context.Deneb.ui.lastStatus = {...live, plate_waiting: true};
    client.updateJogControls();
    assert.ok(field('jog-feed').disabled && field('jog-retract').disabled);
    await client.jog(true);
    assert.equal(directions.length, 3, 'a part on the plate blocks the head');
    context.Deneb.ui.lastStatus = live;
    client.updateJogControls();
    assert.ok(!field('jog-feed').disabled && !field('jog-retract').disabled);
    const expired = client.jog(true);
    context.Deneb.ui.lastStatus = {...live, connected: false};
    client.updateJogControls();
    context.Deneb.ui.lastStatus = live;
    client.updateJogControls();
    await expired;
    assert.equal(calls.length, count + 1, 'recovery must not revive an earlier jog offer');
    assert.equal(field('jog-feed').disabled, false);
    assert.ok(!field('upload-start').disabled);

    // Open saved uploads, page through them and confirm only the displayed file.
    const item = {name: '<part>.gcode', bytes: 123, id: '1'.repeat(64)};
    const list = field('stored-list');
    list.appendChild = row => { list.row = row; };
    context.document.createElement = () => ({setAttribute(key, value) { this[key] = value; }});
    context.Deneb.ui.createJobsItem = (name, size) => ({
        name, size, replaceChild(print) { this.print = print; },
        appendChild(child) {
            if (child.className === 'stored-info') this.info = child;
            else if (child['aria-controls']) this.inspect = child;
            else this.button = child;
        }
    });
    const offsets = [];
    context.Deneb.api.post = async (url, offset) => {
        assert.equal(url, '/deneb/admin/files');
        offsets.push(offset);
        return offset === '0' ? {files: Array(8).fill(item), more: true} : {files: [item], more: false};
    };
    await client.files(0);
    assert.equal(list.row.name, item.name);
    assert.equal(list.row.size, '123 B');
    const inspect = list.row.inspect, info = list.row.info;
    assert.equal(inspect['aria-controls'], info.id);
    assert.equal(inspect['aria-label'], 'web.files.inspect ' + item.name);
    assert.equal(inspect['aria-expanded'], 'false');
    assert(info.hidden);
    const pageFiles = context.Deneb.api.post;
    let deliver, readingSignal;
    context.Deneb.api.post = (url, body, abort) => {
        assert.equal(url, '/deneb/admin/files/inspect');
        assert.equal(body, item.id + '\n' + item.name);
        readingSignal = abort;
        return new Promise(resolve => { deliver = resolve; });
    };
    const sampleFile = {material: '<PLA>', nozzle_mm: '0.25', print_time_seconds: 90062, bounds: 'inside'};
    const old = inspect.onclick();
    const firstResult = deliver;
    assert.equal(inspect['aria-expanded'], 'true');
    assert.equal(info.textContent, 'web.files.busy');
    inspect.onclick();
    assert(readingSignal.aborted && info.hidden);
    async function inspectFile(reply) {
        const task = inspect.onclick();
        deliver(reply);
        await task;
        assert(!info.hidden);
        const output = info.textContent;
        inspect.onclick();
        assert.equal(info.textContent, '');
        return output;
    }
    const latest = inspect.onclick();
    deliver(sampleFile);
    await latest;
    firstResult({...sampleFile, material: 'stale'});
    await old;
    assert.match(info.textContent, /0\.25 mm\n.*<PLA>\n.*25:01:02\nweb\.files\.bounds_inside$/);
    inspect.onclick();
    assert.match(await inspectFile({...sampleFile, bounds: 'outside'}), /bounds_outside$/);
    const dimensions = {...sampleFile, size_x_um: 15125, size_y_um: 0, size_z_um: 10001};
    assert.match(await inspectFile(dimensions), /web\.files\.size · 15\.125 × 0 × 10\.001 mm\nweb\.files\.bounds_inside$/);
    assert.match(await inspectFile({...dimensions, size_x_um: 223000, size_y_um: 220000, size_z_um: 205000}),
        /223 × 220 × 205 mm/);
    for (const bad of [{size_y_um: undefined}, {size_x_um: null}, {size_z_um: '10'}, {size_y_um: -1},
        {size_x_um: 1.5}, {size_x_um: 223001}, {size_y_um: 220001}, {size_z_um: 205001},
        {bounds: 'outside'}, {bounds: 'unknown'}]) {
        assert.equal(await inspectFile({...dimensions, ...bad}), 'web.files.inspect_failed');
    }
    assert.match(await inspectFile({material: '', nozzle_mm: '', print_time_seconds: 0, bounds: 'unknown'}),
        /nozzle · —\n.*material · —\n.*estimate · —\n.*bounds_unknown$/);
    // The service reports a missing declaration separately from a failed check.
    const translate = context.Deneb.i18n.t;
    const english = JSON.parse(fs.readFileSync(path.join(__dirname, '../www/locales/en.json'), 'utf8'));
    context.Deneb.i18n.t = key => english[key] || key;
    assert.match(await inspectFile({...sampleFile, bounds: 'unknown'}), /declares no bounds\.$/);
    assert.match(await inspectFile({...sampleFile, bounds: 'outside'}),
        /incomplete, invalid or outside the build volume\.$/);
    context.Deneb.i18n.t = translate;
    for (const bad of [{material: null}, {bounds: 'same'}, {nozzle_mm: 0.4},
        {print_time_seconds: -1}, {print_time_seconds: 1.5}]) {
        assert.equal(await inspectFile({...sampleFile, ...bad}), 'web.files.inspect_failed');
    }
    const stalledRead = inspect.onclick();
    advance(10000);
    assert(readingSignal.aborted);
    deliver(sampleFile);
    await stalledRead;
    assert.equal(info.textContent, 'web.files.inspect_failed');
    inspect.onclick();
    const detached = inspect.onclick();
    inspect.isConnected = false;
    deliver(sampleFile);
    await detached;
    assert.equal(info.textContent, 'web.files.busy');
    context.Deneb.api.post = pageFiles;

    context.document.querySelectorAll = selector => selector === '[data-reprint]' ? [list.row.print] : [];
    const idle = context.Deneb.ui.lastStatus;
    const refused = {...idle, status: 'error', has_error: true, print_start_allowed: true};
    for (const [status, allowed] of [
        [refused, true], [{...refused, print_start_allowed: false}, false],
        [{...refused, print_start_allowed: undefined}, false],
        [{...refused, plate_waiting: true}, false], [{...refused, native_active: true}, false],
        [{...refused, connected: false}, false], [{...idle, print_start_allowed: false}, false]
    ]) {
        context.Deneb.ui.lastStatus = status;
        client.updatePrintButtons();
        assert.equal(field('upload-start').disabled, !allowed);
        assert.equal(list.row.print.disabled, !allowed);
    }
    context.Deneb.ui.lastStatus = idle;
    context.Deneb.ui.lastStatus.plate_waiting = true;
    client.updatePrintButtons();
    assert.equal(list.row.print.disabled, true);
    const promptCount = questions.length;
    await list.row.print.onclick();
    assert.equal(questions.length, promptCount);
    context.Deneb.ui.lastStatus.plate_waiting = false;
    client.updatePrintButtons();
    assert.equal(list.row.print.disabled, false);
    assert.equal(field('upload-start').disabled, false);
    assert.ok(!field('stored-next').hidden);
    await field('stored-next').onclick();
    assert.ok(field('stored-next').hidden);
    await field('stored-prev').onclick();
    assert.deepEqual(offsets, ['0', '8', '0']);
    const listing = context.Deneb.api.post;
    const prints = [];
    let updates = 0;
    context.Deneb.loadJobs = () => { ++updates; };
    context.localStorage.setItem = (key, value) => receipts.set(key, value);
    context.Deneb.api.post = async (url, body) => {
        if (url === '/deneb/admin/upload') return post(url, body);
        assert.equal(url, '/deneb/admin/reprint');
        prints.push(body);
        if (prints.length === 1) throw new Error('Lost response');
        return {accepted: true, replayed: true};
    };
    confirmed = false;
    await list.row.print.onclick();
    assert.equal(questions.at(-1), 'web.upload.confirm\n' + item.name);
    assert.equal(prints.length, 0);
    confirmed = true;
    const printing = list.row.print.onclick();
    await list.row.print.onclick();
    await printing;
    assert.equal(field('stored-result').textContent, 'web.files.check');
    assert.equal(prints.length, 1);
    assert.deepEqual(prints[0].split('\n').slice(1), [item.id, item.name]);
    await list.row.print.onclick();
    assert.deepEqual(prints, [prints[0], prints[0]]);
    assert.equal(updates, 1);
    assert.equal(field('stored-result').textContent, 'web.upload.accepted');
    const interrupted = list.row.print.onclick();
    context.Deneb.ui.lastStatus.connected = false;
    await interrupted;
    assert.equal(prints.length, 2);
    context.Deneb.ui.lastStatus.connected = true;
    const slot = 'deneb-reprint-' + item.id;
    const account = field('stored-account');
    const getJobs = context.Deneb.api.get;
    const issued = receipts.get(slot);
    assert.ok(issued && account.hidden);
    let outcome = 'rejected';
    const replay = context.Deneb.api.post;
    context.Deneb.api.post = async (url, body) => {
        if (url === '/deneb/admin/upload') return post(url, body);
        prints.push(body);
        throw {outcome, rejected: outcome === 'rejected'};
    };
    await list.row.print.onclick();
    assert.ok(account.hidden);
    assert.equal(field('stored-result').textContent, 'web.files.rejected');
    outcome = 'unknown';
    await list.row.print.onclick();
    assert.ok(account.hidden);
    outcome = 'reservation_closed';
    await list.row.print.onclick();
    assert(!account.hidden);
    assert.equal(receipts.get(slot), issued);
    assert.deepEqual(prints.slice(-3).map(body => body.split('\n')[0]), [issued, issued, issued]);
    const prompt = questions.length;
    let queue;
    context.Deneb.api.get = async url => {
        assert.equal(url, '/deneb/print_jobs');
        return queue;
    };
    for (queue of [{}, {current: {}, pending: []}, {current: null, pending: [{}]}])
        await account.onclick();
    queue = {current: null, pending: []};
    context.Deneb.ui.lastStatus.plate_waiting = true;
    await account.onclick();
    context.Deneb.ui.lastStatus.plate_waiting = false;
    assert.equal(questions.length, prompt);
    confirmed = false;
    await account.onclick();
    assert.equal(questions.at(-1), 'web.files.account_prompt\n' + item.name);
    assert.equal(receipts.get(slot), issued);
    confirmed = true;
    const staleResolution = account.onclick();
    receipts.set(slot, 'f'.repeat(32));
    await staleResolution;
    assert.equal(receipts.get(slot), 'f'.repeat(32));
    receipts.set(slot, issued);
    const resolving = account.onclick();
    await account.onclick();
    await resolving;
    assert.equal(questions.length, prompt + 2);
    assert.equal(receipts.has(slot), false);
    assert.equal(prints.length, 5);
    assert.ok(account.hidden);
    assert.equal(field('stored-result').textContent, 'web.files.accounted');
    context.Deneb.api.get = getJobs;
    context.Deneb.api.post = replay;
    await list.row.print.onclick();
    assert.equal(prints.length, 6);
    assert.notEqual(prints.at(-1).split('\n')[0], issued);
    context.Deneb.api.post = listing;
    confirmed = false;
    const before = calls.length;
    await list.row.button.onclick();
    assert.equal(questions.at(-1), 'web.files.confirm\n' + item.name);
    assert.equal(calls.length, before);
    confirmed = true;
    reply = {deleted: true};
    storage = async () => ({free_bytes: 1234});
    await list.row.button.onclick();
    assert.deepEqual(calls.at(-1), ['/deneb/admin/files', item.id + '\n' + item.name]);
    assert.equal(field('stored-result').textContent, 'web.files.deleted');
    assert.equal(client.space, 1234);
    context.Deneb.api.post = async () => { throw new Error(); };
    await client.files(0);
    assert.equal(field('stored-result').textContent, 'web.files.unavailable');

    // A folder and a selected print are distinct requests. Never turn an
    // import into a print, even when the reply is lost after committing.
    const seen = [], copies = [];
    const usbList = field('usb-list');
    usbList.appendChild = row => { usbList.row = row; };
    const result = field('usb-result');
    const dir = {folder: true, name: 'Pièces & 2'};
    context.Deneb.api.post = async (url, body) => {
        assert.equal(url, '/deneb/admin/usb');
        seen.push(body);
        if (body === '0\n') return {files: [dir], more: false};
        return {files: Array(8).fill(item), more: body.startsWith('0\n')};
    };
    context.Deneb.api.put = async (url, body) => {
        copies.push([url, body]);
        return {saved: true, name: 'copy.gcode'};
    };
    await client.usb(0, '');
    const open = usbList.row.print;
    assert.equal(open.textContent, 'web.usb.open');
    await open.onclick();
    await open.onclick();
    assert.equal(field('usb-path').textContent, '/' + dir.name);
    await field('usb-next').onclick();
    await field('usb-prev').onclick();
    assert.deepEqual(seen, ['0\n', '0\n' + dir.name, '8\n' + dir.name, '0\n' + dir.name]);
    const save = usbList.row.print;
    confirmed = false;
    await save.onclick();
    const relative = dir.name + '/' + item.name;
    assert.equal(questions.at(-1), 'web.usb.confirm\n' + relative);
    confirmed = true;
    context.Deneb.ui.lastStatus.connected = false;
    await save.onclick();
    assert.equal(result.textContent, 'web.upload.busy');
    context.Deneb.ui.lastStatus.connected = true;
    const copy = save.onclick();
    await save.onclick();
    await copy;
    assert.deepEqual(copies, [['/deneb/admin/usb', item.id + '\n' + relative]]);
    assert.equal(result.textContent, 'web.usb.saved copy.gcode');
    await field('usb-up').onclick();
    assert.equal(seen.at(-1), '0\n');
    for (const reason of ['absent', 'busy', 'changed', 'exists', 'space', 'size', '']) {
        await client.usb(0, dir.name);
        context.Deneb.api.put = async () => {
            copies.push(reason);
            throw Object.assign(new Error(), {rejected: !!reason, reason});
        };
        await usbList.row.print.onclick();
        assert.equal(result.textContent, {space: 'web.upload.space', size: 'web.files.bounds_outside'}[reason] ||
            'web.usb.' + (reason || 'unknown'));
    }
    assert.equal(copies.length, 8);

    await usbFolderRefresh(dir, seen, copies);
    await client.usb(0, dir.name);
    // Exercise the production PUT helper all the way to the fetch boundary.
    let saveSignal;
    context.fetch = (url, options) => {
        assert.equal(url, '/api/v1/deneb/admin/usb');
        assert.equal(options.method, 'PUT');
        saveSignal = options.signal;
        return new Promise((resolve, reject) => {
            saveSignal.addEventListener('abort', () => reject(Error('timeout')));
        });
    };
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/api.js'), 'utf8'), context);
    const stalled = usbList.row.print.onclick();
    assert.ok(saveSignal);
    advance(29999);
    assert.equal(saveSignal.aborted, false);
    advance(1);
    assert.equal(saveSignal.aborted, true);
    await stalled;
    assert.equal(result.textContent, 'web.usb.unknown');
    assert.equal(timers.size, 0);
    let release;
    context.Deneb.api.post = () => new Promise(resolve => { release = resolve; });
    const delayed = client.usb(0, '');
    fields['usb-card'] = {hidden: false};
    result.textContent = 'new visit';
    release({files: [dir], more: false});
    await delayed;
    assert.equal(result.textContent, 'new visit');
}

run().then(closedUploads).catch(err => { console.error(err); process.exitCode = 1; });
