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
for (const invalid of [null, {}, {status: 'idle'}, {connected: true},
    {...idle, status: 'offline'}, {...idle, serviceUnavailable: true}, {...idle, has_error: true}]) {
    assert.equal(ui.controlsAvailable(invalid), false);
    assert.equal(ui.motionAllowed(invalid), false);
}
assert.match(ui.pages.status(), /id="progress-text">--</);
assert.doesNotMatch(ui.pages.jobs(), /No active print job|web\.jobs\.no_(pending|history)/);
// The touchscreen shows the pairing code in four groups. Leave room for the spaces.
const pairInputs = (ui.pages.setup() + ui.pages.settings()).match(/<input[^>]*id="(?:pair-code|ssh-pair)"[^>]*>/g);
assert.equal(pairInputs.length, 3);
for (const input of pairInputs) assert.ok(/maxlength="(\d+)"/.exec(input)[1] >= '0123 4567 89ab cdef'.length);

/* Live events should update the open controls without repeatedly announcing
 * the same status. Keep the newest position when returning from another tab. */
const jog = {disabled: true};
const heat = {disabled: false};
let announcements = 0;
const fields = {
    'status-dot': {},
    'status-text': {
        get textContent() { return this.value; },
        set textContent(value) { this.value = value; announcements++; }
    },
    'motion-pos-x': {},
    'pause-print-btn': {},
    'resume-print-btn': {},
    'motion-note': {classList: {toggle() {}}}
};
context.document = {
    getElementById: id => fields[id] || null,
    querySelectorAll: selector => selector === '[data-motion-btn]' ? [jog] :
        selector === '.heat input, .heat button' ? [heat] : []
};
context.Deneb.i18n = {t: (key, fallback) => fallback};
ui.currentPage = 'control';
ui.updateMotionState();
assert.ok(heat.disabled && jog.disabled);
assert.ok(fields['pause-print-btn'].disabled && fields['resume-print-btn'].disabled);
ui.updateStatus({...idle, pos_x: 12});
assert.equal(heat.disabled, false);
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
context.window = {scrollTo() {}};
context.Deneb.i18n.apply = () => {};
let pageFocus = 0;
fields.content = {
    querySelector: selector => selector === 'h1' ? {} : null,
    focus() { pageFocus++; }
};
ui.setTrustedStaticHtml = (content, html) => {
    assert.equal(content, fields.content);
    assert.match(html, /id="motion-pos-x"/);
    fields['motion-pos-x'] = {};
};
ui.showPage('control');
assert.equal(pageFocus, 1);
assert.equal(fields['motion-pos-x'].textContent, '14.0');
assert.equal(jog.disabled, true);
const running = {...idle, status: 'printing', is_printing: true, pos_x: 14, progress: 40,
    filename: 'prior.gcode', time_left: 120, nozzle_temp_cur: 190, nozzle_temp_set: 195};
const stale = {...running, connected: false};
ui.updateStatus(running);
assert.equal(pageFocus, 1, 'telemetry must leave focus alone');
assert.ok(!fields['pause-print-btn'].disabled && fields['resume-print-btn'].disabled);
ui.updateStatus(stale);
assert.equal(fields['motion-pos-x'].textContent, '--');
assert.ok(heat.disabled && jog.disabled);
assert.ok(fields['pause-print-btn'].disabled && fields['resume-print-btn'].disabled);
ui.updateStatus({...running, status: 'paused', is_paused: true});
assert.ok(fields['pause-print-btn'].disabled && !fields['resume-print-btn'].disabled);

ui.currentPage = 'status';
fields['progress-fill'] = {style: {}};
fields['abort-print-btn'] = {disabled: true};
const heating = Object.assign({}, idle, {status: 'heating', native_stop_allowed: true});
assert.equal(ui.motionAllowed(heating), false, 'standalone heat must not allow travel');
ui.updateStatus(heating);
assert.equal(fields['abort-print-btn'].disabled, false, 'standalone heat remains stoppable');
// The print service has just started. Stop stays while it still reports a target.
const starting = {...idle, status: 'pre_print', native_active: false};
assert.equal(ui.motionAllowed(starting), false);
ui.updateStatus({...starting, native_stop_allowed: true});
assert.equal(fields['abort-print-btn'].disabled, false);
ui.updateStatus(starting);
assert.equal(fields['abort-print-btn'].disabled, true);
ui.updateStatus(idle);
assert.equal(fields['abort-print-btn'].disabled, true);
assert.match(ui.pages.jobs(), /id="plate-waiting"/);
assert.match(ui.pages.status(), /id="plate-waiting"/);
fields['plate-waiting'] = {hidden: true};
ui.updateStatus({...idle, plate_waiting: true});
assert.equal(fields['plate-waiting'].hidden, false);
ui.updateStatus(idle);
assert.equal(fields['plate-waiting'].hidden, true);
delete fields['plate-waiting'];
fields['connection-help'] = {};
for (const id of ['nozzle-temp', 'nozzle-target', 'pos-x', 'progress-text', 'time-left', 'filename'])
    fields[id] = {};
ui.updateStatus(running);
assert.equal(fields['progress-text'].textContent, '40%');
// The printer resource and SSE both carry percentages, even below 1%.
for (const value of [0, 0.4, 1, 1.1, 99.9, 100]) {
    ui.updateStatus({...running, progress: value});
    assert.equal(fields['progress-text'].textContent, value + '%');
    assert.equal(fields['progress-fill'].style.width, value + '%');
}
ui.updateStatus(stale);
assert.equal(fields.content.hidden, false);
assert.equal(fields['connection-help'].hidden, false);
assert.equal(fields['status-text'].textContent, 'offline');
assert.equal(fields['pos-x'].textContent, '--');
assert.equal(fields['nozzle-temp'].textContent, '--');
assert.equal(fields['nozzle-target'].textContent, '');
assert.equal(fields['progress-text'].textContent, '--');
assert.equal(fields['progress-fill'].style.width, '0%');
assert.equal(fields['filename'].textContent, '--');
assert.match(fields['time-left'].textContent, /^--:--/);
assert.equal(fields['abort-print-btn'].disabled, false, 'keep the existing Stop path');
ui.updateStatus({status: 'offline', connected: false, serviceUnavailable: true});
assert.equal(fields.content.hidden, true);
assert.equal(fields['connection-help'].hidden, false);
let helpFocused = false;
fields['connection-link'] = {focus() { helpFocused = true; }};
ui.focusPage();
assert.equal(helpFocused, true);
ui.updateStatus(idle);
assert.equal(fields.content.hidden, false);
assert.equal(fields['connection-help'].hidden, true);
assert.match(ui.pages.status(), /id="printer-fault" role="alert" hidden/);
for (const id of ['printer-fault', 'fault-key', 'fault-detail', 'fault-help']) fields[id] = {};
const fault = {...idle, status: 'error', has_error: true, diagnostics: {
    error_key: 'serial_fault', error_category: 'serial', error_detail: '<img src=x> "head"',
    error_code: 'ER207', error_advice: 'serial'
}};
context.localStorage = {getItem: () => null};
vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/i18n.js'), 'utf8'), context);
const english = require('../www/locales/en.json');
context.Deneb.i18n.strings = english;
ui.updateStatus(fault);
assert.equal(fields['printer-fault'].hidden, false);
assert.equal(fields['fault-key'].textContent, 'ER207 · serial_fault');
assert.equal(fields['fault-detail'].textContent, fault.diagnostics.error_detail);
assert.equal(fields['fault-help'].textContent, english['web.fault.serial']);
// Every advice the printer can name has its own text in every language.
const advices = new Set(Array.from(fs.readFileSync(
    path.join(__dirname, '../../common/print/controller_fault.h'), 'utf8').matchAll(/"error\.(\w+)"/g), match => match[1]));
assert.ok(advices.has('nozzle') && advices.has('other'));
for (const name of fs.readdirSync(path.join(__dirname, '../www/locales'))) {
    const strings = context.Deneb.i18n.strings = require('../www/locales/' + name);
    const seen = new Set();
    for (const advice of advices) {
        ui.updateStatus({...fault, diagnostics: {error_category: 'thermal', error_advice: advice}});
        assert.ok(strings['web.fault.' + advice], name + ' ' + advice);
        assert.equal(fields['fault-help'].textContent, strings['web.fault.' + advice]);
        assert.equal(fields['fault-key'].textContent, '');
        assert.equal(fields['fault-detail'].textContent, '');
        seen.add(fields['fault-help'].textContent);
    }
    assert.equal(seen.size, advices.size, name);
}
context.Deneb.i18n.strings = english;
// A newer printer may name advice this page has no text for.
for (const advice of ['constructor', 'new', {}, null, undefined]) {
    ui.updateStatus({...fault, diagnostics: {error_key: 'none', error_advice: advice}});
    assert.equal(fields['fault-help'].textContent, english['web.fault.other']);
    assert.equal(fields['fault-key'].textContent, '');
}
ui.updateStatus({...fault, diagnostics: {error_key: 'new_fault', error_code: null, error_advice: 'other'}});
assert.equal(fields['fault-key'].textContent, 'new_fault');
context.Deneb.i18n.strings = {};
ui.updateStatus({...fault, diagnostics: null});
assert.equal(fields['fault-help'].textContent, english['web.fault.other']);
for (const clear of [{...fault, connected: false}, {...idle, diagnostics: fault.diagnostics}, idle]) {
    ui.updateStatus(fault);
    ui.updateStatus(clear);
    assert.equal(fields['printer-fault'].hidden, true);
    assert.equal(fields['fault-detail'].textContent, '');
}
ui.updateStatus({...running, heads: [{position: {x: 0}}]});
assert.equal(fields['pos-x'].textContent, '0.0');
assert.equal(fields['progress-text'].textContent, '40%');
assert.match(ui.pages.status(), /<dl id="print-details" hidden>/);
for (const id of ['print-details', 'time-total', 'job-material']) fields[id] = {hidden: true};
const printingFile = {...running, native_active: true, job_material: '<b>PLA</b>', time_total: 3661, time_left: 9};
for (const status of ['pre_print', 'printing', 'pausing', 'paused']) {
    ui.updateStatus({...printingFile, status});
    assert.equal(fields['print-details'].hidden, false);
    assert.equal(fields['time-total'].textContent, '1:01:01');
    assert.equal(fields['time-left'].textContent, '0:00:09');
    assert.equal(fields['job-material'].textContent, '<b>PLA</b>');
}
ui.updateStatus({...running, time_left: undefined, time_total: 360000});
assert.equal(fields['time-total'].textContent, '100:00:00');
assert.equal(fields['time-left'].textContent, '--:--');
assert.equal(fields['job-material'].textContent, '--');
ui.updateStatus({...printingFile, time_total: -1, time_left: '3', job_material: {}});
assert.equal(fields['time-total'].textContent, '--:--');
assert.equal(fields['time-left'].textContent, '--:--');
assert.equal(fields['job-material'].textContent, '--');
for (const change of [{connected: false}, {native_active: false}, {status: 'idle'}, {status: 'aborting'},
    {status: 'heating'}, {status: 'error'}, {has_error: true}, {serviceUnavailable: true}]) {
    ui.updateStatus(printingFile);
    ui.updateStatus({...printingFile, ...change});
    assert.equal(fields['print-details'].hidden, true);
    assert.equal(fields['job-material'].textContent, '--');
    assert.equal(fields['time-total'].textContent, '--:--');
    assert.equal(fields['time-left'].textContent, '--:--');
}
// Live updates also work in the read-only dashboard, which omits Stop.
context.Deneb.ramPreview = true;
assert.doesNotMatch(ui.pages.status(), /abort-print-btn/);
delete fields['abort-print-btn'];
fields['nozzle-temp'] = {};
ui.updateStatus({...idle, nozzle_temp_cur: 22});
ui.updateStatus({...idle, nozzle_temp_cur: 23});
assert.equal(fields['nozzle-temp'].textContent, '23.0');
context.Deneb.ramPreview = false;
fields['bed-temp'] = {};
fields['bed-target'] = {};
fields['nozzle-target'] = {};
ui.updateStatus({...idle, nozzle_temp_cur: null});
assert.equal(fields['nozzle-temp'].textContent, '--');
assert.equal(fields['bed-temp'].textContent, '--');
const streamed = {...idle, nozzle_temp_cur: 0, nozzle_temp_set: 190, bed_temp_cur: 21, bed_temp_set: 50};
const polled = {...idle, heads: [{extruders: [{hotend: {temperature: {current: 0, target: 190}}}]}],
    bed: {temperature: {current: 21, target: 50}}};
for (const data of [streamed, polled]) {
    ui.updateStatus({...data, nozzle_temp_missing: true, has_error: true});
    assert.equal(fields['nozzle-temp'].textContent, '--');
    assert.equal(fields['nozzle-target'].textContent, '');
    assert.equal(fields['bed-temp'].textContent, '21.0');
    ui.updateStatus({...data, bed_temp_missing: true, has_error: true});
    assert.equal(fields['bed-temp'].textContent, '--');
    assert.equal(fields['bed-target'].textContent, '');
    assert.equal(fields['nozzle-temp'].textContent, '0.0');
    ui.updateStatus({...data, connected: false});
    assert.equal(fields['nozzle-temp'].textContent, '--');
    assert.equal(fields['bed-temp'].textContent, '--');
    ui.updateStatus(data);
    assert.equal(fields['nozzle-temp'].textContent, '0.0');
    assert.equal(fields['nozzle-target'].textContent, ' → 190°C');
    assert.equal(fields['bed-temp'].textContent, '21.0');
    assert.equal(fields['bed-target'].textContent, ' → 50°C');
}
assert.match(ui.pages.status(), /abort-print-btn/);
assert.match(ui.pages.status(), /id="job-warning"[^>]*hidden/);
fields['job-warning'] = {};
fields['job-warning-text'] = {};
const warned = {...idle, status: 'pre_print', native_active: true, job_warning: 'T1 on line 2'};
for (const status of [warned, {...warned, status: 'printing'}, {...warned, status: 'paused'}]) {
    ui.updateStatus(status);
    assert.equal(fields['job-warning'].hidden, false);
    assert.equal(fields['job-warning-text'].textContent, warned.job_warning);
}
for (const change of [{job_warning: undefined}, {connected: false}, {status: 'error'}, {status: 'offline'},
    {has_error: true}, {native_active: false}, {job_warning: {}}]) {
    ui.updateStatus(warned);
    ui.updateStatus({...warned, ...change});
    assert.equal(fields['job-warning'].hidden, true);
    assert.equal(fields['job-warning-text'].textContent, '');
}
// Render with the exact Web resources served by the locale endpoint.
const locales = path.join(__dirname, '../www/locales');
const catalogs = fs.readdirSync(locales).filter(name => name.endsWith('.json'));
assert.ok(catalogs.includes('en.json'));
const rules = fs.readFileSync(path.join(__dirname, '../../common/print/print_state_rules.c'), 'utf8')
    .split('*deneb_print_status_label_with_req(')[1].split('\n}\n')[0];
