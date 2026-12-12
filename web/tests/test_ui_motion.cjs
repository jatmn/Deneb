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

/* Live events should update the open controls without repeatedly announcing
 * the same status. Keep the newest position when returning from another tab. */
const jog = {disabled: true};
let announcements = 0;
const fields = {
    'status-dot': {},
    'status-text': {
        get textContent() { return this.value; },
        set textContent(value) { this.value = value; announcements++; }
    },
    'motion-pos-x': {},
    'motion-note': {classList: {toggle() {}}}
};
context.document = {
    getElementById: id => fields[id] || null,
    querySelectorAll: selector => selector === '[data-motion-btn]' ? [jog] : []
};
context.Deneb.i18n = {t: (key, fallback) => fallback};
ui.currentPage = 'control';
ui.updateStatus({...idle, pos_x: 12});
assert.equal(jog.disabled, false);
assert.equal(fields['motion-pos-x'].textContent, '12.0');
ui.updateStatus({...idle, pos_x: 13, manual_action_allowed: false});
assert.equal(announcements, 1);
assert.equal(jog.disabled, true);
assert.equal(fields['motion-pos-x'].textContent, '13.0');
ui.currentPage = 'settings';
ui.updateStatus({...idle, status: 'paused', pos_x: 14});
assert.equal(fields['status-text'].textContent, 'paused');
assert.equal(fields['motion-pos-x'].textContent, '13.0');
ui.currentPage = 'control';
ui.updateStatus(ui.lastStatus);
assert.equal(fields['motion-pos-x'].textContent, '14.0');
assert.equal(jog.disabled, true);
console.log('Web motion readiness and live status passed');
