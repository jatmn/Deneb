// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

// Compile once per process. Run anew for each page or reload in its own VM.
const scripts = Object.create(null);
module.exports = function loadScripts(browser, ...files) {
    if (!vm.isContext(browser)) vm.createContext(browser);
    for (const file of files) {
        scripts[file] ??= new vm.Script(fs.readFileSync(path.join(__dirname, '../www/js', file + '.js'), 'utf8'));
        scripts[file].runInContext(browser);
    }
    return browser.Deneb;
};

// Keep childNodes live across clears and record each live region announcement.
// Controls mounted from markup retain the page's own attributes and roles.
module.exports.element = function element(tag, write = () => {}) {
    const attributes = tag?.startsWith('<') ? Object.fromEntries(Array.from(tag.matchAll(/ ([\w-]+)="([^"]*)"/g),
        ([, attribute, value]) => [attribute, value])) : null;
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
    for (const [tag, id] of html.matchAll(/<[^>]* id="([^"]+)"[^>]*>/g))
        if (owns(id)) fields[id] = create(tag);
};

module.exports.nextTurn = event => {
    if (event) event();
    return new Promise(resolve => setImmediate(resolve));
};

function checkEffect(compare, event, read, expected, message) {
    const actual = read();
    const where = message ?? 'after ' + event + ', checking ' + read;
    if (compare === assert.equal && arguments.length === 3) assert.ok(actual, where);
    else compare(actual, expected, where);
}

// Observe the event before timers or promise callbacks can change the page.
// Return any pending work unchanged. Omit the expectation for assert.ok().
function afterEvent(compare, event, ...check) {
    const result = event();
    checkEffect(compare, event, ...check);
    return result;
}
module.exports.expectNow = afterEvent.bind(null, assert.equal);
module.exports.expectList = afterEvent.bind(null, assert.deepEqual);

// Keep await at the call site. A second yield could change the observed page.
// Select the assertion explicitly so list comparisons never replace identity checks.
function afterCompletion(compare, result, ...check) {
    checkEffect(compare, 'completion', ...check);
    return result;
}
module.exports.expectSettled = afterCompletion.bind(null, assert.equal);
module.exports.expectSequence = afterCompletion.bind(null, assert.deepEqual);
module.exports.expectMatch = afterCompletion.bind(null, assert.match);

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

// A held request gets a fresh promise on every call. Keep the earlier
// resolver explicitly when a newer call must finish first.
module.exports.delayedRequest = function delayedRequest(onSend) {
    return function send(...args) {
        return new Promise((resolve, reject) => {
            if (onSend) onSend(...args);
            Object.assign(send, {resolve, reject});
        });
    };
};

module.exports.pendingReply = function pendingReply(signal, message, ready) {
    return new Promise((resolve, reject) => {
        if (ready) ready(resolve);
        signal.addEventListener('abort', () => reject(Error(message)));
    });
};
