// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {withFileSync} = require('./service_fixture.cjs');

// Exercise the installed route with the fixture's Web password enabled.
module.exports = async function checkActivity(root, request, web, session) {
    const url = '/api/v1/deneb/admin/activity';
    const file = path.join(root, 'deneb-remote.activity');
    async function read() {
        const reply = await request(true, url, 'GET', '', session);
        assert.equal(reply.status, 200);
        assert.match(reply.headers['cache-control'], /no-store/);
        const body = JSON.parse(reply.data);
        assert.deepEqual(Object.keys(body), ['events']);
        return body.events.map(({age_seconds, ...event}) => {
            assert.ok(Number.isSafeInteger(age_seconds) && age_seconds >= 0);
            return event;
        });
    }

    // Start a fresh record so a rotation cannot split these six attempts.
    fs.renameSync(file, file + '.saved');
    assert.deepEqual(await read(), []);
    assert.throws(() => fs.readFileSync(file), {code: 'ENOENT'});

    const put = (route, data) => request(true, route, 'PUT', data, web);
    assert.equal((await put('/api/v1/print_job/state', 'invalid')).status, 401);
    assert.equal((await request(true, '/api/v1/printer/validate_header', 'POST', 'private', web)).status, 401);
    assert.equal((await put('/api/v1/print_job/state', 'private')).status, 401);
    // The cluster and settings requests reach their handlers but fail validation.
    assert.equal((await request(true, '/cluster-api/v1/print_jobs/private.gcode', 'DELETE')).status, 409);
    assert.equal((await request(true, '/api/v1/deneb/admin/jog', 'POST', 'invalid',
        {...web, ...session, 'Content-Type': 'text/plain'})).status, 400);
    assert.equal((await put('/api/v1/deneb/admin/wifi', 'private network')).status, 401);

    const before = fs.readFileSync(file);
    for (const headers of [{}, {Authorization: 'Bearer invalid'}]) {
        const denied = await request(true, url, 'GET', '', headers);
        assert.equal(denied.status, 401);
        assert.doesNotMatch(denied.data, /events|private/);
    }
    assert.deepEqual(await read(), [
        {group: 'settings', method: 'PUT', denied: true},
        {group: 'settings', method: 'POST', denied: false},
        {group: 'cluster', method: 'DELETE', denied: false},
        {group: 'job', method: 'PUT', denied: true},
        {group: 'printer', method: 'POST', denied: true}
    ]);
    // Append the malformed entry to the exact history we verified.
    withFileSync(file, fs.constants.O_RDWR | fs.constants.O_APPEND | fs.constants.O_NOFOLLOW, fd => {
        assert.deepEqual(fs.readFileSync(fd), before);
        fs.appendFileSync(fd, '0 routed printer put private data'.padEnd(63) + '\n');
    });
    assert.deepEqual(await read(), []);
    fs.renameSync(file + '.saved', file);
};
