/* SPDX-License-Identifier: MPL-2.0 */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const timers = new Map();
const sources = [];
let id = 0;
const context = {
    localStorage: {getItem: () => null, setItem() {}, removeItem() {}},
    window: {location: {}, AbortController},
    setTimeout(fn, ms) { timers.set(++id, {fn, ms}); return id; },
    clearTimeout(key) { timers.delete(key); },
    EventSource: function() {
        this.close = () => { this.closed = true; };
        this.addEventListener = (name, fn) => { this[name] = fn; };
        sources.push(this);
    }
};
function timer(ms) {
    const pending = [...timers.values()].filter(item => item.ms === ms);
    assert.equal(pending.length, 1, 'expected one timer at ' + ms + ' ms');
    return pending[0];
}
function fire(ms) {
    const target = timer(ms);
    for (const [key, item] of timers) if (item === target) timers.delete(key);
    target.fn();
}
vm.createContext(context);
vm.runInContext(fs.readFileSync(require('node:path').join(__dirname, '../www/js/api.js'), 'utf8'), context);
const api = context.Deneb.api;
const originalGet = api.get;
api.get = () => Promise.reject(new Error('REST unavailable'));
api.connectSSE();
const oldError = sources[0].onerror;
oldError();
oldError();
timer(3000);
api.disconnectSSE();
assert.equal(timers.size, 0, 'explicit disconnect cancels reconnect');
oldError();
assert.equal(timers.size, 0, 'obsolete source cannot reconnect');
api.connectSSE();
oldError();
assert.equal(timers.size, 1, 'only the active stream deadline remains');
timer(5000);
const active = sources.at(-1);
active.onerror();
assert.equal(active.closed, true, 'native retry is closed before our retry');
fire(3000);
assert.equal(sources.length, 3);
api.disconnectSSE();

async function testStatusFallback() {
    for (const [status, body, rejected] of [
        [400, {outcome: 'rejected'}, true], [403, {outcome: 'rejected'}, true],
        [503, {message: 'busy', outcome: 'rejected'}, true], [503, {message: 'Settings unavailable'}, false],
        [503, {outcome: 'unknown'}, false], [502, {}, false]
    ]) {
        context.fetch = async () => ({status, ok: false, json: async () => body});
        await assert.rejects(api.put('/deneb/admin/ssh', 'off'), error => error.rejected === rejected);
    }
    context.fetch = async () => ({status: 503, ok: false,
        json: async () => ({outcome: 'rejected', pairing_consumed: true})});
    await assert.rejects(api.put('/deneb/admin/password', 'fixture'),
        error => error.rejected && error.pairingConsumed);
    context.fetch = async () => ({status: 409, ok: false,
        json: async () => ({message: 'Confirmation expired', outcome: 'expired'})});
    await assert.rejects(api.put('/deneb/admin/format', '0'.repeat(32)),
        error => !error.rejected && error.outcome === 'expired');
    context.fetch = async () => ({status: 502, ok: false, json: async () => ({outcome: 7})});
    await assert.rejects(api.put('/deneb/admin/format', '0'.repeat(32)), error => error.outcome === '');
    const updates = [];
    const requests = [];
    api.onStatus(data => updates.push(data.status));
    api.get = path => {
        assert.equal(path, '/printer');
        return new Promise(resolve => requests.push(resolve));
    };

    api.connectSSE();
    const startup = api.pollStatus();
    requests.shift()({status: 'idle'});
    await startup;
    assert.deepEqual(updates, ['idle']);

    const delayed = api.pollStatus();
    sources.at(-1).onmessage({data: '{"status":"printing"}'});
    api.disconnectSSE();
    requests.shift()({status: 'idle'});
    await delayed;
    assert.deepEqual(updates, ['idle', 'printing'], 'a delayed poll cannot replace streamed status');

    const disconnected = api.pollStatus();
    requests.shift()({status: 'offline'});
    await disconnected;
    assert.deepEqual(updates, ['idle', 'printing', 'offline']);

    api.connectSSE();
    const printing = sources.at(-1);
    printing.onmessage({data: '{"status":"printing","connected":true}'});
    api.pollStatus();
    assert.equal(requests.length, 0, 'an active status stream owns display updates');
    printing.onerror();
    assert.equal(updates.at(-1), 'offline', 'release old data before the fallback request completes');
    timer(3000);
    assert.equal(requests.length, 1, 'a broken status stream starts REST fallback');
    requests.shift()({status: 'paused'});
    await Promise.resolve();
    assert.deepEqual(updates, ['idle', 'printing', 'offline', 'printing', 'offline', 'paused']);

    const older = api.pollStatus();
    const newer = api.pollStatus();
    requests.pop()({status: 'idle'});
    await newer;
    requests.shift()({status: 'paused'});
    await older;
    assert.equal(updates.at(-1), 'idle', 'an older fallback reply cannot replace a newer one');
    api.disconnectSSE();
    api.get = async () => { throw Error('unavailable'); };
    await api.pollStatus();
    assert.equal(updates.at(-1), 'offline', 'REST failure must clear previously live status');
    api.connectSSE();
    const failed = api.pollStatus();
    sources.at(-1).onmessage({data: '{"status":"paused"}'});
    await failed;
    assert.equal(updates.at(-1), 'paused', 'a late failure cannot override a new stream');
    api.disconnectSSE();
}