const states = new Set(Array.from(rules.matchAll(/return "(\w+)"/g), match => match[1]).concat('heating', 'pre_print'));
assert.ok(states.size === 9 && states.has('pausing') && states.has('aborting'));
for (const name of catalogs) {
    const strings = JSON.parse(fs.readFileSync(path.join(locales, name), 'utf8'));
    assert.ok(strings['status.heating'] && strings['web.setup.pair'] && strings['web.settings.retry'], name);
    assert.deepEqual(Object.keys(strings).sort(), Object.keys(require('../www/locales/en.json')).sort());
    if (!name.startsWith('en')) {
        assert.notEqual(strings['web.nav.settings'], 'Settings', name);
        assert.notEqual(strings['web.control.confirm_abort'], 'Are you sure you want to cancel the print?', name);
    }
    context.Deneb.i18n.strings = strings;
    ui.currentPage = 'control';
    // Every state the printer can report has a text of its own.
    const named = new Set();
    for (const status of states) {
        ui.updateStatus({...idle, status});
        assert.ok(Object.values(strings).includes(fields['status-text'].textContent), name + ' ' + status);
        named.add(fields['status-text'].textContent);
    }
    assert.equal(named.size, states.size, name);
    ui.updateStatus({...idle, plate_waiting: true, manual_action_allowed: true});
    assert.ok(jog.disabled && !heat.disabled, name);
    assert.equal(fields['motion-note'].textContent, strings['web.control.motion_plate'], name);
    ui.updateStatus({...idle, plate_waiting: true, connected: false});
    assert.equal(fields['motion-note'].textContent, strings['web.control.motion_unavailable'], name);
    ui.updateStatus({...idle, plate_waiting: false});
    assert.ok(!jog.disabled, name);
    assert.equal(fields['motion-note'].textContent, strings['web.control.motion_ready'], name);
    ui.currentPage = 'status';
    ui.updateStatus(heating);
    assert.equal(fields['status-text'].textContent, strings['status.heating'], name);
    ui.updateStatus(starting);
    assert.ok(strings['status.preparing'], name);
    assert.equal(fields['status-text'].textContent, strings['status.preparing'], name);

    ui.currentPage = 'about';
    for (const [, key] of ui.pages.about().matchAll(/data-i18n="([^"]+)"/g)) assert.ok(strings[key], key);
    const labels = ['about-identity', 'about-firmware', 'about-machine', 'about-pcb'];
    for (const id of labels) {
        assert.ok(ui.pages.about().includes('id="' + id + '"'));
        fields[id] = {};
    }
    const report = {...idle, controller_identity: 'complete', machine_type: 'E2',
        firmware: 'Apr 30 2020 12:57:04', pcb_id: 4, pcb_id_valid: true};
    function checkAbout(data, key, ...values) {
        ui.updateStatus(data);
        assert.ok(strings[key], name);
        assert.deepEqual(labels.map(id => fields[id].textContent), [strings[key], ...values], name);
    }
    checkAbout(report, 'web.about.complete', report.firmware, 'E2', '4');
    // The stock controller can report the build and board without a machine type.
    checkAbout({...report, controller_identity: 'partial', machine_type: '', pcb_id: 0},
        'web.about.partial', report.firmware, '--', '0');
    checkAbout({...report, controller_identity: 'partial', machine_type: '', pcb_id_valid: false},
        'web.about.partial', report.firmware, '--', '--');
    checkAbout({...report, controller_identity: 'unknown'}, 'web.about.unknown', '--', '--', '--');
    for (const lost of [{connected: false}, {status: 'offline'}, {serviceUnavailable: true},
        {status: 'error', diagnostics: {error_key: 'controller_unavailable'}}]) {
        checkAbout(report, 'web.about.complete', report.firmware, 'E2', '4');
        checkAbout({...report, ...lost}, 'web.status.offline', '--', '--', '--');
    }
    ui.currentPage = 'status';
}

// A live update must leave a draft step alone and keep describing the
// accepted distance without announcing unchanged selections again.
{
    const query = context.document.querySelectorAll;
    let changes = 0;
    const button = {
        'data-motion-step': '10',
        classList: {toggle() {}},
        getAttribute(name) { return this[name]; },
        setAttribute(name, value) { changes++; this[name] = value; }
    };
    context.document.querySelectorAll = selector => selector === '[data-motion-step]' ? [button] : query(selector);
    const distance = fields['motion-distance'] = {};
    const draft = fields['motion-step-input'] = {value: '51', getAttribute: () => null};
    context.document.activeElement = draft;
    context.Deneb.motion = {currentStep: () => 10};
    ui.currentPage = 'control';
    ui.updateStatus(idle);
    ui.updateStatus({...idle, manual_action_allowed: false});
    assert.equal(draft.value, '51');
    assert.equal(distance.textContent, '10');
    assert.equal(button['aria-pressed'], 'true');
    assert.equal(changes, 1);
    delete fields['motion-distance'];
    delete fields['motion-step-input'];
    delete context.document.activeElement;
    delete context.Deneb.motion;
    context.document.querySelectorAll = query;
    ui.currentPage = 'status';
}

// Only the visible current job changes on a status event. Count writes, not
// just equal output, so a renderer that rebuilds the row fails this test.
let writes = 0;
function element() {
    let text = '';
    let width;
    return {
        childNodes: [],
        get firstChild() { return this.childNodes[0]; },
        get textContent() { return text; },
        set textContent(value) { writes++; this.childNodes = []; text = value; },
        style: {
            get width() { return width; },
            set width(value) { writes++; width = value; }
        },
        appendChild(child) { writes++; this.childNodes.push(child); },
        setAttribute(name, value) { this[name] = value; },
        getAttribute(name) { return this[name]; }
    };
}
fields['jobs-current'] = element();
context.document.createElement = element;
ui.currentPage = 'jobs';
const print = {...idle, is_printing: true, status: 'printing', progress: 40,
    name: 'part', time_left: 200, time_total: 400};
ui.updateStatus(print);
const row = fields['jobs-current'].firstChild;
writes = 0;
ui.updateStatus({...print, time_left: 199});
assert.equal(writes, 0);
ui.updateStatus({...print, progress: 45.9, is_paused: true, status: 'paused'});
assert.equal(fields['jobs-current'].firstChild, row);
assert.equal(row.childNodes[1].textContent, context.Deneb.i18n.strings['web.status.paused']);
assert.equal(row.childNodes[1].className, 'jobs-item-status paused');
assert.match(row.firstChild.childNodes[1].textContent, /^3m \/ 6m · 45% · /);
assert.equal(row.firstChild.childNodes[2].firstChild.style.width, '45.9%');
assert.equal(row.role, undefined);
// Pausing and stopping only show in the live status. The badge follows it,
// for a live update as well as for a list that still says "printing".
for (const status of ['pausing', 'aborting', 'printing']) {
    const words = context.Deneb.i18n.strings['web.status.' + status];
    ui.updateStatus({...print, status});
    assert.equal(row.childNodes[1].textContent, words);
    ui.updateJobsPage({current: {name: 'part', state: 'printing', progress: 40, time_total: 400}});
    assert.equal(fields['jobs-current'].firstChild.childNodes[1].textContent, words);
}
ui.updateStatus({...print, progress: 0.4});
assert.equal(row.firstChild.childNodes[2].firstChild.style.width, '0.4%');
ui.updateStatus({...print, progress: 1});
assert.equal(row.firstChild.childNodes[2].firstChild.style.width, '1%');
ui.updateStatus(stale);
ui.updateJobsPage({current: print});
assert.equal(fields['jobs-current'].firstChild.getAttribute('data-i18n'), 'web.error.offline');
ui.updateStatus(idle);
ui.updateJobsPage({current: print});
assert.equal(fields['jobs-current'].firstChild.className, 'jobs-empty');
assert.equal(fields['jobs-current'].firstChild.getAttribute('data-i18n'), 'web.jobs.no_current');
writes = 0;
ui.updateStatus(idle);
assert.equal(writes, 0);
// A disconnected printer or a refreshed list retires both choices.
fields['jobs-pending'] = element();
context.window.location = {protocol: 'https:'};
const priorNetwork = context.Deneb.network;
context.Deneb.network = {canPrint: () => ui.lastStatus.connected};
const conflict = {name: 'review.gcode', status: 'wait_user_action',
    configuration_changes_required: [
        {type_of_change: 'material_change', origin_name: '<PLA>', target_name: 'PETG'},
        {type_of_change: 'print_core_change', origin_name: '0.4 mm', target_name: '0.8 mm'}
    ]};
ui.updateJobsPage({pending: [conflict], conflict_id: 'a'.repeat(64)});
const [waitingList, description, choices] = fields['jobs-pending'].childNodes;
// The heading says that the job waits, so its row repeats no state.
assert.equal(waitingList.role, 'list');
assert.deepEqual(waitingList.childNodes.map(item => [item.role, item.childNodes[1].textContent]), [['listitem', '']]);
assert.match(description.textContent, /<PLA> → PETG\n.*0.4 mm → 0.8 mm/);
assert.ok(choices.childNodes.every(button => !button.disabled));
ui.updateStatus({connected: false, status: 'offline'});
assert.ok(choices.childNodes.every(button => button.disabled));
ui.updateStatus(idle);
ui.updateJobsPage({pending: []});
for (const button of choices.childNodes) button.onclick();
// Continue answers for a selected material that nobody has confirmed as loaded.
const loadedHint = context.Deneb.i18n.t('web.jobs.check_loaded');
assert.ok(loadedHint !== 'web.jobs.check_loaded' && !description.textContent.includes(loadedHint));
ui.updateJobsPage({pending: [{...conflict, configuration_changes_required: [
    {type_of_change: 'material_change', origin_id: '', origin_name: 'Unknown', target_name: 'PLA'}
]}], conflict_id: 'b'.repeat(64)});
assert.ok(fields['jobs-pending'].childNodes[1].textContent.endsWith('Unknown → PLA\n' + loadedHint));
ui.updateJobsPage({pending: []});
context.Deneb.network = priorNetwork;
delete fields['jobs-pending'];

async function conflictRefresh() {
    const list = element();
    const client = {
        window: {AbortController, location: {protocol: 'https:'}}, confirm: () => true,
        setTimeout, clearTimeout,
        document: {addEventListener() {}, createElement: element,
            getElementById: id => id === 'jobs-pending' ? list : null},
        Deneb: {network: {canPrint: () => true, loadUpload() {}}, i18n: {t: key => key}}
    };
    vm.createContext(client);
    for (const file of ['ui', 'app'])
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + file + '.js'), 'utf8'), client);
    const app = client.Deneb;
    const data = {pending: [conflict], history: [], conflict_id: 'a'.repeat(64)};
    const buttons = () => list.childNodes[2].childNodes;
    const message = () => list.childNodes[3].textContent;
    let fail, refresh, sent = 0;
    app.api = {
        get: () => new Promise(resolve => { refresh = resolve; }),
        put: () => new Promise((resolve, reject) => { sent++; fail = reject; })
    };
    app.ui.updateJobsPage(data);
    const decision = buttons()[1].onclick();
    app.loadJobs();
    refresh(data);
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(buttons().every(button => button.disabled));
    assert.equal(message(), 'web.files.busy');
    buttons()[0].onclick();
    assert.equal(sent, 1);
    app.loadJobs();
    fail(Error('lost reply'));
    await decision;
    assert.equal(message(), 'web.files.check');
    refresh(data);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(message(), 'web.files.check');
    assert.ok(buttons().every(button => button.disabled));
    app.loadJobs();
    refresh(data);
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(buttons().every(button => !button.disabled));
    const cancel = buttons()[0].onclick();
    app.ui.updateJobsPage({...data, conflict_id: 'b'.repeat(64)});
    fail(Error('old reply'));
    await cancel;
    assert.equal(message(), '');
    assert.ok(buttons().every(button => !button.disabled));
}
conflictRefresh().catch(error => { console.error(error); process.exitCode = 1; });

async function jobsReadFailure() {
    const pending = element(), history = element();
    const reads = [];
    const settle = () => new Promise(resolve => setImmediate(resolve));
    let expire;
    const client = {
        window: {AbortController, location: {hash: '#/jobs'}},
        localStorage: {getItem: () => null},
        document: {addEventListener() {}, createElement: element,
            getElementById: id => id === 'jobs-pending' ? pending : id === 'jobs-history' ? history : null},
        setTimeout(fn, ms) { assert.equal(ms, 10000); expire = fn; return fn; },
        clearTimeout(fn) { assert.equal(fn, expire); expire = null; },
        fetch(url, {method, signal}) {
            assert.equal(url, '/api/v1/deneb/print_jobs');
            assert.equal(method, 'GET');
            return new Promise((resolve, reject) => {
                reads.push(json => resolve({ok: true, json}));
                signal.addEventListener('abort', () => reject(Error('aborted')));
            });
        },
        Deneb: {i18n: {t: key => key}}
    };
    vm.createContext(client);
    for (const file of ['api', 'ui', 'app'])
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + file + '.js'), 'utf8'), client);
    const app = client.Deneb;
    app.ui.currentPage = 'jobs';
    app.loadJobs();
    app.loadJobs();
    app.loadJobs();
    assert.equal(reads.length, 1);
    assert.equal(typeof expire, 'function', 'a stalled Jobs read must have a deadline');
    expire();
    await settle();
    assert.equal(reads.length, 2, 'only one queued refresh after a stalled read');
    reads[1](async () => { throw Error('truncated body'); });
    await settle();
    for (const list of [pending, history])
        assert.equal(list.firstChild.getAttribute('data-i18n'), 'web.jobs.refresh_needed');
    app.loadJobs();
    for (const list of [pending, history]) {
        assert.equal(list.firstChild.getAttribute('data-i18n'), 'web.files.busy');
        assert.equal(list.firstChild.textContent, 'web.files.busy');
    }
    reads[2](async () => ({pending: [], history: []}));
    await settle();
    assert.equal(history.firstChild.getAttribute('data-i18n'), 'web.jobs.no_history');
    assert.equal(expire, null);
}
jobsReadFailure().catch(error => { console.error(error); process.exitCode = 1; });

fields['jobs-history'] = element();
ui.updateJobsPage({history: [], history_blocked: true});
assert.match(fields['jobs-history'].firstChild.textContent, /microSD/);
ui.updateJobsPage({history: [], history_blocked: false});
assert.doesNotMatch(fields['jobs-history'].firstChild.textContent, /microSD/);
ui.updateJobsPage({history: [], history_unavailable: true, history_pending: 2});
assert.equal(fields['jobs-history'].childNodes.length, 2);
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_unavailable');
assert.equal(fields['jobs-history'].childNodes[1].getAttribute('data-i18n'), 'web.jobs.history_pending');
ui.updateJobsPage({history: [], history_pending: 16, history_overflow_dropped: 1});
assert.equal(fields['jobs-history'].childNodes.length, 2);
assert.equal(fields['jobs-history'].childNodes[1].getAttribute('data-i18n'), 'web.jobs.history_dropped');
ui.updateJobsPage({history: [], history_pending: 0, history_overflow_dropped: 1});
assert.equal(fields['jobs-history'].childNodes.length, 1);
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_dropped');
ui.updateJobsPage({history: [], history_unconfirmed: true});
assert.equal(fields['jobs-history'].childNodes.length, 1);
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_unconfirmed');
ui.updateJobsPage({history: [{name: 'saved.gcode'}], history_unconfirmed: true});
assert.equal(fields['jobs-history'].childNodes.length, 2);
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_unconfirmed');

ui.updateJobsPage({history: [], history_blocked: true, history_unavailable: true,
    history_approval_dropped: 1, history_overflow_dropped: 2, history_pending: 1, history_unconfirmed: true});
assert.deepEqual(fields['jobs-history'].childNodes.map(node => node.getAttribute('data-i18n')), [
    'web.jobs.history_blocked', 'web.jobs.history_unavailable', 'web.jobs.history_unconfirmed',
    'web.jobs.history_pending', 'web.jobs.history_dropped', 'web.jobs.history_approval_dropped'
]);
ui.updateJobsPage({history: [], history_approval_dropped: 1});
assert.equal(fields['jobs-history'].childNodes.length, 1);
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_approval_dropped');
ui.updateJobsPage({history: [], history_approval_dropped: 0});
assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.no_history');

