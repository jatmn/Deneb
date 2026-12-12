// SPDX-License-Identifier: MPL-2.0
// Local lighttpd + isolated deneb-api fixture. Pass the OpenWrt px5g binary
// as the third argument to exercise mod_mbedtls instead of the host adapter.
const assert = require('node:assert/strict');
const { spawn, spawnSync } = require('node:child_process');
const { X509Certificate, createPrivateKey, randomBytes } = require('node:crypto');
const { once } = require('node:events');
const fs = require('node:fs');
const http = require('node:http');
const https = require('node:https');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { setTimeout: delay } = require('node:timers/promises');

const [api, lighttpd, px5g] = process.argv.slice(2);
const files = path.resolve(__dirname, '../../image/packages/deneb-web/files');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-tls-'));
const children = [];

function certificate(dir, shouldSucceed = true) {
    const result = spawnSync('sh', [path.join(files, 'deneb-web-certificate'), dir], {
        env: { ...process.env, PATH: root + path.delimiter + process.env.PATH }
    });
    if (!shouldSucceed) {
        assert.notEqual(result.status, 0);
        return;
    }
    assert.equal(result.status, 0, result.stderr.toString());
    assert.deepEqual(fs.readdirSync(dir), ['server.pem']);
    const file = path.join(dir, 'server.pem');
    assert.equal(fs.statSync(dir).mode & 0o777, 0o700);
    const fd = fs.openSync(file, fs.constants.O_RDONLY | fs.constants.O_NOFOLLOW);
    let pem;
    try {
        const stat = fs.fstatSync(fd);
        assert.ok(stat.isFile());
        assert.equal(stat.mode & 0o777, 0o600);
        pem = fs.readFileSync(fd);
    } finally {
        fs.closeSync(fd);
    }
    const cert = new X509Certificate(pem);
    assert.ok(cert.verify(cert.publicKey));
    assert.ok(cert.checkPrivateKey(createPrivateKey(pem)));
    assert.equal(cert.publicKey.asymmetricKeyType, 'ec');
    assert.equal(cert.checkHost('deneb.local'), 'deneb.local');
    return cert;
}

async function start(binary, args, ready) {
    const child = spawn(binary, args, { cwd: root, stdio: ['ignore', 'ignore', 'pipe'] });
    let log = '';
    child.stderr.setEncoding('utf8').on('data', chunk => { log += chunk; });
    children.push(child);
    for (let i = 0; i < 100; ++i) {
        if (ready(log)) return;
        if (child.exitCode !== null) break;
        await delay(20);
    }
    throw new Error('Server startup failed: ' + log);
}

async function unusedPort() {
    const server = net.createServer();
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    const port = server.address().port;
    await new Promise(resolve => server.close(resolve));
    return port;
}

