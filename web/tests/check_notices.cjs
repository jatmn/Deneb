// SPDX-License-Identifier: MPL-2.0
// Run Jobs' actual browser scripts through the image lighttpd + API fixture.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

module.exports = async function checkNotices(root, request, web, token) {
    const route = '/api/v1/deneb/notices';
    const dismiss = route + '/dismiss';
    const file = name => path.join(root, name);
    const print = file('deneb-print-interrupted');
    const update = file('etc/deneb/update-notice');
    const saveUpdate = old => fs.writeFileSync(update,
        'deneb-update-notice 1\nversion=2.3\nprevious=' + old + '\nend=1\n');
    fs.writeFileSync(file('interrupted'), '');
    fs.writeFileSync(file('etc/deneb/version'), '2.3\n');
    saveUpdate('2.1');
    assert.equal((await request(true, route, 'GET', '', web)).status, 401);
    assert.equal((await request(true, dismiss, 'POST', '{"notice":"update"}', web)).status, 401);

    const fields = {};
    const writes = [];
    let agree = false, question, reads = 0, failRead = false;
    const context = vm.createContext({
        document: {
            addEventListener() {},
            getElementById: id => fields[id],
            createElement: tag => ({tag, setAttribute(key, value) { this[key] = value; }})
        },
        window: {Promise, AbortController, location: {hash: '#/jobs', protocol: 'https:'}},
        setTimeout, clearTimeout,
        localStorage: {getItem: key => key === 'deneb_token' ? token : null},
        confirm(text) { question = text; return agree; },
        async fetch(url, options) {
            const {headers, body, method} = options;
            if (method !== 'GET') writes.push([url, JSON.parse(body)]);
            if (url === route) {
                reads++;
                if (failRead) throw Error('link lost');
            }
            const response = await request(true, url, method, body, {...web, ...headers});
            return {status: response.status, ok: response.status === 200,
                json: async () => JSON.parse(response.data)};
        }
    });
    for (const name of ['api', 'ui', 'network', 'app', 'i18n'])
        vm.runInContext(fs.readFileSync(path.join(__dirname, '../www/js/' + name + '.js'), 'utf8'), context);
    const {Deneb} = context;
    Deneb.i18n.strings = require('../www/locales/en.json');
    for (const [, id] of Deneb.ui.pages.jobs().matchAll(/id="([^"]+)"/g))
        if (!id.startsWith('jobs-') || id === 'jobs-notices') fields[id] = {};
    let card = fields['jobs-notices'];
    const result = fields['notice-result'];
    const rows = [];
    Object.assign(fields['notice-list'], {appendChild(el) { rows.push(el); }});
    Object.defineProperties(fields['notice-list'], {
        firstChild: {get: () => rows[0]}, textContent: {set() { rows.length = 0; }}
    });
    const network = Deneb.network;
    const refresh = () => network.loadNotices(Deneb.api.get('/deneb/config'));
    let delayed;
    const previous = network.loadNotices(new Promise(resolve => { delayed = resolve; }));
    await network.loadNotices({image_admin: false});
    delayed({image_admin: true});
    await previous;
    assert.ok(card.hidden && reads === 0);

    // Jobs entry shares config with uploads. Do not offer to acknowledge
    // an unidentified interruption, even when an update can be dismissed.
    const read = network.loadNotices;
    let first;
    network.loadNotices = settings => (first = read.call(network, settings));
    Deneb.loadJobs();
    network.loadNotices = read;
    await first;
    assert.equal(card.hidden, false);
    assert.deepEqual(rows.map(el => el.tag), ['p', 'p', 'button']);
    assert.match(rows[0].textContent, /interrupted\n.*microSD/);
    assert.match(rows[1].textContent, /2\.1 → 2\.3/);
    // A late response from an earlier visit cannot replace this decision.
    let release;
    const get = Deneb.api.get;
    Deneb.api.get = () => new Promise(resolve => { release = resolve; });
    const stale = network.loadNotices({image_admin: true});
    await new Promise(resolve => setImmediate(resolve));
    Deneb.api.get = get;
    await refresh();
    release({print_interrupted: null, update: null});
    await stale;
    assert.equal(rows.length, 3);
    await rows[2].onclick();
    assert.match(question, /2\.1 → 2\.3/);
    assert.equal(writes.length, 0);
    agree = true;
    saveUpdate('2.2');
    await rows[2].onclick();
    assert.match(result.textContent, /changed/);
    assert.match(rows[1].textContent, /2\.2 → 2\.3/);
    assert.equal(writes.length, 1);
    const oldButton = rows[2];
    await refresh();
    await oldButton.onclick();
    assert.equal(writes.length, 1);
    await rows[2].onclick();
    assert.match(result.textContent, /dismissed/);
    assert.ok(!fs.existsSync(update));
    assert.equal(rows.length, 1);

    const record = 'deneb-print-record 1\nuuid=job\nfile=<part>.gcode\nsource=usb\n' +
        'started_at=1760000000\nupdated_at=1760000300\nprogress_tenths=123\n' +
        'elapsed=300\ntime_total=2000\nhistory=saved\nend=1\n';
    fs.writeFileSync(print, record);
    await refresh();
    assert.match(rows[0].textContent, /<part>\.gcode · 12\.3% · usb\nLast saved/);
    fs.unlinkSync(print);
    await rows[1].onclick();
    assert.match(result.textContent, /changed/);
    assert.ok(!fs.existsSync(file('notice-command')));
    fs.writeFileSync(print, record);
    await refresh();
    fs.writeFileSync(file('lose-dismissal'), '');
    const button = rows[1];
    await Promise.all([button.onclick(), button.onclick()]);
    assert.match(result.textContent, /unconfirmed/);
    assert.equal(writes.length, 4);
    assert.deepEqual(JSON.parse(fs.readFileSync(file('notice-command'))), {review: writes[3][1].review});
    failRead = true;
    await refresh();
    assert.match(result.textContent, /unavailable/);
    assert.equal(rows.length, 0);
    failRead = false;
    await refresh();
    await rows[1].onclick();
    assert.match(result.textContent, /dismissed/);
    assert.equal(rows.length, 0);
    assert.equal(writes.length, 5);
    for (const [url, body] of writes) {
        assert.equal(url, dismiss);
        assert.match(body.review, /^[a-f0-9]{64}$/);
    }
    await refresh();
    assert.ok(card.hidden);
    // Reopening Jobs replaces the card while the old status is still live.
    card = fields['jobs-notices'] = {};
    await refresh();
    assert.ok(card.hidden, 'a new card must not offer the same dismissal');
    // A pre-dismissal status frame can arrive after the command reply.
    fs.writeFileSync(file('queued-interruption'), '');
    await refresh();
    assert.ok(card.hidden, 'a queued frame must not restore the dismissed record');
    fs.unlinkSync(print);
    await refresh();
    assert.ok(card.hidden, 'the dismissed record is gone but status is still catching up');
    saveUpdate('2.2');
    await refresh();
    assert.deepEqual(rows.map(el => el.tag), ['p', 'button']);
    assert.match(rows[0].textContent, /2\.2 → 2\.3/);
    fs.unlinkSync(update);

    // A new interruption can arrive between reads without an intervening clear.
    fs.writeFileSync(print, record.replace('<part>', 'next'));
    await refresh();
    assert.match(rows[0].textContent, /next\.gcode/);
    assert.equal(writes.length, 5);
    await rows[1].onclick();
    assert.equal(writes.length, 6);

    // The service clears the flag and reports another interruption before
    // Jobs reads again. Even an unreadable replacement must be shown.
    fs.unlinkSync(file('interrupted'));
    fs.unlinkSync(print);
    fs.unlinkSync(file('queued-interruption'));
    fs.writeFileSync(file('next-interruption'), '');
    fs.writeFileSync(file('interrupted'), '');
    await refresh();
    assert.deepEqual(rows.map(el => el.tag), ['p']);
    assert.match(rows[0].textContent, /interrupted\n.*microSD/);
    assert.equal(writes.length, 6);

    // An observed clear also retires the dismissal, even if the fixture
    // reuses the same status timestamp.
    fs.unlinkSync(file('next-interruption'));
    fs.writeFileSync(print, record);
    await refresh();
    await rows[1].onclick();
    assert.equal(writes.length, 7);
    fs.unlinkSync(file('interrupted'));
    await refresh();
    assert.ok(card.hidden);
    fs.unlinkSync(print);
    fs.writeFileSync(file('interrupted'), '');
    await refresh();
    assert.deepEqual(rows.map(el => el.tag), ['p']);
    assert.match(rows[0].textContent, /interrupted\n.*microSD/);
    assert.equal(writes.length, 7);
    fs.unlinkSync(file('interrupted'));
};