async function testSilentLinkLoss() {
    const updates = [], requests = [];
    api.onStatus(data => updates.push(data));
    api.get = originalGet;
    context.fetch = (url, opts) => {
        assert.equal(url, '/api/v1/printer');
        return new Promise(resolve => requests.push({signal: opts.signal, resolve}));
    };
    api.connectSSE();
    const source = sources.at(-1);
    const initial = timer(5000);
    source.onmessage({data: '{"status":"printing","connected":true,"is_printing":true}'});
    const afterStatus = timer(5000);
    assert.notEqual(afterStatus, initial);
    source.ping();
    assert.notEqual(timer(5000), afterStatus, 'idle heartbeats extend the stream deadline');
    assert.equal(updates.length, 1, 'no status redraw on ping');
    fire(5000);
    assert.equal(source.closed, true);
    assert.equal(updates.at(-1).connected, false);
    assert.equal(updates.at(-1).is_printing, true, 'retain Stop eligibility until fallback resolves');
    assert.equal(updates.at(-1).serviceUnavailable, undefined, 'REST may still work');
    source.onerror();
    source.ping();
    assert.equal(requests.length, 1, 'a stalled stream triggers one fallback');
    assert.equal(requests[0].signal.aborted, false);
    fire(2500);
    assert.equal(requests[0].signal.aborted, true, 'a stalled poll releases the browser connection');
    assert.equal(updates.at(-1).serviceUnavailable, true);
    fire(3000);
    const next = sources.at(-1);
    assert.notEqual(next, source);
    const pending = timer(5000);
    next.ping();
    assert.equal(timer(5000), pending, 'a heartbeat alone cannot confirm status');
    next.onmessage({data: '{"status":"paused"}'});
    requests[0].resolve({ok: true, json: async () => ({status: 'idle'})});
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(updates.at(-1).status, 'paused', 'late fallback cannot undo recovery');
    next.onmessage({data: '{}'});
    next.ping();
    assert.equal(next.closed, true, 'a missing snapshot cannot be covered up by heartbeats');
    timer(3000);
    api.pollStatus();
    assert.equal(requests[1].signal.aborted, true, 'a new poll cancels the old request');
    api.disconnectSSE();
    assert.equal(requests[2].signal.aborted, true);
    assert.equal(timers.size, 0, 'disconnect leaves neither poll nor stream timers');
}

async function testPageRestore() {
    const events = {}, polls = [], updates = [];
    context.document = {
        hidden: true, body: {hasAttribute: () => false},
        addEventListener(name, fn) { events[name] = fn; }
    };
    context.window.addEventListener = (name, fn) => { events[name] = fn; };
    context.Deneb.i18n = {load() {}};
    context.Deneb.ui = {updateStatus(data) { updates.push(data); }};
    context.fetch = (url, opts) => {
        assert.equal(opts.method, 'GET');
        if (url === '/api/v1/deneb/version')
            return Promise.resolve({ok: true, json: async () => ({setup_complete: true})});
        assert.equal(url, '/api/v1/printer');
        return new Promise(resolve => polls.push({signal: opts.signal, resolve}));
    };
    vm.runInContext(fs.readFileSync(require('node:path').join(__dirname, '../www/js/app.js'), 'utf8'), context);
    context.Deneb.route = () => {};
    const count = sources.length;
    context.Deneb.init();
    assert.equal(sources.length, count, 'a hidden tab does not consume a stream');
    context.document.hidden = false;
    events.visibilitychange({type: 'visibilitychange'});
    events.pageshow({type: 'pageshow'});
    assert.equal(sources.length, count + 1);
    const old = sources.at(-1);
    old.onmessage({data: '{"status":"printing","connected":true,"is_printing":true}'});
    events.pagehide({type: 'pagehide'});
    assert.ok(old.closed);
    assert.equal(updates.at(-1).connected, false);
    assert.equal(updates.at(-1).is_printing, true, 'preserve Stop eligibility');
    api.pollStatus(); // A command may finish in a background tab.
    api.connectSSE();
    assert.equal(polls.length, 1);
    assert.equal(sources.length, count + 1);
    assert.equal(timers.size, 0);
    events.pageshow({type: 'pageshow'});
    context.document.hidden = true;
    events.visibilitychange({type: 'visibilitychange'});
    assert.ok(polls[1].signal.aborted);
    context.document.hidden = false;
    events.visibilitychange({type: 'visibilitychange'});
    old.onmessage({data: '{"status":"idle","connected":true}'});
    polls[1].resolve({ok: true, json: async () => ({status: 'idle', connected: true})});
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(updates.at(-1).connected, false, 'late events cannot revive stale readings');
    sources.at(-1).onmessage({data: '{"status":"paused","connected":true}'});
    assert.equal(updates.at(-1).status, 'paused');
    assert.ok(polls[2].signal.aborted);
    api.disconnectSSE();
}

testStatusFallback().then(testSilentLinkLoss).then(testPageRestore).then(() => {
    console.log('SSE client lifecycle and status fallback passed');
}).catch(error => {
    console.error(error);
    process.exitCode = 1;
});
