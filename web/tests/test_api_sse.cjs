/* SPDX-License-Identifier: MPL-2.0 */
const assert = require('node:assert/strict');
const loadScripts = require('./load_scripts.cjs');
const {expectNow, expectSettled, expectSequence} = loadScripts;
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
const api = loadScripts(context, 'api').api;
const originalGet = api.get;
api.get = () => Promise.reject(new Error('REST unavailable'));
api.connectSSE();
const oldError = sources[0].onerror;
oldError();
oldError();
timer(3000);
expectNow(() => api.disconnectSSE(), () => timers.size, 0, 'explicit disconnect cancels reconnect');
expectNow(() => oldError(), () => timers.size, 0, 'obsolete source cannot reconnect');
api.connectSSE();
expectNow(() => oldError(), () => timers.size, 1, 'only the active stream deadline remains');
timer(5000);
const active = sources.at(-1);
expectNow(() => active.onerror(), () => active.closed, true, 'native retry is closed before our retry');
expectNow(() => fire(3000), () => sources.length, 3);
api.disconnectSSE();

async function testStatusFallback() {
    function refused(name, value, status, body, check) {
        context.fetch = async () => ({status, ok: false, json: async () => body});
        return assert.rejects(api.put('/deneb/admin/' + name, value), check);
    }
    for (const [status, body, rejected] of [
        [400, {outcome: 'rejected'}, true], [403, {outcome: 'rejected'}, true],
        [503, {message: 'busy', outcome: 'rejected'}, true], [503, {message: 'Settings unavailable'}, false],
        [503, {outcome: 'unknown'}, false], [502, {}, false]
    ]) await refused('ssh', 'off', status, body, error => error.rejected === rejected);
    await refused('password', 'fixture', 503, {outcome: 'rejected', pairing_consumed: true},
        error => error.rejected && error.pairingConsumed);
    await refused('format', '0'.repeat(32), 409, {message: 'Confirmation expired', outcome: 'expired'},
        error => !error.rejected && error.outcome === 'expired');
    await refused('format', '0'.repeat(32), 502, {outcome: 7}, error => error.outcome === '');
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
    expectSequence(await startup, () => updates, ['idle']);

    const delayed = api.pollStatus();
    sources.at(-1).onmessage({data: '{"status":"printing"}'});
    api.disconnectSSE();
    requests.shift()({status: 'idle'});
    expectSequence(await delayed, () => updates, ['idle', 'printing'], 'a delayed poll cannot replace streamed status');

    const disconnected = api.pollStatus();
    requests.shift()({status: 'offline'});
    expectSequence(await disconnected, () => updates, ['idle', 'printing', 'offline']);

    api.connectSSE();
    const printing = sources.at(-1);
    printing.onmessage({data: '{"status":"printing","connected":true}'});
    expectNow(() => api.pollStatus(), () => requests.length, 0, 'an active status stream owns display updates');
    printing.onerror();
    assert.equal(updates.at(-1), 'offline', 'release old data before the fallback request completes');
    expectNow(() => timer(3000), () => requests.length, 1, 'a broken status stream starts REST fallback');
    requests.shift()({status: 'paused'});
    expectSequence(await Promise.resolve(), () => updates, ['idle', 'printing', 'offline', 'printing', 'offline', 'paused']);

    const older = api.pollStatus();
    const newer = api.pollStatus();
    requests.pop()({status: 'idle'});
    await newer;
    requests.shift()({status: 'paused'});
    expectSettled(await older, () => updates.at(-1), 'idle', 'an older fallback reply cannot replace a newer one');
    api.disconnectSSE();
    api.get = async () => { throw Error('unavailable'); };
    expectSettled(await api.pollStatus(), () => updates.at(-1), 'offline', 'REST failure must clear previously live status');
    api.connectSSE();
    const failed = api.pollStatus();
    sources.at(-1).onmessage({data: '{"status":"paused"}'});
    expectSettled(await failed, () => updates.at(-1), 'paused', 'a late failure cannot override a new stream');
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
    expectNow(() => fire(5000), () => source.closed, true);
    assert.equal(updates.at(-1).connected, false);
    assert.equal(updates.at(-1).is_printing, true, 'retain Stop eligibility until fallback resolves');
    assert.equal(updates.at(-1).serviceUnavailable, undefined, 'REST may still work');
    source.onerror();
    expectNow(() => source.ping(), () => requests.length, 1, 'a stalled stream triggers one fallback');
    assert.equal(requests[0].signal.aborted, false);
    expectNow(() => fire(2500), () => requests[0].signal.aborted, true, 'a stalled poll releases the browser connection');
    assert.equal(updates.at(-1).serviceUnavailable, true);
    fire(3000);
    const next = sources.at(-1);
    assert.notEqual(next, source);
    const pending = timer(5000);
    expectNow(() => next.ping(), () => timer(5000), pending, 'a heartbeat alone cannot confirm status');
    next.onmessage({data: '{"status":"paused"}'});
    requests[0].resolve({ok: true, json: async () => ({status: 'idle'})});
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(updates.at(-1).status, 'paused', 'late fallback cannot undo recovery');
    next.onmessage({data: '{}'});
    expectNow(() => next.ping(), () => next.closed, true, 'a missing snapshot cannot be covered up by heartbeats');
    timer(3000);
    expectNow(() => api.pollStatus(), () => requests[1].signal.aborted, true, 'a new poll cancels the old request');
    expectNow(() => api.disconnectSSE(), () => requests[2].signal.aborted, true);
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
    loadScripts(context, 'app');
    context.Deneb.route = () => {};
    const count = sources.length;
    expectNow(() => context.Deneb.init(), () => sources.length, count, 'a hidden tab does not consume a stream');
    context.document.hidden = false;
    events.visibilitychange({type: 'visibilitychange'});
    expectNow(() => events.pageshow({type: 'pageshow'}), () => sources.length, count + 1);
    const old = sources.at(-1);
    old.onmessage({data: '{"status":"printing","connected":true,"is_printing":true}'});
    expectNow(() => events.pagehide({type: 'pagehide'}), () => old.closed);
    assert.equal(updates.at(-1).connected, false);
    assert.equal(updates.at(-1).is_printing, true, 'preserve Stop eligibility');
    api.pollStatus(); // A command may finish in a background tab.
    expectNow(() => api.connectSSE(), () => polls.length, 1);
    assert.equal(sources.length, count + 1);
    assert.equal(timers.size, 0);
    events.pageshow({type: 'pageshow'});
    context.document.hidden = true;
    expectNow(() => events.visibilitychange({type: 'visibilitychange'}), () => polls[1].signal.aborted);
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
