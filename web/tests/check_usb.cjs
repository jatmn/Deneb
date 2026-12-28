// SPDX-License-Identifier: MPL-2.0
// Exercises the installed proxy, API and worker with the fixture media owner.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {expectJson, expectReplies, inject} = require('./service_fixture.cjs');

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
    const copy = () => save(selection);
    const calls = file('usb-calls');
    const supply = (code, body = '') => fs.writeFileSync(file('usb-reply'),
        Buffer.concat([Buffer.from([code]), Buffer.from(body)]));
    function serve(action, code, body) {
        supply(code, body);
        return action();
    }
    const expect = (response, status, value) =>
        assert.deepEqual(expectJson(response, status, response.data), value);
    const busy = {outcome: 'rejected', reason: 'busy'};
    const unknown = {outcome: 'unknown'};
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-list\n0\n\n');
    fs.unlinkSync(calls);
    fs.writeFileSync(file('usb-test'), '');
    await expectReplies(403, tls => send('PUT', selection, tls), [false, null]);
    assert.equal((await request(true, route, 'POST', '0\n', session)).status, 400);
    assert.equal((await request(true, route + '?file=secret', 'PUT', selection,
        {...session, 'Content-Type': 'text/plain'})).status, 400);
    await expectReplies(400, list, ['0', '1\n', '08\n', '100000\n', '-8\n', '0\n/root', '8\nA/',
        '0\nA//B', '0\nA\\B', '0\n.\n', '0\nA/.hidden', '0\nA/../B', '0\nA\0B',
        '0\nA\nB', '0\n' + 'é'.repeat(64), Buffer.from([48, 10, 0xc3, 0x80, 0x80])]);
    await expectReplies(400, save, [id + '\n', id + '\n../x.gcode', id + '\nnetwork.txt', selection + '\n',
        id.toUpperCase() + '\nx.gcode', id.slice(1) + '\nx.gcode']);
    for (const cause of ['usb-busy', 'usb-lost']) {
        expect(await inject(root, cause, copy), 409, busy);
    }
    assert.equal((await inject(root, 'fail-worker-start', copy)).status, 503);
    assert.equal(fs.existsSync(calls), false);

    // The preflight has a single literal request. It cannot take a path,
    // run through the save action, or return a file name to the client.
    async function preflight(action, suffixes, expected) {
        await expectReplies(403, tls => send('POST', action, tls), [false, null]);
        assert.equal((await save(action)).status, 400);
        await expectReplies(400, suffix => list(action + suffix), suffixes);
        assert.equal(fs.existsSync(calls), false);
        expect(await serve(() => list(action), 0, JSON.stringify(expected)), 200, expected);
        assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-' + action + '\n' + action + '\n');
    }
    async function malformed(action, bodies) {
        for (const bad of bodies) expect(await serve(action, 0, bad), 503, unknown);
    }
    async function refusals(action, unexpected) {
        expect(await serve(action, 2), 409, {outcome: 'rejected', reason: 'absent'});
        expect(await serve(action, 3), 409, busy);
        expect(await serve(action, unexpected), 503, unknown);
    }
    async function stalled(action, competing) {
        const stuck = inject(root, 'usb-timeout', action);
        await until(() => !fs.existsSync(file('usb-timeout')), 'USB owner did not start');
        assert.equal((await request(true, '/api/v1/printer')).status, 200);
        assert.equal((await competing()).status, 503);
        expect(await stuck, 503, unknown);
    }
    const scan = () => list('updates');
    const report = {signed: 1, bad_signature: 2, wrong_board: 3, stock: 4, raw: 5, legacy: 113};
    const text = JSON.stringify(report);
    await preflight('updates', ['\n', '\nx', '\0x'], report);
    await malformed(scan, [text.slice(0, -1), text + '\0', text.replace('113', '114'),
        text.replace('113', '01'), text.replace('113', '-1'), text.replace('113', '1.0'),
        JSON.stringify({...report, name: 'secret'}), '{"files":[],"more":false}']);
    await refusals(scan, 5);
    supply(0, text);
    await stalled(scan, scan);
    expect(await scan(), 200, report);

    // A signed image has exactly one version verdict. Keep the original
    // six-counter action independent, including on a mixed installation.
    const versions = () => list('versions');
    fs.unlinkSync(calls);
    const counts = {...report, signed: 4, legacy: 110, newer: 1, same: 1, older: 1, unordered: 1};
    const verdicts = JSON.stringify(counts);
    await preflight('versions', ['\n', '\nfile', '\0x', ' '], counts);
    expect(await scan(), 503, unknown);
    for (const signed of [0, 128]) {
        const limit = {signed, bad_signature: 0, wrong_board: 0, stock: 0, raw: 0, legacy: 0,
            newer: 0, same: signed, older: 0, unordered: 0};
        expect(await serve(versions, 0, JSON.stringify(limit)), 200, limit);
    }
    await malformed(versions, [text, verdicts + '\n', verdicts + '\0', verdicts.replace('110', '111'),
        verdicts.replace('"older":1', '"older":01'), verdicts.replace('"same":1', '"same":-1'),
        verdicts.replace('"newer":1,"same":1', '"same":1,"newer":1'),
        JSON.stringify({...counts, unordered: 0}), JSON.stringify({...counts, newer: 2}),
        JSON.stringify({...counts, path: 'secret'})]);
    await refusals(versions, 4);
    expect(await serve(versions, 2, verdicts), 503, unknown);
    const otherMarkers = ['usr/share/deneb/usb-updates', 'usr/share/deneb/usb-jobs'];
    const unranked = {...counts, newer: 0, same: 0, older: 0, unordered: 4};
    supply(0, JSON.stringify(unranked));
    for (const name of otherMarkers) fs.unlinkSync(file(name));
    assert.equal((await scan()).status, 403);
    expect(await versions(), 200, unranked);
    for (const name of otherMarkers) fs.writeFileSync(file(name), '');

    const empty = {files: [], more: false};
    expect(await serve(() => list('99992\n' + 'é'.repeat(63) + 'x'), 0, JSON.stringify(empty)), 200, empty);
    const files = [{name, bytes: 123, id}, ...Array.from({length: 7}, (_, i) => ({name: 'dir' + i, folder: true}))];
    const page = {files, more: true};
    expect(await serve(() => list('8\n' + folder), 0, JSON.stringify(page)), 200, page);
    await malformed(() => list('0\n'), ['{}', 'x'.repeat(4096), '{"files":[],"more":false}\0', '{"files":[',
        JSON.stringify({files: [...files, files[0]], more: false}),
        JSON.stringify({files: [{name: 'network.txt', bytes: 12, id}], more: false}),
        JSON.stringify({files: [{name: '../', folder: true}], more: false})]);
    for (const [i, reason] of ['absent', 'busy', 'changed', 'exists', 'space', 'size'].entries()) {
        expect(await serve(copy, i + 2), 409, {outcome: 'rejected', reason});
    }
    const saved = {saved: true, name: '模型 "test".gcode'};
    for (const [exit, reply] of [[1, ''], [8, ''], [0, ''], [0, '{"saved":true,"name":"other.gcode"}'],
        [5, JSON.stringify(saved)]]) {
        expect(await serve(copy, exit, reply), 503, unknown);
    }

    // The event loop must still serve status while a save is stuck.
    fs.unlinkSync(calls);
    supply(0, JSON.stringify(saved));
    fs.writeFileSync(file('usb-partial'), '');
    await stalled(copy, () => list('0\n'));
    assert.equal(fs.existsSync(file('usb-partial')), false);
    assert.equal(fs.readFileSync(calls, 'utf8'), '--web-usb-save\n' + selection + '\n');
    for (const name of ['usb-timeout', 'usb-ignore']) fs.writeFileSync(file(name), '');
    expect(await copy(), 503, unknown);
    expect(await copy(), 200, saved);
    // Every admitted copy kept the queue from its idle reply onward, so
    // no saved print started between that reply and the copy.
    assert.equal(fs.existsSync(file('usb-print-started')), false);
    fs.unlinkSync(file('usb-test'));
};