// Each saved result shows in the browser language with its local end time,
// newest first. A date from an unset clock and an unknown result stay as saved.
{
    const {strings, lang} = context.Deneb.i18n;
    context.Deneb.i18n.strings = require('../www/locales/de.json');
    context.Deneb.i18n.lang = 'de';
    const ended = '2026-12-14T10:05:00Z';
    const job = {time_elapsed: 60, time_total: 120, progress: 100, source: 'web'};
    ui.updateJobsPage({history: [
        {...job, name: 'done.gcode', state: 'completed', finished_at: ended},
        {...job, name: 'stopped.gcode', state: 'stopped', finished_at: ended},
        {...job, name: 'error.gcode', state: 'error', finished_at: ''},
        {...job, name: 'cut.gcode', state: 'interrupted', finished_at: '1970-01-01T00:00:10Z'},
        {...job, name: 'cold plate.gcode', state: 'bed_timeout', finished_at: ''},
        {...job, name: 'cold nozzle.gcode', state: 'nozzle_timeout', finished_at: ''},
        {...job, name: 'pulled drive.gcode', state: 'job_unreadable', finished_at: ''},
        {...job, name: 'later.gcode', state: 'queued', finished_at: 'tomorrow'}
    ]});
    const list = fields['jobs-history'].firstChild;
    const rows = list.childNodes;
    assert.ok(list.role === 'list' && rows.every(row => row.role === 'listitem'));
    const result = row => row.childNodes[1].textContent;
    const meta = row => row.firstChild.childNodes[1].textContent;
    assert.deepEqual(rows.map(row => row.firstChild.firstChild.textContent),
        ['later.gcode', 'pulled drive.gcode', 'cold nozzle.gcode', 'cold plate.gcode', 'cut.gcode', 'error.gcode', 'stopped.gcode', 'done.gcode']);
    assert.deepEqual(rows.map(result), ['queued', 'Gestoppt: Datei nicht lesbar', 'Gestoppt: D\u00fcse zu kalt',
        'Gestoppt: Druckbett zu kalt', 'Unterbrochen', 'Fehler', 'Gestoppt', 'Abgeschlossen']);
    assert.deepEqual(rows.map(row => row.childNodes[1].className), ['jobs-item-status',
        'jobs-item-status', 'jobs-item-status', 'jobs-item-status',
        'jobs-item-status interrupted', 'jobs-item-status error', 'jobs-item-status',
        'jobs-item-status completed']);
    const local = new Date(ended).toLocaleString('de', {dateStyle: 'short', timeStyle: 'short'});
    assert.equal(meta(rows[7]), local + ' \u00b7 1m / 2m \u00b7 100% \u00b7 web');
    for (const row of rows.slice(0, 6)) assert.equal(meta(row), '1m / 2m \u00b7 100% \u00b7 web');
    // A language tag the browser rejects still shows the time.
    context.Deneb.i18n.lang = 'not a tag';
    ui.updateJobsPage({history: [{...job, name: 'done.gcode', state: 'completed', finished_at: ended}]});
    assert.equal(meta(fields['jobs-history'].firstChild.firstChild),
        new Date(ended).toLocaleString(undefined, {dateStyle: 'short', timeStyle: 'short'}) +
        ' \u00b7 1m / 2m \u00b7 100% \u00b7 web');
    // The source as a reader knows it, never the internal name.
    for (const [source, shown] of [['WEB_API', 'LAN'], ['SD', 'microSD'], ['USB', 'USB'], ['Cura', 'Cura'], [undefined, '']]) {
        ui.updateJobsPage({history: [{...job, source}]});
        const [text] = fields['jobs-history'].firstChild.childNodes;
        assert.equal(meta(text), '1m / 2m \u00b7 100% \u00b7 ' + shown);
        assert.equal(text.firstChild.firstChild.textContent, 'Unbekannt');
    }
    Object.assign(context.Deneb.i18n, {strings, lang});
}

function checkCancelFocus() {
    const header = {offsetHeight: 138};
    const notice = {offsetHeight: 0};
    const style = {};
    const listeners = {};
    let resize;
    const document = {
        body: {hasAttribute: () => false},
        documentElement: {style},
        querySelector: selector => selector === 'header' ? header : null,
        getElementById: id => id === 'error-notice' ? notice : null,
        addEventListener(type, listener, first) { listeners[(first ? 'first ' : '') + type] = listener; }
    };
    const dashboard = {
        document, location: {hash: '#/control'}, addEventListener() {},
        CSS: {supports: selector => selector === 'selector(:focus-visible)'},
        ResizeObserver: class {
            constructor(callback) { this.callback = callback; }
            observe(target) { assert.ok(target === header || target === notice); resize = this.callback; }
        },
        Deneb: {
            api: {get: async () => ({setup_complete: true}), connectSSE() {}, onStatus() {}, pollStatus() {}},
            i18n: {load() {}}, ui
        }
    };
    dashboard.window = dashboard;
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/app.js'), 'utf8'), dashboard);
    listeners.DOMContentLoaded();
    assert.equal(fields['cancel-notice'].hidden, false);
    assert.equal(fields['cancel-dismiss'].hidden, false);
    assert.equal(fields['pause-print-btn'].disabled, false);

    // Tab from Dismiss to Pause with the timeout notice still expanded.
    document.activeElement = {...fields['cancel-dismiss'], matches: () => false};
    resize();
    const scrolls = [];
    document.activeElement = {
        ...fields['pause-print-btn'],
        matches: selector => selector.includes('main :focus-visible'),
        scrollIntoView({block, inline}) {
            scrolls.push([style.scrollPaddingTop, style.scrollPaddingBottom, block, inline]);
        }
    };
    listeners.focusin();
    assert.deepEqual(scrolls, [['143px', '5px', 'nearest', 'nearest']]);
    header.offsetHeight = 118; // Rotate while Pause still has focus.
    resize();
    assert.deepEqual(scrolls[1], ['123px', '5px', 'nearest', 'nearest']);
    notice.offsetHeight = 40; // An error at the bottom of the window.
    resize();
    assert.deepEqual(scrolls[2], ['123px', '45px', 'nearest', 'nearest']);

    // Using a button or link removes the error before it, but not its own.
    const message = fields['error-text'] = element();
    const panel = fields['error-notice'] = {hidden: true, style: {}};
    message.removeAttribute = () => {};
    const press = (selector, action) => {
        const target = {closest: wanted => wanted.split(', ').includes(selector) ? {id: 'fixture'} : null};
        listeners['first click']({target});
        if (action) action();
        listeners.click({target});
        return panel.style.visibility ? null : message.textContent;
    };
    ui.showError('A');
    assert.equal(press('input'), 'A');
    assert.equal(press('button', () => ui.showError('B')), 'B');
    // Its space stays until the page changes. An error of that moment stays too.
    assert.equal(press('a'), null);
    assert.equal(panel.hidden, false);
    ui.showPage('control');
    assert.equal(panel.hidden, true);
    ui.showError('C');
    ui.showPage('control');
    assert.ok(!panel.hidden && !panel.style.visibility);
    ui.error = null;
    delete fields['error-text'];
    delete fields['error-notice'];
}

