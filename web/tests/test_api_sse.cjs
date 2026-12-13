/* SPDX-License-Identifier: MPL-2.0 */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const timers = new Map();
const sources = [];
let id = 0;
const context = {
    localStorage: {getItem: () => null, setItem() {}, removeItem() {}},
    window: {location: {}},
    setTimeout(fn) { timers.set(++id, fn); return id; },
    clearTimeout(key) { timers.delete(key); },
    EventSource: function() { this.close = () => { this.closed = true; }; sources.push(this); }
};
vm.createContext(context);
vm.runInContext(fs.readFileSync(require('node:path').join(__dirname, '../www/js/api.js'), 'utf8'), context);
const api = context.Deneb.api;
api.get = () => Promise.reject(new Error('REST unavailable'));
api.connectSSE();
const oldError = sources[0].onerror;
oldError();
oldError();
assert.equal(timers.size, 1, 'only one pending reconnect');
api.disconnectSSE();
assert.equal(timers.size, 0, 'explicit disconnect cancels reconnect');
oldError();
assert.equal(timers.size, 0, 'obsolete source cannot reconnect');
api.connectSSE();
oldError();
assert.equal(timers.size, 0, 'obsolete source cannot replace a new connection');
const active = sources.at(-1);
active.onerror();
assert.equal(active.closed, true, 'native retry is closed before our retry');
const retry = [...timers.values()][0];
timers.clear();
retry();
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
    printing.onmessage({data: '{"status":"printing"}'});
    api.pollStatus();
    assert.equal(requests.length, 0, 'an active status stream owns display updates');
    printing.onerror();
    assert.equal(timers.size, 1, 'reconnect remains scheduled');
    assert.equal(requests.length, 1, 'a broken status stream starts REST fallback');
    requests.shift()({status: 'paused'});
    await Promise.resolve();
    assert.deepEqual(updates, ['idle', 'printing', 'offline', 'printing', 'paused']);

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

testStatusFallback().then(() => {
    console.log('SSE client lifecycle and status fallback passed');
}).catch(error => {
    console.error(error);
    process.exitCode = 1;
});
