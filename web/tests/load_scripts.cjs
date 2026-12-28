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

function checkEffect(event, read, expected, message) {
    const actual = read();
    const where = message ?? 'after ' + event + ', checking ' + read;
    if (arguments.length === 2) assert.ok(actual, where);
    else assert.equal(actual, expected, where);
}

// Observe the event before timers or promise callbacks can change the page.
// Return any pending work unchanged. Omit the expectation for assert.ok().
module.exports.expectNow = function expectNow(event, ...check) {
    const result = event();
    checkEffect(event, ...check);
    return result;
};

// Keep await at the call site. Another async wrapper would yield again
// before the caller could inspect the page or use the resolved value.
module.exports.expectSettled = function expectSettled(result, ...check) {
    checkEffect('completion', ...check);
    return result;
};
