#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Prove the Web UI jobs renderer does not parse untrusted job fields as HTML.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
UI_JS="$REPO_ROOT/web/www/js/ui.js"

if [ ! -f "$UI_JS" ]; then
    echo "FAIL: missing $UI_JS" >&2
    exit 1
fi

if grep -E 'innerHTML|outerHTML|document\.write' "$UI_JS"; then
    echo "FAIL: HTML sinks remain in web/www/js/ui.js" >&2
    exit 1
fi
echo "PASS: web/www/js/ui.js has no innerHTML/outerHTML/document.write sinks"

if ! command -v node >/dev/null 2>&1; then
    echo "FAIL: node is required for the jobs XSS renderer self-test" >&2
    exit 1
fi

cd "$REPO_ROOT"
node <<'EOF'
const assert = require('node:assert/strict');
const loadScripts = require('./web/tests/load_scripts.cjs');
const forbidden = () => assert.fail('jobs renderer attempted to parse HTML');

function element(tag) {
    const node = {
        tagName: tag.toUpperCase(),
        childNodes: [],
        attributes: Object.create(null),
        className: '',
        style: {},
        get firstChild() { return this.childNodes[0] || null; },
        get textContent() { return this.childNodes.length ? this.childNodes.map(child => child.textContent).join('') : this.text || ''; },
        set textContent(value) {
            // Like the DOM, assigning text replaces the previous children.
            this.childNodes = [];
            this.text = value == null ? '' : String(value);
        },
        appendChild(child) {
            this.childNodes.push(child);
            child.parentNode = this;
            return child;
        },
        getAttribute(name) { return this.attributes[name] ?? null; },
        setAttribute(name, value) {
            this.attributes[name] = String(value);
            if (name === 'class') this.className = String(value);
            if (name === 'id') this.id = String(value);
        }
    };
    for (const property of ['innerHTML', 'outerHTML'])
        Object.defineProperty(node, property, {get: forbidden, set: forbidden});
    return node;
}

const jobs = {};
const lists = ['current', 'pending', 'history'];
for (const list of lists) {
    const id = 'jobs-' + list;
    jobs[id] = Object.assign(element('div'), {id});
}
const {ui} = loadScripts({
    Deneb: {i18n: {t: (key, fallback) => fallback || key}},
    document: {
        getElementById: id => jobs[id] || null,
        createElement: element,
        querySelectorAll: () => [],
        write: forbidden,
        importNode: forbidden
    },
    DOMParser: forbidden
}, 'ui');

// Inspect every node, including its class, inline progress and attributes.
function* walk(node) {
    yield node;
    for (const child of node.childNodes) yield* walk(child);
}
function find(list, field) {
    const node = [...walk(jobs['jobs-' + list])].find(el => el.className.split(' ').includes('jobs-item-' + field));
    assert.ok(node, list + ' missing ' + field);
    return node;
}

const name = '<img src=x onerror=alert(1)>';
const state = 'printing"><img src=x onerror=alert(1)>';
const source = '<svg onload=alert(1)>';
// The current badge uses live status, independently of the listed state.
ui.lastStatus = {connected: true, status: state, is_printing: true};
ui.updateJobsPage({
    current: {name, state, progress: 40, time_total: 120, time_elapsed: 60, time_left: 60},
    pending: [{name, source}],
    history: [{name, source, state, progress: 80, time_total: 120, time_elapsed: 96}]
});
for (const list of lists) {
    const id = 'jobs-' + list;
    for (const node of walk(jobs[id])) {
        assert.equal(node.tagName, 'DIV', id);
        for (const value of [node.className, node.style.width, ...Object.values(node.attributes)])
            assert.doesNotMatch(String(value), /<|onerror|onload/, id);
    }
    assert.equal(find(list, 'name').textContent, name, id);
}
const badge = find('current', 'status');
assert.equal(badge.className, 'jobs-item-status');
assert.equal(badge.textContent, state);

ui.lastStatus = {connected: true, status: 'printing', is_printing: true};
const benign = {
    current: {name: 'benchy.gcode', state: 'printing', progress: 25, time_total: 60, time_elapsed: 15, time_left: 45},
    pending: [],
    history: [{name: 'done.gcode', state: 'completed', progress: 100, time_total: 10, time_elapsed: 10, source: 'local'}]
};
ui.updateJobsPage(benign);
assert.equal(find('current', 'status').className, 'jobs-item-status printing');
assert.equal(find('history', 'status').className, 'jobs-item-status completed');
assert.match(jobs['jobs-pending'].textContent, /No pending jobs/);
// Rebuild the current row as well as updating the existing one.
jobs['jobs-current'].textContent = '';
ui.updateJobsPage(benign);
assert.equal(find('current', 'status').className, 'jobs-item-status printing');
console.log('PASS: jobs renderer treats untrusted fields as text');
console.log('PASS: allowlisted job states still apply CSS classes');
EOF