async function run() {
    const helper = path.join(root, 'px5g');
    const dir = path.join(root, 'tls');
    fs.writeFileSync(helper, '#!/bin/sh\nexit 1\n', { mode: 0o700 });
    certificate(dir, false);
    assert.deepEqual(fs.readdirSync(dir), []);
    fs.unlinkSync(helper);

    if (px5g) {
        fs.symlinkSync(path.resolve(px5g), helper);
    } else {
        // Distribution CI uses the equivalent OpenSSL certificate options.
        fs.writeFileSync(helper, '#!/bin/sh\n[ "$1" = selfsigned ] || exit 1\nshift\n' +
            'exec openssl req -x509 -nodes -sha256 "$@"\n', { mode: 0o700 });
    }

    const identity = certificate(dir);
    assert.equal(certificate(dir).fingerprint256, identity.fingerprint256);
    const other = certificate(path.join(root, 'other'));
    assert.ok(!identity.publicKey.equals(other.publicKey));
    fs.symlinkSync(dir, path.join(root, 'link'));
    certificate(path.join(root, 'link'), false);

    const port = await unusedPort();
    let tlsPort;
    do { tlsPort = await unusedPort(); } while (tlsPort === port);
    const socket = path.join(root, 'api.sock');
    const www = path.join(root, 'www');
    fs.mkdirSync(www);
    fs.mkdirSync(path.join(root, 'tmp'));
    fs.writeFileSync(path.join(www, 'index.html'), 'Deneb fixture');
    fs.writeFileSync(path.join(www, 'test.conf'), 'private');
    const conf = fs.readFileSync(path.join(files, 'lighttpd.conf'), 'utf8')
        .replace('server.port = 80', 'server.port = ' + port)
        .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
        .replace('":443"', '"127.0.0.1:' + tlsPort + '"')
        .replace('/etc/deneb/tls', dir)
        .replace('/www/deneb', www)
        .replaceAll('/var/run/deneb-api.sock', socket)
        .replace('mod_mbedtls', px5g ? 'mod_mbedtls' : 'mod_openssl');
    fs.writeFileSync(path.join(root, 'test.conf'), conf);
    const check = spawnSync(lighttpd, ['-tt', '-f', 'test.conf'], { cwd: root });
    assert.equal(check.status, 0, check.stderr.toString());
    fs.writeFileSync(path.join(root, 'broken.pem'), 'incomplete');
    fs.writeFileSync(path.join(root, 'broken.conf'), conf.replace(dir + '/server.pem', path.join(root, 'broken.pem')));
    const broken = spawnSync(lighttpd, ['-tt', '-f', 'broken.conf'], { cwd: root });
    assert.notEqual(broken.status, 0, 'lighttpd accepted an unusable TLS identity');

    await start(api, [], () => fs.existsSync(socket));
    await start(lighttpd, ['-D', '-f', 'test.conf'], log => log.includes('server started'));

    function request(secure, url, method = 'GET', body = '', headers = {}, trusted = true) {
        return new Promise((resolve, reject) => {
            const req = (secure ? https : http).request({
                host: '127.0.0.1', port: secure ? tlsPort : port,
                path: url, method, servername: 'deneb.local', agent: false,
                ca: trusted ? identity.toString() : undefined,
                headers: { Host: 'deneb.local', 'Content-Length': Buffer.byteLength(body), ...headers }
            }, res => {
                let data = '';
                res.setEncoding('utf8').on('data', chunk => {
                    data += chunk;
                    if (res.headers['content-type']?.startsWith('text/event-stream') && data.includes('\n\n')) {
                        resolve({ status: res.statusCode, data });
                        res.destroy();
                    }
                });
                res.once('end', () => resolve({ status: res.statusCode, data, headers: res.headers }));
                res.once('error', reject);
            });
            req.on('error', reject);
            req.setTimeout(3000, () => req.destroy(new Error('HTTP response deadline exceeded')));
            req.end(body);
        });
    }

    for (const method of ['GET', 'HEAD']) {
        const redir = await request(false, '/index.html?discard=1', method, '', { Host: 'deneb.local:80' });
        assert.equal(redir.status, 301);
        assert.equal(redir.headers.location, 'https://deneb.local/index.html');
    }
    const setup = '/api/v1/deneb/setup';
    const auth = '/api/v1/deneb/auth';
    const cluster = '/cluster-api/v1/print_jobs';
    const body = JSON.stringify({ password: randomBytes(12).toString('hex') });
    for (const url of [setup, auth, '/', '/api/v1/print_job', '/cluster-api/v2/print_jobs'])
        assert.equal((await request(false, url, 'POST', body)).status, 403, url);
    for (const method of ['PUT', 'DELETE']) {
        assert.equal((await request(false, '/api/v1/print_job/state', method)).status, 403);
        assert.equal((await request(false, '/', method)).status, 403);
    }
    assert.equal(fs.existsSync(path.join(root, 'web-auth.conf')), false);
    assert.equal((await request(false, '/api/v1/deneb/events')).status, 403);
    assert.equal((await request(false, cluster, 'GET', '', { Authorization: 'Bearer test' })).status, 403);
    assert.equal((await request(false, cluster)).data, '[]');

    // Lighttpd must reject declared over-limit bodies before reading them
    // or forwarding a request to the application's Unix socket.
    const multipart = {'Content-Type': 'multipart/form-data; boundary=test'};
    const unrouted = '/cluster-api/v1/limits-fixture';
    for (const secure of [false, true]) {
        assert.equal((await request(secure, unrouted, 'POST', '', {
            'Content-Length': 4097
        })).status, 413);
        assert.equal((await request(secure, unrouted, 'POST', '', {
            ...multipart, 'Content-Length': 50 * 1024 * 1024 + 1
        })).status, 413);
        // The multipart exception must let larger bodies reach API routing.
        const allowed = await request(secure, unrouted, 'POST', 'x'.repeat(4097), multipart);
        assert.equal(allowed.status, 404);
        assert.equal(JSON.parse(allowed.data).message, 'Not found');
    }

    // Separate the browser's initial trust failure from a pinned, verified connection.
    await assert.rejects(request(true, '/', 'GET', '', {}, false), { code: 'DEPTH_ZERO_SELF_SIGNED_CERT' });
    assert.equal((await request(true, '/')).data, 'Deneb fixture');
    assert.equal((await request(true, '/test.conf')).status, 403);
    const web = { 'X-Deneb-Request': '1', Origin: 'https://deneb.local', 'Sec-Fetch-Site': 'same-origin' };
    const foreign = { Origin: 'https://other.invalid' };
    for (const tls of [false, true]) {
        for (const method of ['OPTIONS', 'POST', 'PUT', 'DELETE']) {
            assert.equal((await request(tls, cluster, method, '', foreign)).status, 403);
        }
        assert.equal((await request(tls, cluster, 'POST', '', { 'Sec-Fetch-Site': 'cross-site' })).status, 403);
        assert.equal((await request(tls, cluster)).headers['access-control-allow-origin'], undefined);
    }
    assert.equal((await request(true, setup, 'OPTIONS', '', foreign)).status, 403);
    assert.equal((await request(true, setup, 'POST', body, foreign)).status, 403);
    assert.equal((await request(true, setup, 'POST', body, { ...web, Origin: 'null' })).status, 403);
    assert.equal((await request(true, setup, 'POST', body, { ...web, 'Sec-Fetch-Site': 'same-site' })).status, 403);

    const pairFile = path.join(root, 'web-pair');
    function issue() {
        const result = spawnSync(api, ['--pair'], { cwd: root, encoding: 'utf8' });
        assert.equal(result.status, 0);
        assert.equal(fs.statSync(pairFile).mode & 0o777, 0o600);
        assert.match(result.stdout.trim(), /^[a-f0-9]{16}$/);
        return result.stdout.trim();
    }
    async function pair(fields, code) {
        return (await request(true, setup, 'POST', JSON.stringify({ ...fields, pairing_code: code }), web)).status;
    }
    const open = { auth_required: false };
    assert.equal(await pair(open), 403);
    assert.equal(await pair(JSON.parse(body)), 403);
    const stale = issue();
    const future = Buffer.alloc(24);
    future.writeBigInt64LE(0x7fffffffffffffffn);
    future.write(stale, 8);
    fs.writeFileSync(pairFile, future);
    assert.equal(await pair(open, stale), 403);
    const code = issue();
    assert.equal(await pair(open, stale), 403);
    fs.chmodSync(pairFile, 0o644);
    assert.equal(await pair(open, code), 403);
    fs.chmodSync(pairFile, 0o600);
    assert.equal(await pair(open, code), 200);
    assert.equal(fs.existsSync(pairFile), false);
    assert.equal(await pair(JSON.parse(body), code), 403);
    assert.equal(await pair(JSON.parse(body), issue()), 200);
    assert.equal(await pair(open, issue()), 401);
    assert.equal((await request(false, auth, 'POST', body)).status, 403);
    const login = await request(true, auth, 'POST', body, web);
    assert.equal(login.status, 200);
    const { token } = JSON.parse(login.data);
    assert.ok(token);
    const event = await request(true, '/api/v1/deneb/events?token=' + encodeURIComponent(token));
    assert.equal(event.status, 200);
    assert.match(event.data, /^data: /);
    assert.equal((await request(true, cluster)).data, '[]');
}

run().catch(error => {
    console.error(error);
    process.exitCode = 1;
}).finally(async () => {
    for (const child of children.reverse()) {
        if (child.exitCode !== null || child.signalCode !== null) continue;
        const exited = once(child, 'exit');
        child.kill('SIGTERM');
        await exited;
    }
    fs.rmSync(root, { recursive: true, force: true });
});
