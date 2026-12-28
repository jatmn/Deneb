// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

// Keep the caller's browser state across later script loads and client reloads.
module.exports = function loadScripts(browser, ...files) {
    if (!vm.isContext(browser)) vm.createContext(browser);
    for (const file of files)
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js', file + '.js'), 'utf8'), browser);
    return browser.Deneb;
};

module.exports.nextTurn = () => new Promise(resolve => setImmediate(resolve));

function checkEffect(compare, event, read, expected, message) {
    const actual = read();
    const where = message ?? 'after ' + event + ', checking ' + read;
    if (compare === assert.equal && arguments.length === 3) assert.ok(actual, where);
    else compare(actual, expected, where);
}

// Observe the event before timers or promise callbacks can change the page.
// Return any pending work unchanged. Omit the expectation for assert.ok().
module.exports.expectNow = function expectNow(event, ...check) {
    const result = event();
    checkEffect(assert.equal, event, ...check);
    return result;
};

// Keep await at the call site. A second yield could change the observed page.
// Select the assertion explicitly so list comparisons never replace identity checks.
function afterCompletion(compare, result, ...check) {
    checkEffect(compare, 'completion', ...check);
    return result;
}
module.exports.expectSettled = afterCompletion.bind(null, assert.equal);
module.exports.expectSequence = afterCompletion.bind(null, assert.deepEqual);
module.exports.expectMatch = afterCompletion.bind(null, assert.match);
