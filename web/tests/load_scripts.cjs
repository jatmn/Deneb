// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

// Cache parsed inputs, never the live controls or VM state.
function parseOnce(parse) {
    const cache = Object.create(null);
    return source => cache[source] ??= parse(source);
}
const script = parseOnce(file => new vm.Script(fs.readFileSync(path.join(__dirname, '../www/js', file + '.js'), 'utf8')));
const pageControls = parseOnce(html => [...html.matchAll(/<[^>]* id="([^"]+)"[^>]*>/g)]);
const tagAttributes = parseOnce(tag => Object.fromEntries(Array.from(tag.matchAll(/ ([\w-]+)="([^"]*)"/g),
    ([, attribute, value]) => [attribute, value])));

module.exports = function loadScripts(browser, ...files) {
    if (!vm.isContext(browser)) vm.createContext(browser);
    for (const file of files) script(file).runInContext(browser);
    return browser.Deneb;
};

// Reloaded API scripts keep the same journal. Some fixtures use a storage
// stub that discards writes and always reports an absent key.
module.exports.storage = function storage(journal, read = key => journal.get(key)) {
    if (!journal) return {getItem: () => null, setItem() {}, removeItem() {}};
    return {
        getItem: read,
        setItem: (key, value) => journal.set(key, value),
        removeItem: key => journal.delete(key)
    };
};

module.exports.answer = (status, data) => ({status, ok: status === 200, json: async () => data});

// Drive the installed HTTPS fixture. Read the token at lookup time, and
// parse the body only when the real API client calls json().
module.exports.servicePage = function servicePage(fields, token, request, web, before, after) {
    return {
        document: {addEventListener() {}, getElementById: id => fields[id]},
        localStorage: {getItem: key => key === 'deneb_token' ? token() : null},
        async fetch(url, {method, headers, body}) {
            before(url, method, body);
            const {status, data} = await request(true, url, method, body, {...web, ...headers});
            if (after) after(url, method);
            return {status, ok: status === 200, json: async () => JSON.parse(data)};
        }
    };
};

// Keep childNodes live across clears and record each live region announcement.
// Controls mounted from markup retain the page's own attributes and roles.
module.exports.element = function element(tag, write = () => {}) {
    const attributes = tag?.startsWith('<') ? {...tagAttributes(tag)} : null;
    let width;
    return {
        tag, childNodes: [], said: [], value: attributes ? '' : undefined,
        get firstChild() { return this.childNodes[0]; },
        get lastChild() { return this.childNodes.at(-1); },
        get textContent() { return this.said.length ? this.said.at(-1) : ''; },
        set textContent(value) { write(); this.childNodes.length = 0; this.said.push(value); },
        style: {
            get width() { return width; },
            set width(value) { write(); width = value; }
        },
        appendChild(child) { write(); this.childNodes.push(child); },
        replaceChild(child, old) {
            const index = this.childNodes.indexOf(old);
            assert.notEqual(index, -1, 'replaceChild needs an attached child');
            write();
            this.childNodes[index] = child;
        },
        setAttribute(name, value) {
            if (attributes) attributes[name] = String(value);
            else this[name] = value;
        },
        getAttribute(name) { return attributes ? attributes[name] ?? null : this[name]; },
        removeAttribute(name) { delete (attributes || this)[name]; }
    };
};

// Navigation replaces just the page's controls. A data-id is not an id.
module.exports.mountPage = function mountPage(fields, html, create, owns = () => true) {
    for (const id of Object.keys(fields)) if (owns(id)) delete fields[id];
    for (const [tag, id] of pageControls(html))
        if (owns(id)) fields[id] = create(tag);
};

module.exports.nextTurn = event => {
    if (event) event();
    return new Promise(resolve => setImmediate(resolve));
};

function checkEffect(compare, event, result, read, expected, message) {
    const actual = read();
    const where = message ?? 'after ' + event + ', checking ' + read;
    if (compare === assert.equal && arguments.length === 4) assert.ok(actual, where);
    else compare(actual, expected, where);
    return result;
}

// Observe the event before timers or promise callbacks can change the page.
// Return any pending work unchanged. Omit the expectation for assert.ok().
function afterEvent(compare, event, ...check) {
    return checkEffect(compare, event, event(), ...check);
}
module.exports.expectNow = afterEvent.bind(null, assert.equal);
module.exports.expectList = afterEvent.bind(null, assert.deepEqual);

// Keep await at the call site. A second yield could change the observed page.
// Select the assertion explicitly so list comparisons never replace identity checks.
module.exports.expectSettled = checkEffect.bind(null, assert.equal, 'completion');
module.exports.expectSequence = checkEffect.bind(null, assert.deepEqual, 'completion');
module.exports.expectMatch = checkEffect.bind(null, assert.match, 'completion');

// Check the route before recording the request or returning the fixture's reply.
function atRoute(route, reply) {
    return (url, ...args) => {
        assert.equal(url, route);
        return reply(...args);
    };
}
module.exports.atRoute = atRoute;

// Async handlers must turn a failed assertion into a rejection.
module.exports.asyncRoute = (route, reply) => {
    const handle = atRoute(route, reply);
    return async (...args) => handle(...args);
};

// Deliver a reply, rejection or timeout after dispatch. Await the original
// operation at the call site so no extra promise turn precedes its checks.
module.exports.finish = function finish(pending, callback, ...args) {
    callback(...args);
    return pending;
};

// Return the signal from onSend to track cancellation. Abort can reject with
// its event or a named error. Otherwise even a late reply can be delivered.
module.exports.delayedRequest = function delayedRequest(onSend, abort) {
    return function send(...args) {
        return new Promise((resolve, reject) => {
            const signal = onSend ? onSend(...args) : args[0];
            Object.assign(send, {resolve, reject});
            send.signal = signal instanceof AbortSignal ? signal : undefined;
            if (abort) signal.addEventListener('abort', abort === true ? reject : () => reject(Error(abort)));
        });
    };
};
