// SPDX-License-Identifier: MPL-2.0
// Exercises the installed proxy, API and worker with the fixture media owner.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

module.exports = async function checkUsb(root, request, session, until) {
    const file = name => path.join(root, name);
    const route = '/api/v1/deneb/admin/usb';
    const send = (method, body, tls = true) => request(tls, route, method, body,
        {...session, 'Content-Type': 'text/plain'});
    const list = folder => send('POST', folder);
    const save = selection => send('PUT', selection);
    const id = 'b3'.repeat(32);
    const name = '模型 "test".UFP';
    const folder = 'A/Two $ parts';
    const selection = id + '\n' + folder + '/' + name;
    const calls = file('usb-calls');
    const supply = (code, body = '') => fs.writeFileSync(file('usb-reply'),
        Buffer.concat([Buffer.from([code]), Buffer.from(body)]));
    const expect = (response, status, value) => {
        assert.equal(response.status, status, response.data);
        assert.deepEqual(JSON.parse(response.data), value);
    };
    const busy = {outcome: 'rejected', reason: 'busy'};
    const unknown = {outcome: 'unknown'};
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-list\n0\n\n');
    fs.unlinkSync(calls);
    fs.writeFileSync(file('usb-test'), '');
    for (const tls of [false, null])
        assert.equal((await send('PUT', selection, tls)).status, 403);
    assert.equal((await request(true, route, 'POST', '0\n', session)).status, 400);
    assert.equal((await request(true, route + '?file=secret', 'PUT', selection,
        {...session, 'Content-Type': 'text/plain'})).status, 400);
    for (const value of ['0', '1\n', '08\n', '100000\n', '-8\n', '0\n/root', '8\nA/',
        '0\nA//B', '0\nA\\B', '0\n.\n', '0\nA/.hidden', '0\nA/../B', '0\nA\0B',
        '0\nA\nB', '0\n' + 'é'.repeat(64), Buffer.from([48, 10, 0xc3, 0x80, 0x80])])
        assert.equal((await list(value)).status, 400);
    for (const value of [id + '\n', id + '\n../x.gcode', id + '\nnetwork.txt', selection + '\n',
        id.toUpperCase() + '\nx.gcode', id.slice(1) + '\nx.gcode'])
        assert.equal((await save(value)).status, 400);
    for (const cause of ['usb-busy', 'usb-lost']) {
        fs.writeFileSync(file(cause), '');
        expect(await save(selection), 409, busy);
    }
    fs.writeFileSync(file('fail-worker-start'), '');
    assert.equal((await save(selection)).status, 503);
    assert.equal(fs.existsSync(calls), false);

    // The preflight has a single literal request. It cannot take a path,
    // run through the save action, or return a file name to the client.
    const scan = () => send('POST', 'updates');
    for (const tls of [false, null])
        assert.equal((await send('POST', 'updates', tls)).status, 403);
    assert.equal((await save('updates')).status, 400);
    for (const value of ['updates\n', 'updates\nx', 'updates\0x'])
        assert.equal((await send('POST', value)).status, 400);
    assert.equal(fs.existsSync(calls), false);
    const report = {signed: 1, bad_signature: 2, wrong_board: 3, stock: 4, raw: 5, legacy: 113};
    const text = JSON.stringify(report);
    supply(0, text);
    expect(await scan(), 200, report);
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-updates\nupdates\n');
    for (const bad of [text.slice(0, -1), text + '\0', text.replace('113', '114'),
        text.replace('113', '01'), text.replace('113', '-1'), text.replace('113', '1.0'),
        JSON.stringify({...report, name: 'secret'}), '{"files":[],"more":false}']) {
        supply(0, bad);
        expect(await scan(), 503, unknown);
    }
    supply(2);
    expect(await scan(), 409, {outcome: 'rejected', reason: 'absent'});
    supply(3);
    expect(await scan(), 409, busy);
    supply(5);
    expect(await scan(), 503, unknown);
    supply(0, text);
    fs.writeFileSync(file('usb-timeout'), '');
    const stuck = scan();
    await until(() => !fs.existsSync(file('usb-timeout')), 'USB preflight did not start');
    assert.equal((await request(true, '/api/v1/printer')).status, 200);
    assert.equal((await scan()).status, 503);
    expect(await stuck, 503, unknown);
    expect(await scan(), 200, report);

    // A signed image has exactly one version verdict. Keep the original
    // six-counter action independent, including on a mixed installation.
    const versions = () => send('POST', 'versions');
    fs.unlinkSync(calls);
    for (const tls of [false, null])
        assert.equal((await send('POST', 'versions', tls)).status, 403);
    assert.equal((await save('versions')).status, 400);
    for (const bad of ['versions\n', 'versions\nfile', 'versions\0x', 'versions '])
        assert.equal((await send('POST', bad)).status, 400);
    assert.equal(fs.existsSync(calls), false);
    const counts = {...report, signed: 4, legacy: 110, newer: 1, same: 1, older: 1, unordered: 1};
    const verdicts = JSON.stringify(counts);
    supply(0, verdicts);
    expect(await versions(), 200, counts);
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-versions\nversions\n');
    expect(await scan(), 503, unknown);
    for (const signed of [0, 128]) {
        const limit = {signed, bad_signature: 0, wrong_board: 0, stock: 0, raw: 0, legacy: 0,
            newer: 0, same: signed, older: 0, unordered: 0};
        supply(0, JSON.stringify(limit));
        expect(await versions(), 200, limit);
    }
    for (const bad of [text, verdicts + '\n', verdicts + '\0', verdicts.replace('110', '111'),
        verdicts.replace('"older":1', '"older":01'), verdicts.replace('"same":1', '"same":-1'),
        verdicts.replace('"newer":1,"same":1', '"same":1,"newer":1'),
        JSON.stringify({...counts, unordered: 0}), JSON.stringify({...counts, newer: 2}),
        JSON.stringify({...counts, path: 'secret'})]) {
        supply(0, bad);
        expect(await versions(), 503, unknown);
    }
    supply(2);
    expect(await versions(), 409, {outcome: 'rejected', reason: 'absent'});
    supply(3);
    expect(await versions(), 409, busy);
    supply(4);
    expect(await versions(), 503, unknown);
    supply(2, verdicts);
    expect(await versions(), 503, unknown);
    const unranked = {...counts, newer: 0, same: 0, older: 0, unordered: 4};
    supply(0, JSON.stringify(unranked));
    fs.unlinkSync(file('usr/share/deneb/usb-updates'));
    fs.unlinkSync(file('usr/share/deneb/usb-jobs'));
    assert.equal((await scan()).status, 403);
    expect(await versions(), 200, unranked);
    fs.writeFileSync(file('usr/share/deneb/usb-updates'), '');
    fs.writeFileSync(file('usr/share/deneb/usb-jobs'), '');

    const empty = {files: [], more: false};
    supply(0, JSON.stringify(empty));
    expect(await list('99992\n' + 'é'.repeat(63) + 'x'), 200, empty);
    const files = [{name, bytes: 123, id}, ...Array.from({length: 7}, (_, i) => ({name: 'dir' + i, folder: true}))];
    const page = {files, more: true};
    supply(0, JSON.stringify(page));
    expect(await list('8\n' + folder), 200, page);
    for (const bad of ['{}', 'x'.repeat(4096), '{"files":[],"more":false}\0', '{"files":[',
        JSON.stringify({files: [...files, files[0]], more: false}),
        JSON.stringify({files: [{name: 'network.txt', bytes: 12, id}], more: false}),
        JSON.stringify({files: [{name: '../', folder: true}], more: false})]) {
        supply(0, bad);
        expect(await list('0\n'), 503, unknown);
    }
    for (const [i, reason] of ['absent', 'busy', 'changed', 'exists', 'space', 'size'].entries()) {
        supply(i + 2);
        expect(await save(selection), 409, {outcome: 'rejected', reason});
    }
    const saved = {saved: true, name: '模型 "test".gcode'};
    for (const [exit, reply] of [[1, ''], [8, ''], [0, ''], [0, '{"saved":true,"name":"other.gcode"}'],
        [5, JSON.stringify(saved)]]) {
        supply(exit, reply);
        expect(await save(selection), 503, unknown);
    }

    // The event loop must still serve status while a save is stuck.
    fs.unlinkSync(calls);
    supply(0, JSON.stringify(saved));
    fs.writeFileSync(file('usb-partial'), '');
    fs.writeFileSync(file('usb-timeout'), '');
    const slow = save(selection);
    await until(() => !fs.existsSync(file('usb-timeout')), 'USB owner did not start');
    assert.equal((await request(true, '/api/v1/printer')).status, 200);
    assert.equal((await list('0\n')).status, 503);
    expect(await slow, 503, unknown);
    assert.equal(fs.existsSync(file('usb-partial')), false);
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-save\n' + selection + '\n');
    fs.writeFileSync(file('usb-timeout'), '');
    fs.writeFileSync(file('usb-ignore'), '');
    expect(await save(selection), 503, unknown);
    expect(await save(selection), 200, saved);
    // Every admitted copy kept the queue from its idle reply onward, so
    // no saved print started between that reply and the copy.
    assert.equal(fs.existsSync(file('usb-print-started')), false);
    fs.unlinkSync(file('usb-test'));
};
