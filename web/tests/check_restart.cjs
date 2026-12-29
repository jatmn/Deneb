// SPDX-License-Identifier: MPL-2.0
// Only the isolated HTTPS fixture links the recording restart substitute.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {expectFields, expectJson, expectReplies, expectStatus, expectOutcome,
    consumeText, inject, primeRequest, afterUnlink} = require('./service_fixture.cjs');
const loadScripts = require('./load_scripts.cjs');
const {expectMatch, expectNow, expectSettled, expectSequence} = loadScripts;

module.exports = async function checkRestart(root, request, web, password, cycle, withLock) {
    const file = name => path.join(root, name);
    const lock = file('tmp/deneb-maintenance.lock');
    const pending = file('tmp/deneb-cluster-print-job.json');
    const log = file('simulated-restarts');
    const route = '/api/v1/deneb/admin/restart';
    const login = async restart => {
        if (restart) await restart();
        return expectJson(await request(true, '/api/v1/deneb/auth', 'POST', password, web), 200).token;
    };
    let token = await login();
    const send = (method, value, session = token, tls = true) =>
        request(tls, route, method, value, {...web, 'Content-Type': 'text/plain',
            ...(session && {Authorization: 'Bearer ' + session})});
    const ask = () => send('POST', 'prepare');
    const prepare = async () => {
        const offer = expectJson(await ask(), 200, r => r.data);
        assert.match(offer.confirm, /^[0-9a-f]{32}$/);
        return expectFields(offer, {expires: 15}).confirm;
    };
    const spent = async value => {
        expectOutcome(await send('PUT', value), 409, 'expired');
    };
    await expectReplies(403, tls => send('POST', 'prepare', token, tls), [false, null]);
    expectStatus(await send('POST', 'prepare', ''), 401);
    await expectReplies(400, invalid => send('POST', invalid), ['prepare\n', 'prepare\0', 'restart']);
    expectStatus(await inject(root, 'short-random-read', ask), 503);
    const first = await prepare();
    const second = await prepare();
    for (const offer of [first, second]) await spent(offer);
    const bound = await prepare();
    expectStatus(await send('PUT', bound, await login()), 409);
    await spent(bound);
    const clock = file('restart-clock-ms');
    const delayedPrepare = async () => {
        fs.writeFileSync(clock, '100000');
        fs.writeFileSync(file('cold-reply-ms'), '100900');
        return expectSettled(await prepare(), () => fs.readFileSync(clock, 'utf8'), '100900');
    };
    const current = await delayedPrepare();
    expectStatus(await primeRequest(clock, '115899', () => send('PUT', current)), 200);
    consumeText(log, 'accepted\n');
    token = await login(() => cycle(true));
    const expired = await delayedPrepare();
    await primeRequest(clock, '115900', () => spent(expired));
    fs.unlinkSync(clock);
    for (const [cause, status] of [['cold-busy', 409], ['cold-lost', 409], ['fail-worker-start', 503]]) {
        const offer = await prepare();
        const refused = expectJson(await inject(root, cause, () => send('PUT', offer)), status, cause);
        assert.equal(refused.outcome, 'rejected', cause);
        await spent(offer);
    }
    for (const target of [lock, pending + '.lock']) {
        const offer = await prepare();
        await withLock(target, '-sn', async () => {
            expectStatus(await send('PUT', offer), 409);
            expectStatus(await ask(), 409);
        });
    }
    const queued = await prepare();
    expectStatus(await primeRequest(pending, 'corrupt', () => send('PUT', queued)), 409);
    const hidden = await afterUnlink(pending, prepare);
    const pages = file('www/deneb');
    fs.renameSync(pages, pages + '.hidden');
    expectStatus(await send('PUT', hidden), 409);
    expectStatus(await ask(), 409);
    fs.renameSync(pages + '.hidden', pages);
    assert.equal(fs.existsSync(log), false);

    // Both 49.96 and 50.04 arrive as 50.0. Only CHECK_COLD can distinguish them.
    const idle = {connected: true, manual_action_allowed: true, status: 'idle',
        nozzle_temp_cur: 50, nozzle_temp_set: 0, bed_temp_cur: 50, bed_temp_set: 0};
    for (const result of ['accepted', 'uncertain', 'lost']) {
        const fields = {'status-dot': {}};
        const calls = [];
        let agree = false;
        let now = 100000;
        let wallOffset = 0;
        let decisionMs = 15000;
        const context = {
            ...loadScripts.servicePage(fields, () => token, request, web, (url, method) => {
                if (url === route) calls.push(method);
            }, (url, method) => {
                if (url === route && method === 'POST') now += 900;
                if (method === 'PUT' && result === 'lost') throw Error('reply lost');
            }),
            performance: {now: () => now},
            Date: class extends Date { static now() { return now + wallOffset; } },
            window: {location: {hash: '#/settings', protocol: 'https:'}, AbortController, setTimeout, clearTimeout},
            confirm(text) {
                assert.match(text, /Restart the printer/);
                now += decisionMs;
                // Step wall time back at expiry and forward just before it.
                if (agree) wallOffset += decisionMs === 15000 ? -1000 : 1000;
                return agree;
            }
        };
        const Deneb = loadScripts(context, 'api', 'ui', 'app', 'i18n');
        Deneb.i18n.strings = require('../www/locales/en.json');
        Deneb.ui.currentPage = 'settings';
        loadScripts.mountPage(fields, Deneb.ui.pages.settings(), () => ({setAttribute() {}}), id => id !== 'status-dot');
        const button = fields['restart-button'];
        expectSettled(await Deneb.loadSettings(), () => fields['restart-card'].hidden, false);
        for (const unsafe of [{connected: false}, {bed_temp_missing: true}, {nozzle_temp_set: 200},
            {manual_action_allowed: false}, {has_error: true}, {status: 'printing'}]) {
            expectNow(() => Deneb.ui.updateStatus({...idle, ...unsafe}), () => button.disabled, true);
            await Deneb.restartPrinter();
        }
        assert.deepEqual(calls, []);
        if (result === 'accepted') {
            const temperature = {current: 50, target: 0};
            expectNow(() => Deneb.ui.updateStatus({...idle, bed: {temperature},
                heads: [{extruders: [{hotend: {temperature}}]}]}), () => button.disabled, false);
            expectSequence(await inject(root, 'cold-busy', () => Deneb.restartPrinter()), () => calls.splice(0), ['POST']);
            assert.match(fields['restart-result'].textContent, /Restart refused/);

            const confirm = context.confirm;
            context.confirm = () => {
                fs.writeFileSync(file('cold-busy'), '');
                return true;
            };
            await Deneb.restartPrinter();
            context.confirm = confirm;
            assert.deepEqual(calls.splice(0), ['POST', 'PUT']);
            assert.match(fields['restart-result'].textContent, /Restart refused/);
            assert.equal(fs.existsSync(log), false);
        }
        expectNow(() => Deneb.ui.updateStatus(idle), () => button.disabled, false);
        expectSequence(await Deneb.restartPrinter(), () => calls, ['POST']);
        agree = true;
        expectSequence(await Deneb.restartPrinter(), () => calls, ['POST', 'POST'], 'do not send at the deadline');
        decisionMs = 14999;
        if (result === 'uncertain') fs.writeFileSync(file('restart-uncertain'), '');
        expectMatch(await Promise.all([Deneb.restartPrinter(), Deneb.restartPrinter()]),
            () => fields['restart-result'].textContent, result === 'accepted' ? /Restart requested/ : /Do not retry/);
        expectNow(() => Deneb.ui.updateStatus(idle), () => button.disabled, true);
        expectSequence(await Deneb.restartPrinter(), () => calls, ['POST', 'POST', 'POST', 'PUT']);
        consumeText(log, 'accepted\n');
        expectStatus(await ask(), 409);
        token = await login(() => cycle(false));
        expectStatus(await ask(), 409, 'API restart must preserve exclusion');
        token = await login(() => cycle(true));
    }
};
