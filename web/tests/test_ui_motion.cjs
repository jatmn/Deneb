/* SPDX-License-Identifier: MPL-2.0 */
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const context = {};
vm.createContext(context);
vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/ui.js'), 'utf8'), context);
const ui = context.Deneb.ui;
const idle = {status: 'idle', connected: true, is_printing: false, is_paused: false, has_error: false};
/* Motion controls follow the backend's manual admission while a queued
 * operation (for example Home after its RPC returned) still runs. */
assert.equal(ui.motionAllowed(Object.assign({}, idle, {manual_action_allowed: false})), false);
assert.equal(ui.motionAllowed(Object.assign({}, idle, {manual_action_allowed: true})), true);
assert.equal(ui.motionAllowed(idle), true, 'older status without the field keeps prior behavior');
const heating = Object.assign({}, idle, {status: 'heating', native_stop_allowed: true});
assert.equal(ui.motionAllowed(heating), false, 'standalone heat must not allow travel');
const abortButton = {disabled: true};
context.document = {getElementById: id => id === 'abort-print-btn' ? abortButton : null};
ui.updateStatusPage(heating);
assert.equal(abortButton.disabled, false, 'standalone heat remains stoppable');
ui.updateStatusPage(idle);
assert.equal(abortButton.disabled, true);
console.log('Web motion readiness passed');
