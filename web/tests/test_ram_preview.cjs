// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { socketAddress } = require('./socket_address.cjs');
const tls = require('node:tls');
const { execFileSync, spawn, spawnSync } = require('node:child_process');
const { once } = require('node:events');
const { setTimeout: delay } = require('node:timers/promises');

const cwd = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-preview-'));
const socketPath = socketAddress(cwd, 'preview.sock');
const executable = process.argv[2];

// The image's wget (uclient-fetch with Mbed TLS) offers only TLS 1.2 when
// it skips certificate checks, so the preview also accepts TLS 1.2 with
// ECDHE and an AEAD cipher. Each refusal must be the server's alert for an
// offer the client is shown to make. The static RSA and DHE offers use a
// throwaway RSA control identity because the preview's P-256 key cannot.
// That key and the missing PSK identity refuse those three even without
// the cipher list; the CBC and TLS 1.1 refusals depend on the settings.
async function previewTls(port, ca, pem, openssl) {
    const { handshake, refuses, PROTOCOL_VERSION, HANDSHAKE_FAILURE } = require('./tls_probe.cjs');
    const tls12 = await handshake(port, { ca, maxVersion: 'TLSv1.2' });
    assert.equal(tls12.protocol, 'TLSv1.2');
    assert.match(tls12.cipher, /^TLS_ECDHE_ECDSA_WITH_(AES_128_GCM_SHA256|AES_256_GCM_SHA384|CHACHA20_POLY1305_SHA256)$/);
    const legacy = { minVersion: 'TLSv1', maxVersion: 'TLSv1.1', ciphers: 'DEFAULT@SECLEVEL=0' };
    await refuses(port, ca, legacy, { key: pem, cert: ca, ...legacy }, PROTOCOL_VERSION);
    execFileSync(openssl, ['req', '-x509', '-nodes', '-days', '1', '-newkey', 'rsa:2048',
        '-subj', '/CN=deneb.local',
        '-addext', 'subjectAltName=DNS:deneb.local', '-keyout', 'rsa-key', '-out', 'rsa-cert'], {cwd, stdio: 'ignore'});
    const rsa = {key: fs.readFileSync(path.join(cwd, 'rsa-key')), cert: fs.readFileSync(path.join(cwd, 'rsa-cert'))};
    const psk = Buffer.alloc(16, 1);
    // A PSK handshake is authenticated by the shared key and sends no
    // certificate, so only a certificate-less session skips the name check.
    const pskClient = {pskCallback: () => ({psk, identity: 'probe'}),
        checkServerIdentity: (host, cert) => Object.keys(cert).length ? tls.checkServerIdentity(host, cert) : undefined};
    for (const [ciphers, control] of [
        ['ECDHE-ECDSA-AES128-SHA256:ECDHE-ECDSA-AES128-SHA', {key: pem, cert: ca}],
        ['AES128-GCM-SHA256:AES256-GCM-SHA384', rsa],
        ['DHE-RSA-AES128-GCM-SHA256:DHE-RSA-CHACHA20-POLY1305', {...rsa, dhparam: 'auto'}],
        ['PSK-AES128-GCM-SHA256', {pskCallback: () => psk}],
    ]) {
        const client = {maxVersion: 'TLSv1.2', ciphers,
            ...(ciphers.startsWith('PSK') ? pskClient : {})};
        await refuses(port, ca, client, {maxVersion: 'TLSv1.2', ciphers, ...control}, HANDSHAKE_FAILURE);
    }
}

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
    fs.mkdirSync(path.join(cwd, 'locales/legal'));
    fs.writeFileSync(path.join(cwd, 'locales/legal/README.txt'), 'notices');
    const proxy = spawn(lighttpd, ['-D', '-f', 'preview.conf'], {cwd});
    let log = '';
    proxy.stderr.on('data', chunk => { log += chunk; });
    const descriptors = child => fs.readdirSync('/proc/' + child.pid + '/fd').length;
    try {
        for (let i = 0; i < 100 && proxy.exitCode === null && !log.includes('server started'); i++)
            await delay(20);
        assert.match(log, /server started/);
        // The startup log can precede event loop setup. Hold the first TLS
        // connection open so the proxy is ready and has exactly one client.
        // The proxy has no upstream request or closing refusal to count.
        const first = tls.connect({ host: '127.0.0.1', port, servername: 'deneb.local', ca: cert });
        first.setTimeout(3000, () => first.destroy(new Error('TLS handshake deadline exceeded')));
        let proxyBase;
        try {
            await once(first, 'secureConnect');
            assert.equal(first.getProtocol(), 'TLSv1.3');
            proxyBase = descriptors(proxy) - 1;
        } finally {
            first.destroy();
        }
        const apiBase = descriptors(owner);
        await previewTls(port, cert, fs.readFileSync(path.join(cwd, 'server.pem')), openssl);
        await clients('https://127.0.0.1:' + port, cert, {hold: 100, log: () => {}});
        let apiCount, proxyCount;
        for (let i = 0; i < 150; i++) {
            apiCount = descriptors(owner);
            proxyCount = descriptors(proxy);
            if (apiCount === apiBase && proxyCount === proxyBase) break;
            await delay(20);
        }
        if (apiCount === apiBase && proxyCount === proxyBase) {
            // The licence notices are readable as text here too. Ask last:
            // the proxy can keep a static file open for a while.
            const [reply] = await once(http.get('http://deneb.local/legal/README.txt', {
                createConnection: () => tls.connect({host: '127.0.0.1', port, servername: 'deneb.local', ca: cert})
            }), 'response');
            reply.resume();
            await once(reply, 'end');
            assert.equal(reply.statusCode, 200);
            assert.equal(reply.headers['content-type'], 'text/plain; charset=utf-8');
            assert.equal(reply.headers['x-content-type-options'], 'nosniff');
            return;
        }
        assert.fail(`Preview connections did not drain to idle. API had ${apiCount} descriptors, expected ${apiBase}. ` +
            `Proxy had ${proxyCount}, expected ${proxyBase}.`);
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
        assert.equal(await request('GET',
            '/cluster-api/v1/print_jobs/11111111-2222-4333-8aaa-bbbbbbbbbbbb/preview_image'), 404);
        for (const url of ['/api/v1/printer', '/api/v1/deneb/version', '/api/v1/deneb/locale/en', '/api/v1/deneb/events'])
            assert.equal(await request('GET', url), 200, url);
        for (const url of ['/api/v1/deneb/settings', '/api/v1/printer/status', '/api/v1/deneb/admin/activity',
            '/cluster-api/v1/print_jobs', '/api/v1/deneb/print_jobs'])
            assert.equal(await request('GET', url), 404, url);
        assert.equal(await request('PUT', '/api/v1/deneb/admin/reject-job-warnings', {
            'Content-Length': 2, 'Content-Type': 'text/plain'
        }, 'on'), 405);
        assert.equal(fs.existsSync(path.join(cwd, 'etc/deneb/reject-job-warnings')), false);
        for (const method of ['PUT', 'DELETE', 'POST'])
            assert.equal(await request(method, '/api/v1/print_job', {'Content-Length': 2}, '{}'), 405);
        assert.equal(await request('GET', '/api/v1/deneb/admin'), 404);
        assert.equal(await request('PUT', '/api/v1/deneb/admin/touch-sound', {
            'Content-Length': 2, 'Content-Type': 'text/plain'
        }, 'on'), 405);
        assert.equal(fs.existsSync(path.join(cwd, 'etc/deneb/touch-sound')), false);
        for (const method of ['POST', 'PUT'])
            assert.equal(await request(method, '/api/v1/deneb/admin/restart', {
                'Content-Length': 7, 'Content-Type': 'text/plain'
            }, 'prepare'), 405);
        for (const method of ['POST', 'PUT'])
            assert.equal(await request(method, '/api/v1/deneb/admin/usb', {
                'Content-Length': 2, 'Content-Type': 'text/plain'
            }, '0\n'), 405);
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
