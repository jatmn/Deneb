// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { spawn, spawnSync } = require('node:child_process');
const { once } = require('node:events');
const { setTimeout: delay } = require('node:timers/promises');

const cwd = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-preview-'));
const socketPath = path.join(cwd, 'preview.sock');
const executable = process.argv[2];

function request(method, url, headers = {}, body = '') {
    return new Promise((resolve, reject) => {
        const req = http.request({socketPath, method, path: url, headers, agent: false}, res => {
            resolve(res.statusCode);
            res.destroy();
        });
        req.on('error', reject);
        req.end(body);
    });
}

async function test() {
    let child;
    try {
        fs.mkdirSync(path.join(cwd, 'tmp'));
        assert.equal(spawnSync(executable, ['--pair'], {cwd}).status, 2);
        child = spawn(executable, [], {cwd, stdio: 'inherit'});
        for (let i = 0; i < 100 && !fs.existsSync(socketPath); i++) await delay(20);
        for (const url of ['/api/v1/printer', '/api/v1/deneb/version', '/api/v1/deneb/events'])
            assert.equal(await request('GET', url), 200, url);
        for (const url of ['/api/v1/deneb/settings', '/api/v1/printer/status', '/cluster-api/v1/print_jobs'])
            assert.equal(await request('GET', url), 404, url);
        for (const method of ['PUT', 'DELETE', 'POST'])
            assert.equal(await request(method, '/api/v1/print_job', {'Content-Length': 2}, '{}'), 405);
        const body = '--test--\r\n';
        assert.equal(await request('POST', '/api/v1/print_job', {
            'Content-Length': body.length,
            'Content-Type': 'multipart/form-data; boundary=test'
        }, body), 405);
        assert.deepEqual(fs.readdirSync(path.join(cwd, 'tmp')), []);
        assert(!fs.existsSync(path.join(cwd, 'pair')));
    } finally {
        if (child && child.exitCode === null && child.signalCode === null) {
            const exit = once(child, 'exit');
            child.kill();
            await exit;
        }
        fs.rmSync(cwd, {recursive: true, force: true});
    }
}
test().catch(err => { console.error(err); process.exitCode = 1; });
