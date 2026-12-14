// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { execFileSync, spawn, spawnSync } = require('node:child_process');
const { once } = require('node:events');
const { setTimeout: delay } = require('node:timers/promises');

const cwd = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-preview-'));
const socketPath = path.join(cwd, 'preview.sock');
const executable = process.argv[2];

// Exercise the same client used at the bench through the preview's actual
// proxy rules and API. Use the host TLS module and a throwaway identity.
async function dashboard(owner, lighttpd, openssl) {
    assert.ok(lighttpd && openssl, 'Dashboard test requires lighttpd and OpenSSL');
    const clients = require('./preview_clients.cjs');
    const listener = net.createServer();
    listener.listen(0, '127.0.0.1');
    await once(listener, 'listening');
    const port = listener.address().port;
    await new Promise(resolve => listener.close(resolve));
    execFileSync(openssl, ['req', '-x509', '-nodes', '-days', '1',
        '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-subj', '/CN=deneb.local',
        '-addext', 'subjectAltName=DNS:deneb.local', '-keyout', 'key', '-out', 'cert'], {cwd});
    const cert = fs.readFileSync(path.join(cwd, 'cert'), 'utf8');
    fs.writeFileSync(path.join(cwd, 'server.pem'), cert + fs.readFileSync(path.join(cwd, 'key')), {mode: 0o600});
    const config = fs.readFileSync(path.resolve(__dirname, '../../image/packages/deneb-web/files/preview.conf'), 'utf8')
        .replace('server.port = 443', 'server.port = ' + port)
        .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
        .replace('/www/deneb', path.join(cwd, 'locales'))
        .replace('/etc/deneb/tls/server.pem', path.join(cwd, 'server.pem'))
        .replace('/var/run/deneb-api.sock', socketPath)
        .replace('mod_mbedtls', 'mod_openssl');
    fs.writeFileSync(path.join(cwd, 'preview.conf'), config);
    const proxy = spawn(lighttpd, ['-D', '-f', 'preview.conf'], {cwd});
    let log = '';
    proxy.stderr.on('data', chunk => { log += chunk; });
    const descriptors = child => fs.readdirSync('/proc/' + child.pid + '/fd').length;
    try {
        for (let i = 0; i < 100 && proxy.exitCode === null && !log.includes('server started'); i++)
            await delay(20);
        assert.match(log, /server started/);
        const apiBase = descriptors(owner);
        const proxyBase = descriptors(proxy);
        await clients('https://127.0.0.1:' + port, cert, {hold: 100, log: () => {}});
        for (let i = 0; i < 150; i++) {
            if (descriptors(owner) === apiBase && descriptors(proxy) === proxyBase) return;
            await delay(20);
        }
        assert.fail('Preview connections did not drain to idle');
    } finally {
        if (proxy.exitCode === null && proxy.signalCode === null) {
            const exit = once(proxy, 'exit');
            proxy.kill();
            await exit;
        }
    }
}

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
        if (process.argv[4] === '--dashboard') {
            await dashboard(child, process.argv[5], process.argv[6]);
            return;
        }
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
