// SPDX-License-Identifier: MPL-2.0
'use strict';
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
