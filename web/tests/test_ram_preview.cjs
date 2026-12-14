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
        fs.writeFileSync(path.join(cwd, 'openwrt_release'), "DISTRIB_RELEASE='25.12.6'\n");
        fs.mkdirSync(path.join(cwd, 'etc/init.d'), {recursive: true});
        fs.writeFileSync(path.join(cwd, 'etc/init.d/deneb-web'), `#!/bin/sh
set -eu
case "$1" in
    running) test -e active ;;
    start) echo start >> transitions; touch active ;;
    stop) echo stop >> transitions; rm active ;;
    *) exit 2 ;;
esac
`, {mode: 0o700});
        for (const state of ['on', 'off'])
            assert.equal(spawnSync(process.argv[3], [state], {cwd}).status, 0);
        assert.equal(fs.readFileSync(path.join(cwd, 'transitions'), 'utf8'), 'start\nstop\n');
        fs.mkdirSync(path.join(cwd, 'locales'));
        fs.copyFileSync(path.resolve(__dirname, '../www/locales/en.json'), path.join(cwd, 'locales/en.json'));
        assert.equal(spawnSync(executable, ['--pair'], {cwd}).status, 2);
        child = spawn(executable, [], {cwd, stdio: 'inherit'});
        for (let i = 0; i < 100 && !fs.existsSync(socketPath); i++) await delay(20);
        const response = await new Promise((resolve, reject) =>
            http.get({socketPath, path:'/api/v1/deneb/version', agent:false}, resolve).on('error', reject));
        let payload = '';
        for await (const chunk of response) payload += chunk;
        const version = JSON.parse(payload);
        assert.ok(version.deneb_version);
        assert.match(version.image_platform, /^OpenWrt 25\.12\.6 {2}\/ {2}Linux [0-9.]+$/);
        for (const url of ['/api/v1/printer', '/api/v1/deneb/version', '/api/v1/deneb/locale/en', '/api/v1/deneb/events'])
            assert.equal(await request('GET', url), 200, url);
        for (const url of ['/api/v1/deneb/settings', '/api/v1/printer/status',
            '/cluster-api/v1/print_jobs', '/api/v1/deneb/print_jobs'])
            assert.equal(await request('GET', url), 404, url);
        for (const method of ['PUT', 'DELETE', 'POST'])
            assert.equal(await request(method, '/api/v1/print_job', {'Content-Length': 2}, '{}'), 405);
        const body = '--test--\r\n';
        assert.equal(await request('POST', '/api/v1/print_job', {
            'Content-Length': body.length,
            'Content-Type': 'multipart/form-data; boundary=test'
        }, body), 405);
        assert.deepEqual(fs.readdirSync(path.join(cwd, 'tmp')).filter(name =>
            !['activity', 'deneb-admin.lock', 'deneb-maintenance.lock'].includes(name)), []);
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