// An outline of 3:1 shows where a field or switch is, and that Dismiss has
// the focus (WCAG 1.4.11).
{
    const css = fs.readFileSync(path.join(__dirname, '../www/css/style.css'), 'utf8');
    const light = hex => [1, 3, 5].map(at => parseInt(hex.slice(at, at + 2), 16) / 255)
        .map(part => part <= .04045 ? part / 12.92 : ((part + .055) / 1.055) ** 2.4)
        .reduce((sum, part, at) => sum + part * [.2126, .7152, .0722][at], 0);
    const themes = [...css.matchAll(/:root \{([^}]*--bg[^}]*)\}/g)].map(([, body]) =>
        Object.fromEntries([...body.matchAll(/--(\w+): (#\w+)/g)].map(([, name, color]) =>
            [name, color.length === 4 ? color.replace(/\w/g, '$&$&') : color])));
    assert.equal(themes.length, 2);
    for (const theme of themes) {
        for (const [line, around] of [['field', 'card'], ['field', 'bg'], ['field', 'well'], ['card', 'error']]) {
            const [dark, bright] = [light(theme[line]), light(theme[around])].sort((a, b) => a - b);
            assert.ok((bright + .05) / (dark + .05) >= 3, theme[line] + ' on ' + theme[around]);
        }
    }
    assert.match(css, /\.input, \.toggle button \{ border-color: var\(--field\); \}/);
    assert.match(css, /#error-dismiss \{[^}]* outline-color: var\(--card\); \}/);
}

async function checkRecovery(app) {
    context.window.AbortController = AbortController;
    context.setTimeout = setTimeout;
    context.clearTimeout = clearTimeout;
    context.window.Promise = Promise;
    const commands = [];
    const record = async (path, body) => { commands.push([path, body]); };
    app.api = {
        put: record, request: async (method, path, body) => {
            await record(path, body);
            return {message: 'OK'};
        },
        pollStatus() {}, jog: async (axis, step) => { await record(axis, step); return {message: 'OK'}; }
    };
    fields['nozzle-slider'] = {value: '200'};
    fields['bed-slider'] = {value: '50'};
    fields['bed-val'] = {value: '50'};
    fields['nozzle-val'] = {value: '200'};
    fields['nozzle-result'] = {};
    fields['bed-result'] = {};
    const cancelledResult = fields['cancel-result'] = element();
    fields['cancel-notice'] = {hidden: true};
    fields['cancel-dismiss'] = {};
    fields['abort-print-btn'] = {};
    context.confirm = () => true;
    ui.currentPage = 'control';
    ui.updateStatus({...idle, plate_waiting: true});
    app.jog('X', 1);
    assert.deepEqual(commands, [], 'dispatch must recheck removal even if a button was enabled');
    ui.updateStatus(stale);
    app.setNozzle();
    app.setBed();
    app.cmd('pause');
    app.cmd('resume');
    app.jog('X', 1);
    assert.deepEqual(commands, []);
    context.confirm = () => false;
    app.cmdAbort();
    assert.deepEqual(commands, []);
    context.confirm = () => true;
    await app.cmdAbort();
    assert.equal(cancelledResult.textContent, app.i18n.t('web.control.cancel_accepted'));
    await app.cmdCooldown();
    assert.deepEqual(commands.map(([, body]) => body.temperature ?? body), ['abort', 0, 0]);

    const feedback = fields['print-command-result'] = {};
    ui.updateStatus(running);
    const sent = commands.length;
    // A print that still prepares, and a print service that has just started.
    for (const frame of [{...running, pause_unavailable: true}, {...starting, native_stop_allowed: true}]) {
        ui.updateStatus(frame);
        assert.ok(fields['pause-print-btn'].disabled && !fields['abort-print-btn'].disabled);
        await app.cmd('pause');
        assert.equal(commands.length, sent, 'neither can be paused');
    }
    ui.updateStatus(running);
    assert.ok(!fields['pause-print-btn'].disabled);
    const pausing = app.cmd('pause');
    assert.ok(fields['pause-print-btn'].disabled);
    app.cmd('pause');
    app.cmd('resume');
    await pausing;
    assert.equal(feedback.textContent, '');
    const held = {...running, status: 'paused', is_paused: true, nozzle_temp_set: 0};
    ui.updateStatus({...held, resume_needs_stop: true});
    assert.equal(feedback.textContent, app.i18n.t('web.control.resume_blocked'));
    assert.ok(fields['resume-print-btn'].disabled && !fields['abort-print-btn'].disabled);
    const before = commands.length;
    await app.cmd('resume');
    assert.equal(commands.length, before);
    /* Once Cancel is accepted, Control keeps the reason but leaves the next
     * step to the Cancel result until live status shows another print run. */
    const blocked = {...held, resume_needs_stop: true, job_run: '6'};
    const reason = app.i18n.t('web.control.resume_blocked_reason');
    const ok = app.api.request;
    for (const [reply, shown] of [[{message: 'OK'}, reason], [{accepted: true, queue_cleared: false}, reason],
        [{}, app.i18n.t('web.control.resume_blocked')]]) {
        ui.updateStatus(blocked);
        assert.equal(feedback.textContent, app.i18n.t('web.control.resume_blocked'));
        const aborts = [];
        app.api.request = async (method, path, action) => { aborts.push(action); return reply; };
        await app.cmdAbort();
        assert.deepEqual(aborts, ['abort']);
        assert.equal(feedback.textContent, shown, JSON.stringify(reply));
        assert.ok(fields['resume-print-btn'].disabled && !fields['abort-print-btn'].disabled);
        ui.updateStatus(blocked);
        assert.equal(feedback.textContent, shown, 'the same run before it stops');
        ui.updateStatus({...blocked, job_run: '9'});
        assert.equal(feedback.textContent, app.i18n.t('web.control.resume_blocked'), 'another run');
        assert.deepEqual(aborts, ['abort']);
    }
    /* Pause can still be waiting when the paused snapshot arrives and Cancel
     * is accepted. Control shows the reason at once and the late Pause reply
     * must not bring the Cancel prompt back. A later unconfirmed Cancel or
     * live status for another run ends that acceptance, as it does when
     * nothing is waiting. */
    const prompt = app.i18n.t('web.control.resume_blocked');
    for (const [replies, frame, shown] of [[[{accepted: true, queue_cleared: false}], blocked, reason],
        [[{accepted: true, queue_cleared: false}, {}], blocked, prompt],
        [[{accepted: true, queue_cleared: false}], {...blocked, job_run: '9'}, prompt]]) {
        let settle;
        app.api.request = () => new Promise(resolve => { settle = resolve; });
        ui.updateStatus({...running, job_run: '6'});
        const late = app.cmd('pause');
        ui.updateStatus(blocked);
        const aborts = [];
        for (const reply of replies) {
            app.api.request = async (method, path, action) => { aborts.push(action); return reply; };
            await app.cmdAbort();
        }
        ui.updateStatus(frame);
        const label = JSON.stringify([replies, frame.job_run]);
        assert.equal(feedback.textContent, shown, 'before the Pause reply ' + label);
        assert.equal(app.printCommand.pending, true, 'Pause and Resume stay blocked until Pause settles');
        settle({message: 'OK'});
        await late;
        assert.equal(feedback.textContent, shown, 'after the Pause reply ' + label);
        assert.ok(fields['resume-print-btn'].disabled && !fields['abort-print-btn'].disabled);
        ui.updateStatus(frame);
        assert.equal(feedback.textContent, shown);
        assert.equal(aborts.length, replies.length);
        ui.updateStatus({...blocked, job_run: '9'});
        assert.equal(feedback.textContent, prompt);
    }
    app.api.request = ok;
    ui.updateStatus({...held, connected: false, resume_needs_stop: true});
    assert.equal(feedback.textContent, '');
    ui.updateStatus(held);
    assert.equal(feedback.textContent, '');
    assert.ok(!fields['resume-print-btn'].disabled);
    await app.cmd('resume');
    const send = app.api.request;
    const paused = {...running, status: 'paused', is_paused: true};
    for (const refuse of [async () => { throw Error('503'); }, async () => ({})]) {
        app.api.request = refuse;
        await app.cmd('resume');
        ui.updateStatus(paused);
        assert.equal(feedback.textContent, app.i18n.t('web.control.resume_unknown'));
        assert.ok(!fields['resume-print-btn'].disabled);
    }
    ui.updateStatus(running);
    assert.equal(feedback.textContent, '');
    /* An unconfirmed Resume belongs to its paused print run. Live status seen
     * on another page ends it; offline snapshots do not. */
    const run = {...paused, job_run: '7'};
    const away = async (...frames) => {
        ui.updateStatus(run);
        await app.cmd('resume');
        ui.currentPage = 'settings';
        for (const frame of frames) app.liveStatus(frame);
        ui.currentPage = 'control';
        ui.updateStatus(ui.lastStatus);
        return feedback.textContent;
    };
    assert.equal(await away(stale, run), app.i18n.t('web.control.resume_unknown'), 'reconnect to the same run');
    assert.equal(await away(idle, run), '', 'a live change seen on another page ends it');
    assert.equal(await away(stale, {...run, filename: 'next.gcode'}), '', 'a different file is a different print');
    assert.equal(await away(stale, {...run, job_run: '8'}), '', 'a reprint of the same file is a different run');
    const unnamed = {...run};
    delete unnamed.job_run;
    assert.equal(await away(stale, unnamed), app.i18n.t('web.control.resume_unknown'),
        'a frame too full for the run ID proves nothing');
    ui.updateStatus(running);
    let expire;
    context.setTimeout = (fn, ms) => { assert.equal(ms, 10000); expire = fn; return 42; };
    context.clearTimeout = id => assert.equal(id, 42);
    app.api.request = (method, path, action, signal) => new Promise((resolve, reject) => {
        signal.addEventListener('abort', () => reject(Error('deadline')));
    });
    const stalled = app.cmd('pause');
    expire();
    await stalled;
    assert.equal(feedback.textContent, app.i18n.t('web.control.pause_unknown'));
    const superseded = app.cmd('pause');
    const expirePause = expire;
    let cancelled = false;
    app.api.request = async (method, path, action) => {
        cancelled = action === 'abort';
        return {message: 'OK'};
    };
    await app.cmdAbort();
    assert.ok(cancelled);
    assert.ok(fields['pause-print-btn'].disabled);
    assert.equal(feedback.textContent, '');
    expirePause();
    await superseded;
    assert.equal(feedback.textContent, '');
    const stops = [];
    app.api.request = (method, path, action, signal) => new Promise((resolve, reject) => {
        stops.push({method, path, action, signal});
        signal.addEventListener('abort', () => reject(Error('deadline')));
    });
    const aborting = app.cmdAbort();
    assert.ok(fields['abort-print-btn'].disabled && fields['pause-print-btn'].disabled);
    ui.currentPage = 'status';
    ui.updateStatus(running);
    assert.ok(fields['abort-print-btn'].disabled);
    app.cmdAbort();
    expire();
    await aborting;
    assert.equal(stops.length, 1);
    assert.equal(stops[0].method, 'PUT');
    assert.equal(stops[0].path, '/print_job/state');
    assert.equal(stops[0].action, 'abort');
    assert.equal(stops[0].signal.aborted, true);
    assert.equal(fields['abort-print-btn'].disabled, false);
    assert.equal(fields['cancel-dismiss'].hidden, false);
    assert.equal(cancelledResult.textContent, app.i18n.t('web.control.cancel_unknown'));
    checkCancelFocus();
    ui.currentPage = 'status';
    for (const [response, key] of [
        [{}, 'cancel_unknown'], [{message: 'invalid'}, 'cancel_unknown'],
        [{accepted: true, queue_cleared: false}, 'cancel_queue']
    ]) {
        app.api.request = async () => response;
        await app.cmdAbort();
        assert.equal(cancelledResult.textContent, app.i18n.t('web.control.' + key));
    }
    // A print service that has just started accepts Cancel and goes on cooling.
    // Neither its status nor the deadline of the request may cast doubt on that.
    app.api.request = async () => ({message: 'OK'});
    await app.cmdAbort();
    expire();
    ui.updateStatus({...starting, native_stop_allowed: true});
    assert.equal(cancelledResult.textContent, app.i18n.t('web.control.cancel_accepted'));
    assert.equal(fields['abort-print-btn'].disabled, false);
    ui.currentPage = 'control';
    context.setTimeout = setTimeout;
    context.clearTimeout = clearTimeout;
    app.api.request = send;
    ui.updateStatus(idle);
    await app.setNozzle();
    await app.setBed();
    app.jog('X', 1);
    assert.deepEqual(commands.slice(3).map(([, body]) => body.temperature ?? body), ['pause', 'resume', 200, 50, 10]);

    for (const bad of ['', '-1', '111', '2.5', '1e2']) {
        fields['bed-val'].value = bad;
        await app.setBed();
        assert.equal(commands.length, 8);
    }

    // Pressing a jog button leaves the step field first. A refused step must
    // refuse the jog too, not move by the step from before.
    const stepField = Object.assign(fields['motion-step-input'] = element(), {value: '10'});
    const described = fields['motion-distance'] = element();
    const alerts = fields['error-text'] = {
        said: [],
        get textContent() { return this.said.at(-1) ?? ''; },
        set textContent(text) { this.said.push(text); },
        removeAttribute() {}
    };
    const shown = fields['error-notice'] = {hidden: true, style: {}};
    const limits = app.i18n.t('web.control.step_invalid');
    const press = () => { ui.newError = false; app.jog('X', 1); };
    for (const bad of ['', '0', '51', '2.5', 'abc']) {
        stepField.value = bad;
        shown.hidden = true;
        alerts.said = [];
        app.motion.setStepFromInput();
        ui.updateStatus(idle);
        assert.ok(!shown.hidden && !shown.style.visibility);
        press();
        assert.equal(commands.length, 8, 'moved with the step ' + JSON.stringify(bad));
        assert.equal(stepField.value, bad);
        // The field and the buttons say why, and one press says it once.
        assert.equal(stepField['aria-invalid'], 'true');
        assert.equal(described.textContent, limits);
        assert.deepEqual(alerts.said, [limits]);
        assert.equal(ui.newError, true, 'the press keeps the message');
        // The next press says it again, and so does one after Dismiss.
        press();
        assert.deepEqual(alerts.said, [limits, limits]);
        app.motion.setStepFromInput();
        ui.newError = false;
        ui.clearError({id: 'fixture'});
        assert.equal(shown.style.visibility, 'hidden');
        alerts.said = [];
        press();
        assert.deepEqual(alerts.said, [limits]);
        // An error in between replaces the reason, so the press gives it again.
        app.motion.setStepFromInput();
        ui.showError('Fixture');
        press();
        assert.deepEqual(alerts.said, [limits, limits, 'Fixture', limits]);
        // Going back to the field keeps the reason.
        context.document.activeElement = stepField;
        ui.updateStatus(idle);
        assert.equal(described.textContent, limits);
        delete context.document.activeElement;
    }
    // Two failures of anything else are said twice, also with the same words.
    alerts.said = [];
    ui.showError('Fixture');
    ui.showError('Fixture');
    assert.deepEqual(alerts.said, ['Fixture', 'Fixture']);
    // A preset or a valid entry replaces it.
    app.setMotionStep(1);
    assert.equal(stepField.value, '1');
    assert.equal(stepField['aria-invalid'], 'false');
    assert.equal(described.textContent, '1');
    app.jog('X', 1);
    stepField.value = '07';
    app.motion.setStepFromInput();
    assert.equal(stepField.value, '7');
    app.jog('X', -1);
    assert.deepEqual(commands.splice(8), [['X', 1], ['X', -7]]);
    await new Promise(setImmediate);
    app.setMotionStep(10);
    delete fields['error-text'];
    delete fields['error-notice'];
    delete fields['motion-distance'];
    delete fields['motion-step-input'];

    // Say what the print service made of a move, until the next one.
    assert.match(ui.pages.control(), /<div id="motion-result" role="status"><\/div>/);
    const moved = fields['motion-result'] = element();
    const jog = app.api.jog;
    for (const [move, reply, shown] of [
        [() => app.jog('Z', 1), {homes_first: true, shortened: true}, 'Z: ' + app.i18n.t('web.control.motion_homes_end')],
        [() => app.jog('Y', 1), {homes_first: true, shortened: false}, 'Y: ' + app.i18n.t('web.control.motion_homes')],
        [() => app.jog('X', 1), {homes_first: false, shortened: true}, 'X: ' + app.i18n.t('web.control.motion_end')],
        [() => app.bedDown(), {homes_first: false, shortened: true}, 'Z: ' + app.i18n.t('web.control.motion_end')],
        [() => app.jog('Y', 1), {homes_first: false, shortened: false}, '']
    ]) {
        app.api.jog = app.api.bedDown = async () => reply;
        move();
        await new Promise(setImmediate);
        ui.updateStatus(idle);
        assert.equal(moved.textContent, shown);
    }
    app.api.jog = jog;
    fields['bed-val'].value = '62';
    let finishHeat;
    const heating = new Promise(resolve => { finishHeat = resolve; });
    app.api.put = async (route, body) => {
        if (body.temperature === 62) return heating;
        if (route.includes('bed')) return {message: 'OK'};
        throw new Error('lost');
    };
    const pendingHeat = app.setBed();
    await app.cmdCooldown();
    const off = fields['bed-result'].textContent;
    assert.match(off, /0 °C/);
    assert.equal(fields['nozzle-result'].textContent, '0 °C · ' + app.i18n.t('web.heat.unknown'));
    finishHeat({message: 'OK'});
    await pendingHeat;
    assert.equal(fields['bed-result'].textContent, off);

    // Readings describe the controls without renaming them on every live event.
    const control = ui.pages.control();
    const input = id => control.match(new RegExp('<input [^>]*id="' + id + '"[^>]*>'))[0];
    for (const sensor of ['nozzle', 'bed']) {
        assert.ok(control.includes('<strong id="' + sensor + '-reading"><span id="' + sensor + '-temp">'));
        for (const kind of ['slider', 'val']) {
            const field = input(sensor + '-' + kind);
            assert.ok(field.includes('aria-labelledby="' + sensor + '-label"'));
            assert.ok(field.includes('aria-describedby="' + sensor + '-reading"'));
        }
    }
    assert.match(control, /<h2 [^>]*id="light-title"/);
    const light = input('light-slider');
    assert.match(light, /aria-labelledby="light-label"/);
    assert.match(light, /aria-describedby="light-target-label light-target"/);
    assert.match(light, /aria-valuetext="50%"/);
    const lamp = fields['light-card'] = {};
    const slider = fields['light-slider'] = Object.assign(element(), {dataset: {}, value: '50'});
    const lightSet = fields['light-set'] = {};
    const lightOff = fields['light-off'] = {};
    const value = fields['light-value'] = {};
    const target = fields['light-target'] = {};
    const result = fields['light-result'] = {};
    const level = {...idle, frame_light_pct: 25};
    const writes = [];
    let settle;
    app.api.put = (path, body) => new Promise((resolve, reject) => {
        writes.push([path, body]);
        settle = error => error ? reject(error) : resolve({});
    });
    for (const bad of [idle, {...idle, frame_light_pct: 101}, {...idle, frame_light_pct: null}]) {
        ui.updateStatus(bad);
        assert.ok(lamp.hidden);
        app.setLight(false);
    }
    ui.updateStatus({...idle, frame_light_pct: -1});
    assert.ok(!lamp.hidden && !slider.disabled);
    assert.equal(target.textContent, '—');
    ui.updateStatus(level);
    assert.equal(target.textContent, '25%');
    assert.equal(slider.value, '25');
    assert.equal(slider.getAttribute('aria-valuetext'), '25%');
    slider.value = '70';
    const oninput = light.match(/oninput="([^"]+)"/)[1];
    vm.runInContext('(function(){' + oninput + '})', context).call(slider);
    assert.equal(slider.getAttribute('aria-valuetext'), '70%');
    assert.equal(value.textContent, '70%');
    assert.deepEqual(writes, []);
    for (const [status, expected] of [
        [{...level, has_error: true}, '25%'],
        [{...level, status: 'error', frame_light_pct: 0}, '0%'],
        [{...fault, frame_light_pct: -1}, '—'],
        [{...level, connected: false}, '—'],
        [{...level, status: 'offline'}, '—'],
        [{...level, serviceUnavailable: true}, '—']
    ]) {
        ui.updateStatus(status);
        assert.equal(lamp.hidden, false);
        assert.equal(target.textContent, expected);
        assert.ok(slider.disabled && lightSet.disabled && lightOff.disabled);
        app.setLight(false);
        app.setLight(true);
        assert.deepEqual(writes, []);
    }
    ui.updateStatus({...running, frame_light_pct: 40});
    assert.ok(!slider.disabled && !lightSet.disabled && !lightOff.disabled);
    assert.equal(target.textContent, '40%');
    assert.equal(slider.value, '70');
    assert.equal(slider.getAttribute('aria-valuetext'), '70%');
    assert.equal(value.textContent, '70%');
    // Navigation replaces the entire card, including its live result.
    const render = ui.setTrustedStaticHtml;
    ui.setTrustedStaticHtml = (content, html) => {
        for (const id of Object.keys(fields)) if (id.startsWith('light-')) delete fields[id];
        for (const [, id] of html.matchAll(/id="(light-[^"]+)"/g)) fields[id] = element();
        if (fields['light-slider']) Object.assign(fields['light-slider'], {dataset: {}, value: '50'});
    };
    for (const [percent, error, key, away] of [
        [70, null, 'web.light.accepted'],
        [0, {rejected: true}, 'web.light.rejected'],
        [0, Error('lost'), 'web.heat.unknown'],
        [0, Error('lost'), 'web.heat.unknown', true]
    ]) {
        const change = app.setLight(percent === 0);
        const pending = percent + '% · ' + app.i18n.t('web.heat.sending');
        if (percent === 70) {
            assert.ok(slider.disabled);
            assert.equal(result.textContent, pending);
        }
        ui.showPage('about');
        ui.showPage('control');
        assert.equal(fields['light-result'].textContent, pending);
        for (const id of ['light-slider', 'light-set', 'light-off']) assert.equal(fields[id].disabled, true);
        app.setLight(false);
        app.setLight(true);
        assert.deepEqual(writes, [['/printer/led/brightness', percent]]);
        if (away) ui.showPage('about');
        settle(error);
        await change;
        if (away) ui.showPage('control');
        assert.equal(fields['light-result'].textContent, percent + '% · ' + app.i18n.t(key));
        assert.equal(fields['light-target'].textContent, '40%');
        for (const id of ['light-slider', 'light-set', 'light-off']) assert.equal(fields[id].disabled, false);
        assert.equal(writes.length, 1);
        writes.length = 0;
    }
    ui.setTrustedStaticHtml = render;

    ui.currentPage = 'jobs';
    ui.updateStatus(running);
    let finish;
    app.api.get = () => new Promise(resolve => { finish = resolve; });
    app.loadJobs();
    ui.updateStatus(stale);
    ui.updateStatus({...running, filename: 'new.gcode'});
    finish({current: print, pending: [], history: [{name: 'saved.gcode'}]});
    await Promise.resolve();
    assert.equal(fields['jobs-current'].firstChild.readouts.name.textContent, 'new.gcode');
    assert.equal(fields['jobs-history'].firstChild.firstChild.firstChild.firstChild.textContent, 'saved.gcode');
}

async function settings() {
    context.document.addEventListener = () => {};
    // Images without the release switch leave release_check.js out: no card.
    assert.doesNotMatch(ui.pages.settings(), /release/);
    vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/release_check.js'), 'utf8'), context);
    assert.match(ui.pages.settings(), /id="release-card" hidden>.*onclick="Deneb.checkRelease\(\)"/);
    vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/app.js'), 'utf8'), context);
    const app = context.Deneb;
    await checkRecovery(app);
    ui.currentPage = 'settings';
    const toggle = fields['auth-toggle'] = element();
    const retry = fields['settings-retry'] = element();
    const pair = fields['pair-label'] = element();
    fields['new-password'] = {value: 'example'};
    let resolveOld;
    let saves = 0;
    app.api = {
        get: () => new Promise(resolve => { resolveOld = resolve; }),
        post: async (url, body) => {
            assert.equal(url, '/deneb/setup');
            assert.equal(body.auth_required, false);
            saves++;
            return {token: 'fixture', expires: Date.now() / 1000 + 600};
        },
        setToken() {}, connectSSE() {}
    };
    const first = app.loadSettings();
    assert.equal(toggle.disabled, true);
    app.api.get = async () => ({auth_enabled: true, pairing_required: true});
    await app.loadSettings();
    resolveOld({auth_enabled: false, pairing_required: false});
    await first;
    assert.equal(toggle['aria-pressed'], 'true');
    assert.equal(pair.hidden, false);
    app.api.get = async () => ({auth_enabled: false});
    const save = app.toggleAuth();
    app.toggleAuth();
    await save;
    assert.equal(saves, 1);
    assert.equal(toggle['aria-pressed'], 'false');
    assert.equal(pair.hidden, true);
    for (const get of [async () => ({}), async () => { throw Error('offline'); }]) {
        app.api.get = get;
        await app.loadSettings();
        assert.equal(toggle.disabled, true);
        assert.equal(retry.hidden, false);
        app.toggleAuth();
        assert.equal(saves, 1);
    }
    assert.match(ui.pages.settings(), /id="settings-retry"[^>]*onclick="Deneb.loadSettings\(\)"/);
    app.api.get = async () => ({auth_enabled: true});
    await app.loadSettings();
    assert.equal(toggle.disabled, false);
    assert.equal(retry.hidden, true);
    assert.equal(toggle['aria-pressed'], 'true');

    for (const id of ['ssh-card', 'sd-card', 'sd-preview', 'ssh-toggle', 'ssh-save',
            'ssh-result', 'ssh-pair-label', 'ssh-password', 'ssh-confirm', 'ssh-pair', 'sd-format',
            'sd-result', 'sd-problem']) {
        fields[id] = element();
    }
    let read = 0;
    const updates = [];
    let ssh = false;
    let sound;
    const soundCard = fields['sound-card'] = element();
    const soundButton = fields['sound-toggle'] = element();
    const soundResult = fields['sound-result'] = element();
    let policy;
    const policyCard = fields['policy-card'] = element();
    const policyButton = fields['policy-toggle'] = element();
    const policyResult = fields['policy-result'] = element();
    soundResult.scrollIntoView = policyResult.scrollIntoView = options => {
        assert.equal(options.block, 'nearest');
    };
    let formatSupported = false;
    let cardProblem = null;
    let releaseBuilt = false;
    app.api.get = async (url) => {
        if (url === '/deneb/config') {
            const config = {auth_enabled: false, pairing_required: true, image_admin: true};
            if (releaseBuilt) config.release_check = true;
            return config;
        }
        assert.equal(url, '/deneb/admin');
        read++;
        return {ssh, touch_sound: sound, reject_job_warnings: policy,
            data_mib: 4096, logs_mib: 256, format: formatSupported, card_problem: cardProblem};
    };
    app.api.put = async (url, value) => {
        updates.push([url, value]);
        if (url.endsWith('/ssh')) ssh = value === 'on';
        return {saved: true};
    };
    context.window.location = {protocol: 'http:'};
    const release = fields['release-card'] = element();
    fields['release-check'] = element();
    const releaseResult = fields['release-result'] = element();
    let htmlWrites = 0;
    Object.defineProperty(releaseResult, 'innerHTML', {set() { htmlWrites++; }});
    let checks = 0;
    app.api.post = async (url, body) => {
        checks++;
        assert.equal(url, '/deneb/admin/release');
        assert.equal(body, 'check');
        return { result: 'newer', stable: '1.10.0' };
    };
    await app.loadSettings();
    assert.equal(release.hidden, true);
    app.checkRelease();
    assert.equal(fields['ssh-card'].hidden, true);
    assert.equal(read, 0);
    context.window.location.protocol = 'https:';
    await app.loadSettings();
    assert.equal(fields['ssh-card'].hidden, false);
    assert.ok(soundCard.hidden);
    await app.saveTouchSound();
    assert.equal(updates.length, 0);
    sound = null;
    await app.loadSettings();
    assert.ok(soundCard.hidden && !retry.hidden);
    sound = false;
    await app.loadSettings();
    assert.equal(soundCard.hidden, false);
    assert.equal(soundButton['aria-pressed'], 'false');
    Object.assign(context.window, {AbortController, setTimeout, clearTimeout});
    const put = app.api.put;
    const sounds = [];
    app.api.put = async (url, value) => {
        sounds.push([url, value]);
        if (value === 'off') throw new Error('lost');
        sound = true;
        return {saved: true, touch_sound: sound};
    };
    const getSettings = app.api.get;
    let finishRead;
    const delayedRead = async url => {
        if (url === '/deneb/admin') await new Promise(resolve => { finishRead = resolve; });
        return getSettings(url);
    };
    app.api.get = delayedRead;
    const soundWrite = app.saveTouchSound();
    // Native disabling or hiding the focused switch drops keyboard focus.
    assert.equal(soundButton.disabled, false);
    assert.equal(soundButton['aria-disabled'], 'true');
    assert.equal(app.saveTouchSound(), undefined);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(typeof finishRead, 'function');
    assert.equal(soundCard.hidden, false);
    assert.equal(fields['ssh-card'].hidden, false, 'read-back keeps the Settings layout');
    assert.equal(soundButton.disabled, false);
    assert.equal(soundButton['aria-disabled'], 'true');
    assert.equal(app.saveTouchSound(), undefined);
    finishRead();
    await soundWrite;
    app.api.get = getSettings;
    assert.equal(soundButton['aria-disabled'], 'false');
    assert.equal(soundButton['aria-pressed'], 'true');
    assert.equal(soundResult.textContent, app.i18n.t('web.ssh.saved'));
    await app.saveTouchSound();
    assert.equal(soundResult.textContent, app.i18n.t('web.ssh.unknown'));
    assert.equal(soundButton['aria-pressed'], 'true');
    assert.deepEqual(sounds, [['/deneb/admin/touch-sound', 'on'], ['/deneb/admin/touch-sound', 'off']]);
    sound = null;
    await app.saveTouchSound();
    assert.ok(soundCard.hidden && !retry.hidden);
    assert.equal(app.saveTouchSound(), undefined);
    sound = false;
    await app.loadSettings();
    assert.equal(soundButton['aria-disabled'], 'false');
    assert.equal(soundButton['aria-pressed'], 'false');
    // The write is acknowledged but its read-back fails, so nothing is confirmed.
    const soundPut = app.api.put;
    app.api.put = async () => {
        sound = null;
        return {saved: true, touch_sound: true};
    };
    await app.saveTouchSound();
    assert.ok(soundCard.hidden && !retry.hidden);
    sound = false;
    await app.loadSettings();
    assert.equal(soundCard.hidden, false);
    assert.equal(soundButton['aria-pressed'], 'false');
    assert.equal(soundResult.textContent, '', 'Retry never shows Saved beside an unconfirmed value');
    app.api.put = soundPut;
    const soundWrites = sounds.length;
    assert.ok(policyCard.hidden);
    await app.saveJobPolicy();
    policy = null;
    await app.loadSettings();
    assert.ok(policyCard.hidden && !retry.hidden);
    policy = false;
    await app.loadSettings();
    assert.equal(policyCard.hidden, false);
    assert.equal(policyButton['aria-pressed'], 'false');
    let confirmations = 0;
    context.confirm = question => {
        assert.equal(question, app.i18n.t('web.policy.confirm'));
        return ++confirmations > 1;
    };
    const policies = [];
    app.api.put = async (url, value) => {
        assert.equal(url, '/deneb/admin/reject-job-warnings');
        policies.push(value);
        if (policies.length === 2) return {saved: true, reject_job_warnings: true};
        policy = value === 'on';
        return {saved: true, reject_job_warnings: policy};
    };
    app.api.get = delayedRead;
    finishRead = undefined;
    const policyWrite = app.saveJobPolicy();
    assert.equal(app.saveJobPolicy(), undefined);
    assert.equal(app.saveTouchSound(), undefined);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(typeof finishRead, 'function');
    assert.equal(policyCard.hidden, false);
    assert.equal(soundCard.hidden, false, 'the card above the active switch stays in place');
    assert.equal(fields['ssh-card'].hidden, false, 'the page does not collapse below the switch');
    assert.equal(app.saveTouchSound(), undefined);
    assert.equal(policyButton.disabled, false);
    assert.equal(policyButton['aria-disabled'], 'true');
    assert.equal(app.saveJobPolicy(), undefined);
    assert.equal(policyResult.textContent, app.i18n.t('web.files.busy'),
        'a saved write is not confirmed until the read-back returns the current choice');
    finishRead();
    await policyWrite;
    app.api.get = getSettings;
    assert.equal(policyButton['aria-disabled'], 'false');
    assert.equal(policyButton['aria-pressed'], 'true');
    assert.equal(policyResult.textContent, app.i18n.t('web.ssh.saved'));
    assert.equal(confirmations, 0);
    await app.saveJobPolicy();
    assert.deepEqual(policies, ['on']);
    await app.saveJobPolicy();
    assert.equal(policyButton['aria-pressed'], 'true');
    assert.equal(policyResult.textContent, app.i18n.t('web.ssh.unknown'));
    await app.saveJobPolicy();
    assert.deepEqual(policies, ['on', 'off', 'off']);
    assert.equal(policyButton['aria-pressed'], 'false');
    assert.equal(confirmations, 3);
    assert.equal(sounds.length, soundWrites, 'changing the warning policy never saves sound');
    let expirePreference;
    context.window.setTimeout = (fn, ms) => { assert.equal(ms, 10000); expirePreference = fn; };
    app.api.get = (url, signal) => new Promise((resolve, reject) => {
        assert.equal(url, '/deneb/admin');
        signal.addEventListener('abort', reject);
    });
    const stalledPreference = app.saveJobPolicy();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(policyCard.hidden, false);
    assert.equal(policyButton['aria-disabled'], 'true');
    expirePreference();
    await stalledPreference;
    assert.ok(policyCard.hidden && !retry.hidden);
    assert.equal(policies.length, 4, 'a read timeout never repeats a write');
    context.window.setTimeout = setTimeout;
    app.api.get = getSettings;
    policy = false;
    await app.loadSettings();
    assert.equal(policyCard.hidden, false);
    assert.equal(policyButton['aria-pressed'], 'false');
    assert.equal(policyResult.textContent, '', 'Retry never shows Saved beside an unconfirmed value');
    // The touchscreen or another browser changes the choice between the write and the read-back.
    app.api.put = async (url, value) => {
        assert.equal(url, '/deneb/admin/reject-job-warnings');
        policies.push(value);
        return {saved: true, reject_job_warnings: true};
    };
    await app.saveJobPolicy();
    assert.deepEqual(policies.slice(4), ['on']);
    assert.equal(policyButton['aria-pressed'], 'false', 'the switch shows the installed choice');
    assert.equal(policyButton['aria-disabled'], 'false');
    assert.notEqual(policyResult.textContent, app.i18n.t('web.ssh.saved'));
    assert.equal(policyResult.textContent, app.i18n.t('web.settings.changed'));
    assert.equal(policyCard.hidden, false);
    app.api.put = async () => {
        policy = null;
        return {saved: true, reject_job_warnings: true};
    };
    await app.saveJobPolicy();
    assert.ok(policyCard.hidden && !retry.hidden);
    assert.equal(app.saveJobPolicy(), undefined);
    policy = false;
    app.api.put = put;
    // A build without the release switch has no route, so no button.
    assert.equal(release.hidden, true);
    app.checkRelease();
    assert.equal(checks, 0);
    releaseBuilt = true;
    await app.loadSettings();
    assert.equal(release.hidden, false);
    assert.equal(checks, 0, 'opening Settings must not contact the release service');
    const checking = app.checkRelease();
    app.checkRelease();
    await checking;
    assert.equal(checks, 1);
    assert.match(releaseResult.textContent, /1\.10\.0$/);
    app.api.post = async () => ({result: 'newer', stable: '<img>'});
    await app.checkRelease();
    assert.equal(releaseResult.textContent, app.i18n.t('web.release.failed'));
    assert.equal(htmlWrites, 0);
    assert.deepEqual(releaseResult.childNodes, []);
    assert.equal(fields['release-check'].disabled, false);
    await firmwareSettings(app);
    assert.equal(fields['ssh-pair-label'].hidden, false);
    assert.equal(fields['ssh-toggle']['aria-pressed'], 'false');
    assert.equal(fields['sd-preview'].textContent, '4096 MiB / 256 MiB');
    // Settings says what is wrong with the card in the browser's language.
    // A language switch on the same page translates it again.
    const problem = fields['sd-problem'];
    const spoken = app.i18n.strings;
    assert.ok(problem.hidden && !problem.textContent);
    for (const name of catalogs) {
        app.i18n.strings = JSON.parse(fs.readFileSync(path.join(locales, name), 'utf8'));
        for (cardProblem of ['missing', 'too_small', 'changed', 'read_only', 'no_volume', 'unavailable']) {
            await app.loadSettings();
            assert.equal(problem.hidden, false);
            assert.ok(problem.textContent, name);
            assert.equal(problem.textContent, app.i18n.strings['web.card.' + cardProblem], name + ' ' + cardProblem);
            assert.equal(problem['data-i18n'], 'web.card.' + cardProblem);
        }
        // A newer printer may name a state this page has no text for.
        for (cardProblem of ['worn_out', 'constructor']) {
            await app.loadSettings();
            assert.equal(problem.textContent, app.i18n.strings['web.card.unavailable'], name);
            assert.equal(problem['data-i18n'], 'web.card.unavailable');
        }
    }
    app.i18n.strings = spoken;
    cardProblem = null;
    await app.loadSettings();
    assert.ok(problem.hidden && !problem.textContent);
    const pending = app.saveSSH(false);
    app.saveSSH(false);
    await pending;
    assert.deepEqual(updates, [['/deneb/admin/ssh', 'on']]);
    assert.equal(fields['ssh-toggle']['aria-pressed'], 'true');
    fields['ssh-pair'].value = ' 0000 1111 2222 3333';
    fields['ssh-password'].value = 'fixture value';
    fields['ssh-confirm'].value = 'mismatch';
    await app.saveSSH(true);
    assert.equal(updates.length, 1);
    fields['ssh-confirm'].value = 'fixture value';
    await app.saveSSH(true);
    assert.deepEqual(updates[1], ['/deneb/admin/password', '0000111122223333\nfixture value']);
    for (const id of ['ssh-password', 'ssh-confirm', 'ssh-pair']) assert.equal(fields[id].value, '');
    app.ui.showError = () => {};
    fields['ssh-pair'].value = 'fixture';
    fields['ssh-password'].value = fields['ssh-confirm'].value = 'fixture value';
    app.api.put = async () => { throw Object.assign(new Error(), {rejected: true, pairingConsumed: true}); };
    await app.saveSSH(true);
    assert.equal(fields['ssh-result'].textContent, app.i18n.t('web.ssh.new_pair'));
    assert.equal(fields['ssh-pair'].value, '');
    for (const rejected of [true, false]) {
        app.api.put = async () => { throw Object.assign(new Error(), {rejected}); };
        await app.saveSSH(false);
        assert.equal(fields['ssh-result'].textContent,
            app.i18n.t(rejected ? 'web.settings.retry' : 'web.ssh.unknown'));
    }
    await sdFormat(app, () => { formatSupported = true; });
    app.api.get = async () => ({auth_enabled: true});
    await app.loadSettings();
    assert.equal(fields['ssh-card'].hidden, true);
    assert.equal(fields['sd-card'].hidden, true);
    await liveJobs(app);
}

async function liveJobs(app) {
    const oldNetwork = app.network;
    const replies = [];
    const finish = () => new Promise(resolve => setImmediate(resolve));
    app.network = {loadUpload() { assert.fail('live events must not restart upload setup'); },
        updatePrintButtons() {}};
    app.api = {get(url) {
        assert.equal(url, '/deneb/print_jobs');
        return new Promise(resolve => replies.push(data => resolve({pending: [], history: [], ...data})));
    }};
    const queue = fields['jobs-pending'] = element();
    const banner = fields['jobs-fault'] = element();
    const detail = fields['jobs-fault-detail'] = element();
    ui.currentPage = 'jobs';
    ui.lastStatus = idle;
    app.liveStatus(print);
    for (let i = 0; i < 100; i++) app.liveStatus({...print, time_left: 100 - i});
    app.liveStatus({...print, status: 'paused', is_paused: true});
    const error = {...idle, status: 'error', has_error: true, diagnostics: {error_detail: '<M204> line 7125'}};
    app.liveStatus(error);
    app.liveStatus(error);
    assert.equal(replies.length, 1);
    assert.equal(banner.hidden, false);
    assert.equal(detail.textContent, '<M204> line 7125');
    replies.shift()({current: {name: 'obsolete'}, pending: [{name: 'obsolete'}]});
    await finish();
    assert.equal(replies.length, 1, 'one newer snapshot after the earlier read');
    assert.equal(queue.childNodes.length, 0, 'never restore a superseded pending decision');
    replies.shift()({history: [], history_pending: 1});
    await finish();
    assert.equal(fields['jobs-history'].firstChild.getAttribute('data-i18n'), 'web.jobs.history_pending');
    for (let i = 0; i < 100; i++) {
        app.liveStatus({...error, history_revision: 1, bed_temp_cur: 30 + i});
        assert.equal(detail.textContent, '<M204> line 7125');
    }
    assert.equal(replies.length, 1, 'one refresh when the writer finishes');
    replies.shift()({history: [{name: 'failed.gcode', state: 'error'}]});
    await finish();
    assert.equal(fields['jobs-history'].firstChild.firstChild.firstChild.firstChild.textContent, 'failed.gcode');
    assert.equal(queue.firstChild.getAttribute('data-i18n'), 'web.jobs.no_pending');
    app.liveStatus({connected: false, status: 'offline'});
    assert.ok(banner.hidden && !detail.textContent);
    assert.equal(replies.length, 0);
    app.liveStatus(idle);
    replies.shift()({});
    await finish();
    app.liveStatus(print);
    replies.shift()({});
    await finish();
    app.liveStatus({...idle, plate_waiting: true});
    assert.equal(replies.length, 1);
    ui.currentPage = 'about';
    app.liveStatus(error);
    app.liveStatus(idle);
    replies.shift()({});
    await finish();
    assert.equal(replies.length, 0);
    await fileRefusal(app, error);
    delete fields['jobs-fault'];
    delete fields['jobs-fault-detail'];
    delete fields['jobs-pending'];
    app.network = oldNetwork;
}

async function fileRefusal(app, error) {
    const original = context.window;
    let expire, answer, reads = 0, reconnects = 0;
    context.window = {...original, location: {protocol: 'https:', hash: '#/jobs'}, AbortController,
        setTimeout(fn, ms) { assert.equal(ms, 10000); expire = fn; }, clearTimeout() { expire = null; }};
    const box = fields['jobs-refusal'] = element();
    const result = fields['jobs-refusal-result'] = element();
    const sent = [];
    app.network = null;
    app.api = {
        sseHasSnapshot: true, connectSSE() { reconnects++; }, pollStatus() {},
        async get(path) { assert.equal(path, '/deneb/print_jobs'); reads++; return {pending: [], history: []}; },
        post(path, body, signal) {
            assert.equal(path, '/deneb/admin/ack-file-refusal');
            sent.push(body);
            return new Promise((resolve, reject) => {
                answer = resolve;
                signal.addEventListener('abort', () => reject(new Error('no reply')));
            });
        }
    };
    ui.currentPage = 'jobs';
    ui.lastStatus = error;
    const refusal = {...error, native_active: false, file_refusal_id: '18446744073709551615',
        diagnostics: {...error.diagnostics, error_key: 'command_fault', error_category: 'command'}};
    for (const patch of [
        ...[null, 123, '0', '03', '-1', '1.0', '3\n', '18446744073709551616'].map(file_refusal_id => ({file_refusal_id})),
        {connected: false}, {serviceUnavailable: true}, {has_error: false}, {status: 'idle'},
        {native_active: true}, {is_paused: true}, {is_printing: true}, {native_stop_allowed: true},
        {diagnostics: {error_detail: ' '}}, {diagnostics: {...refusal.diagnostics, error_category: 'thermal'}}
    ]) {
        ui.updateStatus({...refusal, ...patch});
        assert.ok(!box.firstChild);
    }
    app.ramPreview = true;
    ui.updateStatus(refusal);
    assert.ok(!box.firstChild);
    app.ramPreview = false;
    context.window.location.protocol = 'http:';
    ui.updateStatus(refusal);
    assert.ok(!box.firstChild);
    context.window.location.protocol = 'https:';
    app.liveStatus({...refusal, file_refusal_id: '7'});
    const old = box.firstChild;
    app.liveStatus(refusal);
    const button = box.firstChild;
    assert.notEqual(button, old);
    app.liveStatus({...refusal});
    assert.equal(box.firstChild, button);
    old.onclick();
    context.window.location.hash = '#/about';
    button.onclick();
    context.window.location.hash = '#/jobs';
    assert.deepEqual(sent, []);
    const lost = button.onclick();
    button.onclick();
    assert.deepEqual(sent, [refusal.file_refusal_id]);
    expire();
    await lost;
    assert.equal(result.textContent, app.i18n.t('web.jobs.ack_unknown'));
    app.loadJobs();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(reconnects, 1);
    assert.ok(button.disabled, 'history and locale refresh cannot authorize another attempt');
    assert.equal(sent.length, 1);
    for (const [reply, key] of [
        [{acknowledged: true, extra: true}, 'ack_unknown'],
        [() => Promise.reject({outcome: 'stale'}), 'ack_rejected'],
        [{acknowledged: true}, 'ack_sent']
    ]) {
        app.liveStatus({...refusal});
        assert.ok(!button.disabled);
        const request = button.onclick();
        answer(typeof reply === 'function' ? reply() : reply);
        await request;
        assert.equal(result.textContent, app.i18n.t('web.jobs.' + key));
    }
    app.liveStatus({...refusal});
    assert.ok(button.disabled && !expire);
    app.liveStatus({...refusal, file_refusal_id: '8'});
    const later = box.firstChild.onclick();
    app.liveStatus({...refusal, file_refusal_id: '9'});
    answer({acknowledged: true});
    await later;
    assert.ok(!box.firstChild.disabled && !result.textContent);
    const before = reads;
    app.liveStatus(idle);
    assert.ok(!box.firstChild && fields['jobs-fault'].hidden);
    assert.equal(reads, before + 1);
    await new Promise(resolve => setImmediate(resolve));
    delete fields['jobs-refusal'];
    delete fields['jobs-refusal-result'];
    context.window = original;
}

/* Reformat: nothing without a supported build, one prepare per click, the
 * user's answer before the confirmation is sent, and the printer's refusal
 * shown as such. The route itself is covered by test_admin_format.c. */
async function sdFormat(app, enable) {
    const button = fields['sd-format'];
    const result = fields['sd-result'];
    const requests = [];
    let answer = false;
    let reply = {confirm: '0123456789abcdef0123456789abcdef', data_mib: 2789, logs_mib: 1024};
    let formatted = {formatted: true};
    context.confirm = question => {
        requests.push(['confirm', question]);
        return answer;
    };
    app.api.post = async (url, body) => {
        requests.push([url, body]);
        if (reply instanceof Error) throw reply;
        return reply;
    };
    app.api.put = async (url, body) => {
        requests.push([url, body]);
        if (formatted instanceof Error) throw formatted;
        return formatted;
    };
    await app.loadSettings();
    assert.equal(button.disabled, true);
    assert.equal(result.textContent, app.i18n.t('web.sd.disabled'));
    await app.formatCard();
    assert.deepEqual(requests, []);
    enable();
    await app.loadSettings();
    assert.equal(button.disabled, false);
    context.window.location.protocol = 'http:';
    await app.formatCard();
    assert.deepEqual(requests, []);
    context.window.location.protocol = 'https:';

    const cancelled = app.formatCard();
    app.formatCard();
    await cancelled;
    assert.equal(requests.length, 2);
    assert.deepEqual(requests[0], ['/deneb/admin/format', 'prepare']);
    assert.ok(requests[1][1].startsWith(app.i18n.t('web.sd.confirm') + '\n'));
    const english = require('../www/locales/en.json');
    for (const lost of ['print files', 'print history', 'material catalog', 'logs', 'other files'])
        for (const key of ['web.sd.confirm', 'web.sd.warning'])
            assert.ok(english[key].toLowerCase().includes(lost), key + ': ' + lost);
    assert.match(requests[1][1], /2789 MiB \/ 1024 MiB$/);
    assert.equal(result.textContent, app.i18n.t('web.sd.cancelled'));

    answer = true;
    requests.length = 0;
    await app.formatCard();
    assert.deepEqual(requests.map(r => r[0]), ['/deneb/admin/format', 'confirm', '/deneb/admin/format']);
    assert.equal(requests[2][1], reply.confirm);
    assert.equal(result.textContent, app.i18n.t('web.sd.done'));
    assert.equal(button.disabled, false);

    // A format can finish while a preference read-back still holds the
    // pre-format snapshot. Only a subsequent read has the new capacity.
    const get = app.api.get;
    const put = app.api.put;
    let finishFormat, finishRead;
    formatted = new Promise(resolve => { finishFormat = resolve; });
    app.api.put = (url, body) => url === '/deneb/admin/touch-sound' ?
        Promise.resolve({saved: true, touch_sound: true}) : put(url, body);
    let snapshots = 0;
    app.api.get = async url => {
        const state = await get(url);
        if (url !== '/deneb/admin') return state;
        if (++snapshots === 1) await new Promise(resolve => { finishRead = resolve; });
        return {...state, touch_sound: true, data_mib: snapshots === 1 ? 4096 : 8192};
    };
    requests.length = 0;
    const formatting = app.formatCard();
    const saving = app.saveTouchSound();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(typeof finishRead, 'function');
    finishFormat({formatted: true});
    await formatting;
    assert.equal(button.disabled, true);
    finishRead();
    await saving;
    assert.equal(button.disabled, false);
    assert.equal(fields['sd-preview'].textContent, '8192 MiB / 256 MiB');
    assert.equal(snapshots, 2);
    assert.equal(requests.length, 3);
    app.api.get = get;
    app.api.put = put;

    // Older advice to switch the printer off must not stand beside a format,
    // not even after Settings is read again. Then a fresh reading decides.
    const problem = fields['sd-problem'];
    let cardProblem = 'changed';
    app.api.get = async url => url === '/deneb/admin' ? {...await get(url), card_problem: cardProblem} : get(url);
    await app.loadSettings();
    assert.equal(problem.hidden, false);
    formatted = new Promise(resolve => { finishFormat = resolve; });
    const replacing = app.formatCard();
    assert.equal(problem.hidden, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(result.textContent, app.i18n.t('web.sd.running'));
    await app.loadSettings();
    assert.equal(problem.hidden, true);
    cardProblem = null;
    finishFormat({formatted: true});
    await replacing;
    assert.equal(problem.hidden, true);
    cardProblem = 'changed';
    answer = false;
    await app.formatCard();
    assert.equal(result.textContent, app.i18n.t('web.sd.cancelled'));
    assert.equal(problem.hidden, false);
    answer = true;
    app.api.get = get;

    for (const [prepared, done, message] of [
        [Object.assign(new Error(), {rejected: true}), {formatted: true}, 'web.sd.busy'],
        [{confirm: 'short'}, {formatted: true}, 'web.sd.busy'],
        [reply, Object.assign(new Error(), {rejected: true}), 'web.sd.busy'],
        [reply, Object.assign(new Error(), {outcome: 'expired'}), 'web.sd.expired'],
        [reply, new Error(), 'web.sd.failed'],
        [reply, {saved: true}, 'web.sd.failed']]) {
        reply = prepared;
        formatted = done;
        requests.length = 0;
        await app.formatCard();
        assert.equal(result.textContent, app.i18n.t(message));
        assert.ok(requests.filter(r => r[0] === '/deneb/admin/format' && r[1] !== 'prepare')
            .every(r => r[1] === '0123456789abcdef0123456789abcdef'));
    }
}

async function firmwareSettings(app) {
    // Local media has its own capability, independent of the online check.
    assert.match(ui.pages.settings(), /id="firmware-card" hidden>.*onclick="Deneb.scanFirmware\(\)"/);
    const firmware = fields['firmware-card'] = element();
    const build = fields['firmware-build'] = element();
    const scan = fields['firmware-scan'] = element();
    const result = fields['firmware-result'] = element();
    const api = app.api;
    const report = {signed: 0, bad_signature: 0, wrong_board: 0, stock: 0, raw: 0, legacy: 0};
    let available = false, versions = false, scans = 0;
    let answer = async () => ({...report, stock: 2, signed: 1});
    app.api = {
        get: async url => {
            if (url === '/deneb/config') return {auth_enabled: true, image_admin: true, pairing_required: true,
                usb_updates: available, usb_versions: versions};
            if (url === '/deneb/version') return {deneb_version: '1.2.3', image_platform: 'UM2C'};
            return api.get(url);
        },
        post(url, body, signal) {
            assert.equal(url, '/deneb/admin/usb');
            assert.equal(body, versions ? 'versions' : 'updates');
            ++scans;
            return answer(signal);
        }
    };
    await app.loadSettings();
    assert.ok(firmware.hidden);
    available = true;
    context.window.location.protocol = 'http:';
    await app.loadSettings();
    assert.ok(firmware.hidden);
    app.scanFirmware();
    context.window.location.protocol = 'https:';
    await app.loadSettings();
    assert.equal(firmware.hidden, false);
    assert.equal(build.textContent, 'Deneb 1.2.3 · UM2C');
    assert.equal(scans, 0);
    const scanning = app.scanFirmware();
    assert.ok(!scan.disabled, 'Scan USB stays focusable while checking the drive');
    assert.equal(scan.getAttribute('aria-disabled'), 'true');
    app.scanFirmware();
    await scanning;
    assert.equal(scans, 1);
    assert.equal(scan.getAttribute('aria-disabled'), 'false');
    assert.equal(result.firstChild.className, 'error');
    assert.equal(result.firstChild.textContent, '2 × ');
    assert.equal(result.firstChild.firstChild.textContent, app.i18n.t('web.firmware.stock'));
    assert.equal(result.childNodes[2].firstChild.textContent, app.i18n.t('web.firmware.review'));
    const split = {...report, signed: 6, older: 2, same: 1, newer: 2, unordered: 1};
    for (const legacy of [false, true]) {
        available = legacy;
        versions = true;
        await app.loadSettings();
        assert.equal(firmware.hidden, false);
        answer = async () => split;
        await app.scanFirmware();
        assert.equal(result.childNodes.length, 5);
        for (const key of ['older', 'same', 'newer', 'unordered']) {
            const row = result.childNodes.find(x => x.firstChild['data-i18n'] === 'web.firmware.' + key);
            assert.equal(row.textContent, split[key] + ' × ');
            if (key === 'older') assert.equal(row.className, 'error');
        }
    }
    for (const invalid of [report, {...split, signed: 5}, {...split, newer: -1, same: 4},
        {...split, older: '2'}, {...split, newer: 125, signed: 129}]) {
        answer = async () => invalid;
        await app.scanFirmware();
        assert.equal(result.childNodes.length, 1);
        assert.equal(result.firstChild.firstChild.textContent, app.i18n.t('web.firmware.failed'));
    }
    versions = false;
    await app.loadSettings();
    for (const [reply, message] of [
        [report, 'web.firmware.empty'], [{signed: 1}, 'web.firmware.failed'],
        [{...report, signed: 128, raw: 1}, 'web.firmware.failed'],
        [{...report, stock: '<img>'}, 'web.firmware.failed'],
        [{rejected: true, reason: 'absent'}, 'web.usb.absent'],
        [{rejected: true, reason: 'busy'}, 'web.firmware.busy']
    ]) {
        answer = async () => { if (reply.rejected) throw reply; return reply; };
        await app.scanFirmware();
        assert.equal(result.childNodes.length, 1);
        assert.equal(result.firstChild.firstChild.textContent, app.i18n.t(message));
        assert.equal(scan.getAttribute('aria-disabled'), 'false');
    }
    let deadline, finish;
    context.window.setTimeout = (fn, ms) => { assert.equal(ms, 28000); deadline = fn; };
    answer = signal => new Promise((resolve, reject) => signal.addEventListener('abort', reject));
    const stalled = app.scanFirmware();
    deadline();
    await stalled;
    assert.equal(result.firstChild.firstChild.textContent, app.i18n.t('web.firmware.failed'));
    context.window.setTimeout = setTimeout;
    answer = () => new Promise(resolve => { finish = resolve; });
    const previous = app.scanFirmware();
    await app.loadSettings();
    finish({...report, signed: 1});
    await previous;
    assert.equal(result.firstChild, undefined);
    assert.equal(scan.getAttribute('aria-disabled'), 'false');
    app.api = api;
}

async function language() {
    const i18n = context.Deneb.i18n;
    const select = fields['lang-select'] = {};
    const label = {getAttribute: () => 'web.nav.settings'};
    fields['page-heading'] = label;
    context.document.documentElement = {};
    context.document.querySelectorAll = selector => selector === '[data-i18n]' ? [label] : [];
    let stored;
    context.localStorage.setItem = (key, value) => { stored = [key, value]; };
    ui.currentPage = 'status';
    i18n.strings = {};
    context.fetch = async () => ({ok: false});
    await i18n.load('en');
    // Without a catalog the precautions for the kind of fault still show, in
    // English. The exact advice replaces them when the catalog arrives.
    for (const [category, advice, precaution] of [['thermal', 'nozzle', 'thermal'], ['motion', 'z', 'motion'],
        ['serial', 'serial', 'serial'], ['storage', 'storage', 'storage'], ['firmware', 'power', 'other'],
        ['constructor', 'other', 'other'], [undefined, 'other', 'other']]) {
        i18n.strings = {};
        const reported = {...fault, diagnostics: {error_category: category, error_advice: advice}};
        ui.updateStatus(reported);
        assert.equal(fields['fault-help'].textContent, english['web.fault.' + precaution], category);
        context.fetch = async () => ({ok: true, json: () => require('../www/locales/de.json')});
        await i18n.load('de');
        assert.equal(fields['fault-help'].textContent, require('../www/locales/de.json')['web.fault.' + advice]);
    }
    i18n.strings = {};
    ui.updateStatus(fault);
    assert.equal(fields['fault-help'].textContent, english['web.fault.serial']);
    context.fetch = async () => ({ok: true, json: () => ({'web.nav.settings': 'Einstellungen'})});
    await i18n.load('de');
    assert.equal(label.textContent, 'Einstellungen');
    assert.equal(fields['fault-help'].textContent, english['web.fault.serial']);

    const response = lang => ({ok: true, json: () => require('../www/locales/' + lang + '.json')});
    let finish;
    context.fetch = () => new Promise(resolve => { finish = resolve; });
    const first = i18n.load('de');
    context.fetch = async url => response(url.split('/').pop());
    await i18n.load('fr');
    finish(response('de'));
    await first;
    assert.deepEqual(stored, ['deneb_lang', 'fr']);
    assert.equal(fields['fault-help'].textContent, require('../www/locales/fr.json')['web.fault.serial']);
    assert.equal(label.textContent, 'Réglages');
    assert.equal(context.document.title, 'Réglages · Deneb');
    assert.equal(context.document.documentElement.lang, 'fr');
    assert.equal(select.value, 'fr');
    select.value = '';
    i18n.apply();
    assert.equal(select.value, 'fr');

    // Jobs can arrive before the catalog. The same rows then change language.
    // A decision that was already sent stays sent.
    const german = require('../www/locales/de.json');
    const app = context.Deneb, {api, loadJobs, network} = app;
    const marked = node => [...(node['data-i18n'] ? [node] : []), ...node.childNodes.flatMap(marked)];
    context.document.querySelectorAll = selector => selector === '[data-i18n]' ?
        ['jobs-current', 'jobs-pending', 'jobs-history'].flatMap(id => marked(fields[id])) : [];
    const pending = fields['jobs-pending'] = element();
    app.network = {canPrint: () => true};
    app.api = {put: async () => ({accepted: true})};
    app.loadJobs = () => { ui.conflictChoices = {}; };
    context.confirm = () => true;
    ui.currentPage = 'jobs';
    ui.updateStatus(idle);
    i18n.strings = {};
    ui.updateJobsPage({pending: [conflict], conflict_id: 'c'.repeat(64),
        history: [{state: 'error'}, {name: 'part.gcode', state: 'queued', finished_at: '2026-12-14T10:05:00Z'}]});
    const [saved, failed] = fields['jobs-history'].firstChild.childNodes;
    const [, comparison, decision, notice] = pending.childNodes;
    const date = lang => new Date('2026-12-14T10:05:00Z').toLocaleString(lang, {dateStyle: 'short', timeStyle: 'short'});
    const details = () => saved.firstChild.childNodes[1].textContent;
    assert.equal(failed.firstChild.firstChild.textContent, 'Unknown');
    assert.equal(failed.childNodes[1].textContent, 'Error');
    assert.ok(details().startsWith(date('fr') + ' '));
    await decision.childNodes[1].onclick();
    assert.equal(notice.textContent, 'web.jobs.decided');
    await i18n.load('de');
    assert.equal(notice.textContent, german['web.jobs.decided']);
    assert.ok(date('de') !== date('fr') && details().startsWith(date('de') + ' '));
    writes = 0;
    ui.updateStatus({...idle});
    assert.equal(writes, 0);
    assert.equal(failed.firstChild.firstChild.textContent, german['web.about.unknown']);
    assert.equal(failed.childNodes[1].textContent, german['web.jobs.result.error']);
    assert.equal(saved.firstChild.firstChild.textContent, 'part.gcode');
    assert.equal(saved.childNodes[1].textContent, 'queued');
    assert.equal(comparison.textContent, german['web.jobs.comparison'] + '\n' +
        german['web.jobs.material'] + '   <PLA> → PETG\n' + german['web.status.nozzle'] + '   0.4 mm → 0.8 mm');
    assert.deepEqual(decision.childNodes.map(button => [button.textContent, button.disabled]),
        [[german['web.control.cancel'], true], [german['web.jobs.continue'], true]]);
    delete context.confirm;
    Object.assign(app, {api, loadJobs, network});

    // The service also prepares when it starts, without a job. Only a job
    // that is active stays on the page.
    const preparing = {...idle, status: 'pre_print', name: 'part'};
    const current = () => fields['jobs-current'].firstChild;
    ui.updateStatus(preparing);
    assert.equal(current().getAttribute('data-i18n'), 'web.jobs.no_current');
    i18n.strings = {};
    ui.updateStatus({...preparing, native_active: true});
    assert.equal(current().childNodes[1].textContent, 'pre_print');
    await i18n.load('de');
    assert.equal(current().childNodes[1].textContent, german['status.preparing']);
    ui.updateStatus(idle);
    assert.equal(current().getAttribute('data-i18n'), 'web.jobs.no_current');
    delete fields['jobs-pending'];
    ui.currentPage = 'status';
}
settings().then(language).then(() => console.log('Dashboard checks passed'))
    .catch(error => { console.error(error); process.exitCode = 1; });

// A bookmarked control route must stay read-only even before version returns.
async function previewNavigation() {
    const links = ['status', 'jobs', 'control', 'settings', 'about'].map(page =>
        ({dataset: {page}, remove() { this.removed = true; }}));
    const pages = [];
    const preview = {
        document: {
            body: {hasAttribute: attr => attr === 'data-ram-preview'},
            addEventListener() {},
            querySelectorAll: selector => selector === 'nav a' ? links : []
        },
        window: {location: {hash: '#/jobs'}, addEventListener() {}},
        Deneb: {
            api: {get: async () => ({setup_complete: false}), connectSSE() {}, onStatus() {}, pollStatus() {}},
            i18n: {load() {}},
            ui: {pages: ui.pages, showPage(page) { pages.push(page); }}
        }
    };
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/app.js'), 'utf8'), preview);
    preview.Deneb.init();
    await Promise.resolve();
    assert.equal(preview.window.location.hash, '#/jobs');
    assert.deepEqual(links.filter(link => !link.removed).map(link => link.dataset.page), ['status', 'about']);
    assert.equal(pages.at(-1), 'status');
    preview.Deneb.ramPreview = false;
    for (const hash of ['#/unavailable', '#/constructor', '#/__proto__']) {
        preview.window.location.hash = hash;
        preview.Deneb.route();
        assert.equal(pages.pop(), 'status');
    }
    preview.Deneb.ramPreview = true;
    const labels = {'about-version': {}, 'about-platform': {}, 'about-legal': {hidden: true}};
    preview.document.getElementById = id => labels[id];
    let version = {deneb_version: 'abc123', image_platform: 'OpenWrt test / Linux 6'};
    preview.Deneb.api.get = async url => {
        assert.equal(url, '/deneb/version');
        return version;
    };
    // The link to the notices shows only where the printer serves them.
    let notices = {ok: true};
    preview.fetch = async url => {
        assert.equal(url, 'legal/');
        if (!notices) throw new Error('offline');
        return notices;
    };
    preview.window.location.hash = '#/about';
    preview.Deneb.route();
    await Promise.resolve();
    assert.equal(pages.pop(), 'about');
    assert.equal(labels['about-version'].textContent, 'Deneb RAM  abc123');
    assert.equal(labels['about-platform'].textContent, 'OpenWrt test / Linux 6');
    assert.match(ui.pages.about(), /id="about-platform"/);
    assert.match(ui.pages.about(), /<a id="about-legal" href="legal\/"[^>]* hidden>/);
    assert.equal(labels['about-legal'].hidden, false);
    for (const reply of [{ok: false}, null]) {
        labels['about-legal'].hidden = true;
        notices = reply;
        preview.Deneb.loadAbout();
        await new Promise(resolve => setImmediate(resolve));
        assert.equal(labels['about-legal'].hidden, true);
    }
    version = {};
    preview.Deneb.loadAbout();
    await Promise.resolve();
    assert.equal(labels['about-version'].textContent, 'Deneb RAM  --');
    assert.equal(labels['about-platform'].textContent, '');

    preview.Deneb.loadAbout = () => {};
    for (const name of ['control', 'settings', 'setup', 'login', 'about']) {
        preview.window.location.hash = '#/' + name;
        preview.Deneb.route();
    }
    assert.deepEqual(pages, ['status', 'status', 'status', 'status', 'status', 'about']);
}
previewNavigation().catch(error => { console.error(error); process.exitCode = 1; });

async function profileRead() {
    const rendered = {'profile-read': {disabled: true}, 'profile-result': {textContent: ''}};
    let expire;
    const browser = {
        document: {getElementById: id => rendered[id]},
        window: {AbortController, location: {protocol: 'https:'}},
        setTimeout: fn => { expire = fn; return fn; },
        clearTimeout: fn => { if (expire === fn) expire = null; }
    };
    vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../www/js/ui.js'), 'utf8'), browser);
    const {Deneb} = browser;
    const view = Deneb.ui;
    const result = rendered['profile-result'];
    const button = rendered['profile-read'];
    Deneb.i18n = {t: key => key};
    let accept, signal;
    Deneb.api = {get: (route, abort) => {
        assert.equal(route, '/deneb/admin/profile');
        signal = abort;
        return new Promise((resolve, reject) => {
            accept = resolve;
            signal.addEventListener('abort', () => reject(new Error('aborted')));
        });
    }};
    const connected = () => view.updateProfileButton(view.lastStatus = idle);
    const profile = {brand: '<Studio>', material: 'PETG', color: 'Sea blue', nozzle_mm: '0.6'};
    assert.match(view.pages.status(), /id="profile-read"/);
    Deneb.ramPreview = true;
    assert.doesNotMatch(view.pages.status(), /id="profile-read"/);
    Deneb.ramPreview = false;
    connected();
    let pending = view.readProfile();
    assert.ok(button.disabled);
    assert.equal(view.readProfile(), undefined);
    assert.equal(result.textContent, 'web.profile.reading');
    accept(profile);
    await pending;
    assert.match(result.textContent, /0\.6 mm[\s\S]*<Studio>[\s\S]*PETG[\s\S]*Sea blue/);
    assert.ok(!button.disabled && !expire);
    for (const bad of [{}, {...profile, nozzle_mm: '9'}, {...profile, color: {}}]) {
        pending = view.readProfile();
        accept(bad);
        await pending;
        assert.equal(result.textContent, 'web.profile.failed');
    }
    pending = view.readProfile();
    expire();
    await pending;
    assert.ok(signal.aborted && !button.disabled);
    assert.equal(result.textContent, 'web.profile.failed');
    pending = view.readProfile();
    accept(profile);
    view.updateProfileButton({connected: false});
    assert.ok(signal.aborted && button.disabled);
    connected();
    const next = view.readProfile();
    await pending;
    assert.equal(result.textContent, 'web.profile.reading');
    assert.ok(button.disabled);
    accept(profile);
    await next;
    browser.window.location.protocol = 'http:';
    view.updateProfileButton(idle);
    assert.equal(result.textContent, '');
    assert.ok(button.disabled);
    assert.equal(view.readProfile(), undefined);
}
profileRead().catch(error => { console.error(error); process.exitCode = 1; });

async function jobsLogin() {
    const location = {protocol: 'https:', hash: '#/jobs'};
    // An offline printer's clock can be months behind the browser.
    const day = 86400;
    let browser = Date.UTC(2026, 11, 20) / 1000;
    const expires = browser - 90 * day + 30 * day;
    const password = {value: 'test'};
    const submit = {};
    const errors = [], streams = [], stored = new Map();
    const elements = {'login-password': password, 'login-submit': submit};
    const client = {
        Date: {now: () => browser * 1000},
        window: {location, AbortController},
        document: {addEventListener() {}, getElementById: id => elements[id]},
        localStorage: {
            getItem: key => stored.get(key) ?? null, setItem: (key, value) => stored.set(key, value),
            removeItem: key => stored.delete(key)
        },
        EventSource: function(url) {
            this.addEventListener = () => {};
            this.close = () => { this.closed = true; };
            streams.push(url);
        },
        setTimeout() {}, clearTimeout() {},
        fetch: async () => ({status: 401})
    };
    vm.createContext(client);
    for (const file of ['api', 'ui', 'app'])
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + file + '.js'), 'utf8'), client);
    const {Deneb: app} = client;
    app.i18n = {t: key => key};
    app.ui.showError = key => errors.push(key);
    assert.equal(app.api.token, null);
    const stalePage = app.api.get('/deneb/print_jobs');
    location.hash = '#/about';
    await assert.rejects(stalePage);
    assert.equal(location.hash, '#/about');
    location.hash = '#/jobs';
    const staleSession = app.api.get('/deneb/print_jobs');
    app.api.setToken('replacement');
    await assert.rejects(staleSession);
    assert.equal(app.api.token, 'replacement');
    assert.equal(location.hash, '#/jobs');
    app.api.setToken(null);
    await assert.rejects(app.api.post('/deneb/auth', {password: 'bad'}));
    assert.equal(location.hash, '#/jobs');
    const requests = [];
    client.fetch = async (url, options) => {
        requests.push({url, options});
        return {status: 401};
    };
    app.ui.showPage = () => {};
    app.ui.updateJobsPage = () => {};
    app.route();
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(requests.length, 1);
    assert.equal(requests[0].url, '/api/v1/deneb/print_jobs');
    assert.equal(requests[0].options.credentials, 'omit');
    assert.equal(requests[0].options.headers.Authorization, undefined);
    assert.equal(location.hash, '#/login');
    assert.match(app.ui.pages.login(), /autocomplete="current-password"/);
    assert.doesNotMatch(app.ui.pages.login(), /Deneb\.setup/);
    await app.signIn();
    assert.equal(location.hash, '#/login');
    assert.equal(password.value, '');
    assert.equal(submit.disabled, false);
    assert.deepEqual(errors, ['web.login.failed']);

    const wait = elements['login-wait'] = {};
    const notices = [];
    elements['login-status'] = {
        get textContent() { return notices.at(-1) || ''; },
        set textContent(value) { notices.push(value); }
    };
    app.i18n.t = (key, fallback) => key === 'web.login.wait' ? fallback : key;
    let elapsed = 0, retries = 0, tick;
    client.performance = {now: () => elapsed};
    client.setTimeout = fn => { tick = fn; };
    client.fetch = async () => {
        retries++;
        return {status: 429, ok: false, json: async () => ({retry_after: 15})};
    };
    password.value = 'test';
    await app.signIn();
    assert.match(app.ui.pages.login(), /role="status" id="login-status"><\/div>/);
    assert.match(app.ui.pages.login(), /role="timer" id="login-wait"/);
    assert.equal(password.value, '');
    assert.equal(submit.disabled, true);
    assert.match(wait.textContent, /15/);
    assert.deepEqual(notices, ['web.login.paused']);
    password.value = 'test';
    app.signIn();
    elapsed = 14200;
    tick();
    assert.match(wait.textContent, /\b1\b/);
    assert.deepEqual(notices, ['web.login.paused'], 'ticks stay out of the live region');
    elapsed = 15000;
    tick();
    assert.equal(submit.disabled, false);
    assert.equal(wait.textContent, '');
    assert.deepEqual(notices, ['web.login.paused', 'web.login.ready']);
    assert.equal(retries, 1, 'never resubmit a password when the timer expires');

    // The next pause belongs to a form that leaves the page before expiry.
    await app.signIn();
    assert.deepEqual(notices.slice(-2), ['', 'web.login.paused']);
    elements['login-submit'] = {};
    elapsed += 15000;
    tick();
    assert.equal(notices.at(-1), 'web.login.paused', 'no late notice from the old form');

    let posts = 0;
    const token = 'a'.repeat(63);
    client.fetch = async (url, options) => {
        posts++;
        assert.equal(url, '/api/v1/deneb/auth');
        assert.equal(options.method, 'POST');
        assert.deepEqual(JSON.parse(options.body), {password: 'test'});
        return {status: 200, ok: true, json: async () => ({token, expires})};
    };
    location.protocol = 'http:';
    password.value = 'test';
    await app.signIn();
    assert.equal(posts, 0);
    assert.equal(errors.at(-1), 'web.login.https');
    location.protocol = 'https:';
    password.value = 'test';
    const login = app.signIn();
    app.signIn();
    await login;
    assert.equal(posts, 1);
    assert.equal(stored.get('deneb_token'), token);
    assert.equal(location.hash, '#/jobs');
    assert.deepEqual(streams, ['/api/v1/deneb/events?token=' + token]);
    client.fetch = async (url, opts) => {
        assert.equal(opts.headers.Authorization, 'Bearer ' + token);
        return {status: 200, ok: true, json: async () => ({history: ['restored']})};
    };
    assert.deepEqual((await app.api.get('/deneb/print_jobs')).history, ['restored']);
    const previous = app.api.sseSource;
    let confirmed = false;
    for (const [status, reply] of [[503, {outcome: 'rejected', message: 'Access unchanged'}],
        [503, {outcome: 'unknown', message: 'Save unconfirmed'}], [200, {}],
        [200, {token, expires: 0}], [200, {token, expires: 'bad'}]]) {
        elements['pair-code'] = {value: 'fixture'};
        client.fetch = async () => ({status, ok: status === 200, json: async () => reply});
        await app.saveAccess({password: 'updated'}, () => { confirmed = true; });
        assert.equal(confirmed, false);
        assert.equal(errors.at(-1), reply.message || 'web.ssh.unknown');
        assert.equal(elements['pair-code'].value, '');
        assert.equal(stored.get('deneb_token'), token);
        assert.equal(app.api.sseSource, previous);
    }
    const replacement = 'b'.repeat(63);
    client.fetch = async (url, options) => {
        assert.equal(url, '/api/v1/deneb/setup');
        assert.equal(options.headers.Authorization, 'Bearer ' + token);
        return {status: 200, ok: true, json: async () => ({token: replacement, expires})};
    };
    await app.saveAccess({password: 'updated'});
    assert.equal(stored.get('deneb_token'), replacement);
    assert.equal(previous.closed, true);
    assert.equal(streams.at(-1), '/api/v1/deneb/events?token=' + replacement);

    // Reload uses the browser's own cache clock. The printer can still
    // revoke access sooner, for example when its service restarts.
    function reload() {
        app.api.disconnectSSE();
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/api.js'), 'utf8'), client);
        app.api.connectSSE();
    }
    browser += day;
    reload();
    assert.equal(app.api.token, replacement);
    assert.equal(streams.at(-1), '/api/v1/deneb/events?token=' + replacement);
    client.fetch = async () => ({status: 401});
    await assert.rejects(app.api.get('/deneb/print_jobs'));
    assert.equal(stored.has('deneb_token'), false);
    assert.equal(location.hash, '#/login');

    // First setup has no prior token to fall back to.
    elements['setup-password'] = elements['setup-confirm'] = {value: 'first'};
    for (const [enabled, destination] of [[true, '#/login'], [false, '#/status'],
        [null, '#/setup'], [true, '#/about']]) {
        location.hash = '#/setup';
        elements['pair-code'] = {value: '0123 4567 89ab cdef'};
        const requests = [];
        client.fetch = async (url, options) => {
            requests.push([options.method, url]);
            if (options.method === 'POST') return {status: 503, ok: false,
                json: async () => ({outcome: 'unknown', message: 'Save unconfirmed'})};
            if (enabled === null) throw Error('offline');
            if (destination === '#/about') location.hash = destination;
            return {status: 200, ok: true, json: async () => ({auth_enabled: enabled})};
        };
        const count = errors.length;
        await app.setup(true);
        assert.deepEqual(requests, [['POST', '/api/v1/deneb/setup'], ['GET', '/api/v1/deneb/config']]);
        assert.equal(location.hash, destination);
        assert.deepEqual(errors.slice(count), ['Save unconfirmed']);
        assert.equal(elements['pair-code'].value, '');
        assert.equal(stored.has('deneb_token'), false);
    }
    location.hash = '#/setup';
    elements['pair-code'] = {value: '0123 4567 89ab cdef '};
    client.fetch = async (url, options) => {
        assert.equal(url, '/api/v1/deneb/setup');
        assert.equal(options.headers.Authorization, undefined);
        assert.equal(JSON.parse(options.body).pairing_code, '0123456789abcdef');
        return {status: 200, ok: true, json: async () => ({token, expires})};
    };
    await app.setup(true);
    assert.equal(location.hash, '#/status');
    assert.equal(stored.get('deneb_token'), token);
    assert.equal(streams.at(-1), '/api/v1/deneb/events?token=' + token);
    browser += 30 * day;
    reload();
    assert.equal(stored.has('deneb_token'), false);
    assert.equal(streams.at(-1), '/api/v1/deneb/events');
}
jobsLogin().catch(error => { console.error(error); process.exitCode = 1; });

