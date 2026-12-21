// SPDX-License-Identifier: MPL-2.0
// Only the isolated HTTPS fixture links the recording restart substitute.
'use strict';
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

module.exports = async function checkRestart(root, request, web, password, cycle) {
    const file = name => path.join(root, name);
    const lock = file('tmp/deneb-maintenance.lock');
    const pending = file('tmp/deneb-cluster-print-job.json');
    const log = file('simulated-restarts');
    const route = '/api/v1/deneb/admin/restart';
    const login = async () => {
        const response = await request(true, '/api/v1/deneb/auth', 'POST', password, web);
        assert.equal(response.status, 200);
        return JSON.parse(response.data).token;
    };
    let token = await login();
    const send = (method, value, session = token, tls = true) =>
        request(tls, route, method, value, {...web, 'Content-Type': 'text/plain',
            ...(session && {Authorization: 'Bearer ' + session})});
    const prepare = async () => {
        const reply = await send('POST', 'prepare');
        assert.equal(reply.status, 200, reply.data);
        const offer = JSON.parse(reply.data);
        assert.match(offer.confirm, /^[0-9a-f]{32}$/);
        assert.equal(offer.expires, 15);
        return offer.confirm;
    };
    const spent = async value => {
        const reply = await send('PUT', value);
        assert.equal(reply.status, 409);
        assert.equal(JSON.parse(reply.data).outcome, 'expired');
    };
    for (const tls of [false, null])
        assert.equal((await send('POST', 'prepare', token, tls)).status, 403);
    assert.equal((await send('POST', 'prepare', '')).status, 401);
    for (const invalid of ['prepare\n', 'prepare\0', 'restart'])
        assert.equal((await send('POST', invalid)).status, 400);
    fs.writeFileSync(file('short-random-read'), '');
    assert.equal((await send('POST', 'prepare')).status, 503);
    const first = await prepare();
    const second = await prepare();
    await spent(first);
    await spent(second);
    const bound = await prepare();
    assert.equal((await send('PUT', bound, await login())).status, 409);
    await spent(bound);
    const clock = file('restart-clock-ms');
    const delayedPrepare = async () => {
        fs.writeFileSync(clock, '100000');
        fs.writeFileSync(file('cold-reply-ms'), '100900');
        const offer = await prepare();
        assert.equal(fs.readFileSync(clock, 'utf8'), '100900');
        return offer;
    };
    const current = await delayedPrepare();
    fs.writeFileSync(clock, '115899');
    assert.equal((await send('PUT', current)).status, 200);
    assert.equal(fs.readFileSync(log, 'utf8'), 'accepted\n');
    fs.unlinkSync(log);
    await cycle(true);
    token = await login();
    const expired = await delayedPrepare();
    fs.writeFileSync(clock, '115900');
    await spent(expired);
    fs.unlinkSync(clock);
    for (const cause of ['cold-busy', 'cold-lost', 'fail-worker-start']) {
        const offer = await prepare();
        fs.writeFileSync(file(cause), '');
        const refused = await send('PUT', offer);
        assert.equal(refused.status, cause === 'fail-worker-start' ? 503 : 409);
        assert.equal(JSON.parse(refused.data).outcome, 'rejected');
        await spent(offer);
    }
    for (const target of [lock, pending + '.lock']) {
        const offer = await prepare();
        const fd = fs.openSync(target, 'a', 0o600);
        try {
            assert.equal(spawnSync('flock', ['-sn', '3'],
                {stdio: ['ignore', 'ignore', 'ignore', fd]}).status, 0);
            assert.equal((await send('PUT', offer)).status, 409);
            assert.equal((await send('POST', 'prepare')).status, 409);
        } finally { fs.closeSync(fd); }
    }
    const queued = await prepare();
    fs.writeFileSync(pending, 'corrupt');
    assert.equal((await send('PUT', queued)).status, 409);
    fs.unlinkSync(pending);
    const hidden = await prepare();
    const pages = file('www/deneb');
    fs.renameSync(pages, pages + '.hidden');
    assert.equal((await send('PUT', hidden)).status, 409);
    assert.equal((await send('POST', 'prepare')).status, 409);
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
        const context = vm.createContext({
            performance: {now: () => now},
            Date: class extends Date { static now() { return now + wallOffset; } },
            document: {addEventListener() {}, getElementById: id => fields[id]},
            window: {location: {hash: '#/settings', protocol: 'https:'}, AbortController, setTimeout, clearTimeout},
            localStorage: {getItem: key => key === 'deneb_token' ? token : null},
            confirm(text) {
                assert.match(text, /Restart the printer/);
                now += decisionMs;
                // Step wall time back at expiry and forward just before it.
                if (agree) wallOffset += decisionMs === 15000 ? -1000 : 1000;
                return agree;
            },
            async fetch(url, {method, headers, body}) {
                if (url === route) calls.push(method);
                const reply = await request(true, url, method, body, {...web, ...headers});
                if (url === route && method === 'POST') now += 900;
                if (method === 'PUT' && result === 'lost') throw Error('reply lost');
                return {status: reply.status, ok: reply.status === 200, json: async () => JSON.parse(reply.data)};
            }
        });
        for (const name of ['api', 'ui', 'app', 'i18n'])
            vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + name + '.js'), 'utf8'), context);
        const {Deneb} = context;
        Deneb.i18n.strings = require('../www/locales/en.json');
        Deneb.ui.currentPage = 'settings';
        for (const [, id] of Deneb.ui.pages.settings().matchAll(/id="([^"]+)"/g))
            fields[id] = {setAttribute() {}};
        const button = fields['restart-button'];
        await Deneb.loadSettings();
        assert.equal(fields['restart-card'].hidden, false);
        for (const unsafe of [{connected: false}, {bed_temp_missing: true}, {nozzle_temp_set: 200},
            {manual_action_allowed: false}, {has_error: true}, {status: 'printing'}]) {
            Deneb.ui.updateStatus({...idle, ...unsafe});
            assert.equal(button.disabled, true);
            await Deneb.restartPrinter();
        }
        assert.deepEqual(calls, []);
        if (result === 'accepted') {
            const temperature = {current: 50, target: 0};
            Deneb.ui.updateStatus({...idle, bed: {temperature},
                heads: [{extruders: [{hotend: {temperature}}]}]});
            assert.equal(button.disabled, false);
            fs.writeFileSync(file('cold-busy'), '');
            await Deneb.restartPrinter();
            assert.deepEqual(calls.splice(0), ['POST']);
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
        Deneb.ui.updateStatus(idle);
        assert.equal(button.disabled, false);
        await Deneb.restartPrinter();
        assert.deepEqual(calls, ['POST']);
        agree = true;
        await Deneb.restartPrinter();
        assert.deepEqual(calls, ['POST', 'POST'], 'do not send at the deadline');
        decisionMs = 14999;
        if (result === 'uncertain') fs.writeFileSync(file('restart-uncertain'), '');
        await Promise.all([Deneb.restartPrinter(), Deneb.restartPrinter()]);
        assert.match(fields['restart-result'].textContent,
            result === 'accepted' ? /Restart requested/ : /Do not retry/);
        Deneb.ui.updateStatus(idle);
        assert.equal(button.disabled, true);
        await Deneb.restartPrinter();
        assert.deepEqual(calls, ['POST', 'POST', 'POST', 'PUT']);
        assert.equal(fs.readFileSync(log, 'utf8'), 'accepted\n');
        fs.unlinkSync(log);
        assert.equal((await send('POST', 'prepare')).status, 409);
        await cycle(false);
        token = await login();
        assert.equal((await send('POST', 'prepare')).status, 409, 'API restart must preserve exclusion');
        await cycle(true);
        token = await login();
    }
};