// Drive the real Settings and setup handlers. Each password message uses the
// page language and follows a switch while it shows.
async function passwordMessages() {
    const node = () => {
        const attributes = {};
        return {
            textContent: '', value: '',
            setAttribute(name, value) { attributes[name] = String(value); },
            getAttribute(name) { return attributes[name] ?? null; },
            removeAttribute(name) { delete attributes[name]; }
        };
    };
    // The error is outside the pages and stays on every one.
    const notice = {hidden: true, style: {}}, error = node();
    const shown = () => notice.hidden || notice.style.visibility ? [] : [error.textContent];
    const elements = {};
    let reply;
    const answer = (status, data) => ({status, ok: status === 200, json: async () => data});
    const client = {
        window: {location: {protocol: 'https:', hash: '#/settings'}},
        document: {
            addEventListener() {}, documentElement: {},
            getElementById: id => id === 'error-notice' ? notice :
                id === 'error-text' ? error : elements[id] || null,
            querySelectorAll: selector => selector !== '[data-i18n]' ? [] :
                [error, ...Object.values(elements)].filter(el => el.getAttribute('data-i18n'))
        },
        localStorage: {getItem: () => null, setItem() {}, removeItem() {}},
        EventSource: function() { this.addEventListener = this.close = () => {}; },
        setTimeout() {}, clearTimeout() {},
        fetch: async url => {
            if (url.endsWith('/deneb/setup')) return reply();
            if (url.endsWith('/deneb/config')) return answer(200, {auth_enabled: true});
            return answer(200, require('../www/locales/' + url.split('/locale/')[1] + '.json'));
        }
    };
    vm.createContext(client);
    for (const file of ['i18n', 'api', 'ui', 'app'])
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + file + '.js'), 'utf8'), client);
    const {Deneb: app} = client;
    const next = {id: 'next', focus() { client.document.activeElement = next; }};
    const press = control => { app.ui.newError = false; app.ui.clearError(control); };
    const clear = () => { press(next); assert.deepEqual(shown(), []); };
    const accepted = () => answer(200, {token: 'fixture', expires: Date.now() / 1000 + 600});
    const text = (lang, key) => require('../www/locales/' + lang + '.json')[key];
    // The page templates own the elements and their live regions.
    function open(name) {
        for (const id of Object.keys(elements)) delete elements[id];
        for (const [tag, id] of app.ui.pages[name]().matchAll(/<[^>]* id="([^"]+)"[^>]*>/g)) {
            elements[id] = node();
            for (const [, attribute, value] of tag.matchAll(/ ([\w-]+)="([^"]*)"/g))
                elements[id].setAttribute(attribute, value);
        }
    }
    const languages = ['nl', 'de', 'fr', 'zh-Hans', 'en'];
    for (const [at, lang] of languages.entries()) {
        const other = languages[(at + 1) % languages.length];
        for (const [page, key, act] of [
            ['settings', 'web.settings.password_required', () => app.toggleAuth()],
            ['setup', 'web.setup.mismatch', () => {
                elements['setup-password'].value = 'one';
                elements['setup-confirm'].value = 'two';
                app.setup(true);
            }]
        ]) {
            await app.i18n.load(lang);
            open(page);
            reply = () => assert.fail('no request without a usable password');
            act();
            assert.deepEqual(shown(), [text(lang, key)]);
            await app.i18n.load(other);
            assert.deepEqual(shown(), [text(other, key)], key + ' keeps ' + lang);
            clear();
        }

        // A change that worked is a status next to the button, never an alert.
        await app.i18n.load(lang);
        open('settings');
        elements['new-password'].value = 'example';
        reply = accepted;
        await app.changePassword();
        assert.deepEqual(shown(), []);
        const result = elements['auth-result'];
        assert.equal(result.getAttribute('role'), 'status');
        assert.equal(result.textContent, text(lang, 'web.settings.password_changed'));
        await app.i18n.load(other);
        assert.equal(result.textContent, text(other, 'web.settings.password_changed'));

        // The next attempt drops it for good, whatever its outcome.
        reply = () => {
            assert.equal(result.textContent, '');
            return answer(503, {outcome: 'rejected', message: 'Access unchanged'});
        };
        await app.changePassword();
        await app.i18n.load(lang);
        assert.equal(result.textContent, '');
        assert.deepEqual(shown(), ['Access unchanged']);
        clear();
    }
    // Settings can close, and open again, before the reply arrives. The new
    // page shows no result of the earlier change, also after a switch. A
    // saved change is no error, and a failed one is reported on any page.
    const refused = () => answer(503, {outcome: 'rejected', message: 'Access unchanged'});
    for (const [from, pages, outcome, alerts] of [
        ['settings', ['about'], accepted, []],
        ['settings', ['about', 'settings'], accepted, []],
        ['settings', ['about', 'settings'], refused, ['Access unchanged']],
        ['setup', ['about', 'settings'], accepted, []],
        ['setup', ['about', 'settings'], refused, ['Access unchanged']]
    ]) {
        await app.i18n.load('de');
        open(from);
        reply = () => { pages.forEach(open); return outcome(); };
        if (from === 'setup') {
            elements['setup-password'].value = elements['setup-confirm'].value = 'example';
            await app.setup(true);
        } else {
            elements['new-password'].value = 'example';
            await app.changePassword();
        }
        await app.i18n.load('fr');
        assert.deepEqual(shown(), alerts);
        clear();
        if (pages.at(-1) !== 'settings') continue;
        const line = elements['auth-result'];
        assert.equal(line.textContent, '', from + ' confirms on a new Settings page');

        // A change made on the new page still gets its own confirmation.
        elements['new-password'].value = 'example';
        reply = accepted;
        await app.changePassword();
        assert.equal(line.textContent, text('fr', 'web.settings.password_changed'));
    }

    // Dismiss returns to what was used before, or to the page if that is gone.
    let inPage = 0;
    elements.content = {focus() { inPage++; }};
    elements['connection-link'] = {focus() { inPage += 10; }};
    const dismiss = {id: 'error-dismiss'};
    for (const [last, focused, page] of [[next, next, 0],
        [{id: 'gone', focus() {}}, dismiss, 1],
        [{id: 'hidden by an outage', focus() {}}, dismiss, 11]]) {
        elements.content.hidden = page === 11;
        app.ui.newError = false;
        app.ui.showError('Fixture');
        app.ui.clearError(last);
        assert.deepEqual(shown(), ['Fixture']);
        client.document.activeElement = dismiss;
        press(dismiss);
        assert.deepEqual(shown(), []);
        assert.equal(client.document.activeElement, focused);
        assert.equal(inPage, page);
    }
}
passwordMessages().catch(error => { console.error(error); process.exitCode = 1; });
