// SPDX-License-Identifier: MPL-2.0
// Local lighttpd + isolated deneb-api fixture. Pass the OpenWrt px5g binary
// as the third argument to exercise mod_mbedtls instead of the host adapter.
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { X509Certificate, createPrivateKey, createHash, randomBytes } = require('node:crypto');
const { once } = require('node:events');
const fs = require('node:fs');
const http = require('node:http');
const https = require('node:https');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { digestAnswer } = require('./digest_client.cjs');
const { handshake, refuses, PROTOCOL_VERSION } = require('./tls_probe.cjs');
const { setTimeout: delay } = require('node:timers/promises');
const server = require('./image_server.cjs');
const { socketAddress } = require('./socket_address.cjs');

const [api, lighttpd, px5g, pages = path.resolve(path.dirname(api), 'deneb-admin-pages-fixture'),
    releaseCheck = '0'] = process.argv.slice(2);
const files = path.resolve(__dirname, '../../image/packages/deneb-web/files');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-tls-'));
const children = [];
const start = (...args) => server.start(root, children, ...args);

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

// The MIPS launcher supplies the image's uclient-fetch and resolves
// deneb.local to loopback inside its private network namespace.
function bundledClient(client, port, identity, other, index) {
    function fetch(host, trust) {
        const ca = path.join(root, 'client-ca.pem');
        fs.writeFileSync(ca, trust.toString()); // Only the public certificate.
        const result = spawnSync(client, ['-4', '--no-proxy', '--ca-certificate=' + ca,
            '-T', '5', '-O', '-', 'https://' + host + ':' + port + '/'],
            { cwd: root, timeout: 8000, encoding: 'utf8' });
        assert.ifError(result.error);
        return result;
    }

    const page = fetch('deneb.local', identity);
    assert.equal(page.status, 0, page.stderr);
    assert.match(page.stderr, /Connecting to 127\.0\.0\.1:/);
    assert.equal(page.stdout, index);
    for (const [host, trust, reason] of [
        ['deneb.local', other, /certificate is self-signed or not signed by a trusted CA/],
        ['127.0.0.1', identity, /Server hostname does not match SSL certificate/],
    ]) {
        const refused = fetch(host, trust);
        assert.equal(refused.status, 5, refused.stderr);
        assert.match(refused.stderr, reason);
        assert.equal(refused.stdout, '');
    }
    console.log('PASS: bundled client fetched the dashboard and rejected wrong trust and hostname');
}

async function run() {
    const helper = path.join(root, 'px5g');
    const dir = path.join(root, 'etc/deneb/tls');
    fs.mkdirSync(path.dirname(dir), { recursive: true });
    function panelFingerprint() {
        const read = spawnSync(pages, ['fingerprint'], { cwd: root, encoding: 'utf8' });
        assert.equal(read.status, 0, read.stderr);
        return read.stdout.trim();
    }
    assert.equal(panelFingerprint(), 'absent');
    fs.writeFileSync(helper, '#!/bin/sh\nexit 1\n', { mode: 0o700 });
    certificate(dir, false);
    assert.deepEqual(fs.readdirSync(dir), []);
    assert.equal(panelFingerprint(), 'absent');
    fs.writeFileSync(path.join(dir, 'server.pem'), 'not a certificate');
    assert.equal(spawnSync(pages, ['fingerprint'], { cwd: root }).status, 1);
    fs.unlinkSync(path.join(dir, 'server.pem'));
    fs.unlinkSync(helper);

    if (px5g) {
        fs.symlinkSync(path.resolve(px5g), helper);
    } else {
        // Distribution CI uses the equivalent OpenSSL certificate options.
        fs.writeFileSync(helper, '#!/bin/sh\n[ "$1" = selfsigned ] || exit 1\nshift\n' +
            'exec openssl req -x509 -nodes -sha256 "$@"\n', { mode: 0o700 });
    }

    const identity = certificate(dir);
    const displayed = panelFingerprint();
    assert.equal(displayed.split('\n').length, 4);
    assert.equal(displayed.replaceAll('\n', ':'), identity.fingerprint256);
    assert.equal(certificate(dir).fingerprint256, identity.fingerprint256);
    const other = certificate(path.join(root, 'other'));
    assert.ok(!identity.publicKey.equals(other.publicKey));
    fs.symlinkSync(dir, path.join(root, 'link'));
    certificate(path.join(root, 'link'), false);

    const socket = socketAddress(root, 'api.sock');
    const www = path.join(root, 'www/deneb');
    for (const dir of ['www', 'etc/config', 'etc/init.d', 'sbin', 'bin', 'usr/share/deneb/www', 'usr/share/deneb/empty'])
        fs.mkdirSync(path.join(root, dir), { recursive: true });
    fs.symlinkSync('../usr/share/deneb/www', www);
    function helperScript(name, source) {
        fs.writeFileSync(path.join(root, name), '#!/bin/sh\nset -eu\n' + source, {mode: 0o700});
    }
    // Install before starting the API, so an unsolicited startup call counts too.
    helperScript('mock-release', `
printf . >> release-count
test "$#" = 1 && test "$1" = '--check-release'
if test -f release-stall; then exec /bin/sleep 10; fi
if test -f release-fail; then exit 1; fi
printf "none\\n\\n200"
`);
    helperScript('etc/init.d/dropbear', `
case "$1" in
    start) test ! -e fail-start && touch running ;;
    stop) rm -f running ;;
    running) test -e running ;;
    enable) touch enabled ;;
    disable) rm -f enabled ;;
    enabled) test -e enabled ;;
    *) exit 2 ;;
esac
`);
    helperScript('sbin/uci', `
case "$*" in
    'set dropbear.main.enable=1') echo 1 > staged ;;
    'set dropbear.main.enable=0') echo 0 > staged ;;
    'commit dropbear') mv staged setting ;;
    *) exit 2 ;;
esac
`);
    helperScript('sbin/wifi', `
test "$#" = 1 && test "$1" = reload || exit 2
if flock -sn -E 17 tmp/deneb-maintenance.lock true; then exit 2; else test "$?" = 17; fi
test "$(stat -c %a etc/config/wireless)" = 600
touch reload-called
test ! -e fail-reload
`);
    helperScript('bin/busybox', `
test "$#" = 2 && test "$1" = passwd && test "$2" = root || exit 2
IFS= read -r first
IFS= read -r second
test "$first" = "$second"
test -n "$first"
if test -f hold; then
    touch waiting
    while test -f hold; do sleep 0.02; done
fi
touch changed
`);
    fs.mkdirSync(path.join(root, 'tmp'));
    const staged = path.resolve(path.dirname(api), 'image-www');
    for (const name of ['index.html', 'maintenance.html', 'assets'])
        fs.cpSync(path.join(staged, name), path.join(www, name), {recursive: true});
    fs.writeFileSync(path.join(www, 'test.conf'), 'private');
    const notices = path.join(root, 'usr/share/doc/deneb');
    fs.mkdirSync(notices, {recursive: true});
    fs.writeFileSync(path.join(notices, 'README.txt'), 'notices');
    fs.symlinkSync('../../doc/deneb', path.join(www, 'legal'));
    const installed = fs.readFileSync(path.join(files, 'lighttpd.conf'), 'utf8');
    const configure = (port, tlsPort) => installed
        .replace('server.port = 80', 'server.port = ' + port)
        .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
        .replace('":443"', '"127.0.0.1:' + tlsPort + '"')
        .replace('/etc/deneb/tls', dir)
        .replace('/www/deneb', www)
        .replaceAll('/var/run/deneb-api.sock', socket)
        .replace('mod_mbedtls', px5g ? 'mod_mbedtls' : 'mod_openssl');

    async function startApi() {
        // After SIGKILL the stale socket path alone cannot signal readiness.
        const child = await start(api, [], log => log.includes('deneb-api: listening on api.sock'));
        assert.equal(fs.statSync(socket).mode & 0o777, 0o600);
        return child;
    }
    let owner = await startApi();
    const { proxy, port, tlsPort } = await server.startProxy(root, children, lighttpd, configure);
    const conf = fs.readFileSync(path.join(root, 'test.conf'), 'utf8');
    const check = spawnSync(lighttpd, ['-tt', '-f', 'test.conf'], { cwd: root });
    assert.equal(check.status, 0, check.stderr.toString());
    fs.writeFileSync(path.join(root, 'broken.pem'), 'incomplete');
    fs.writeFileSync(path.join(root, 'broken.conf'), conf.replace(dir + '/server.pem', path.join(root, 'broken.pem')));
    const broken = spawnSync(lighttpd, ['-tt', '-f', 'broken.conf'], { cwd: root });
    assert.notEqual(broken.status, 0, 'lighttpd accepted an unusable TLS identity');
    const base = descriptors(owner);
    const proxyBase = sockets(proxy);

    function request(secure, url, method = 'GET', body = '', headers = {}, trusted = true, hold = false) {
        return new Promise((resolve, reject) => {
            const req = (secure ? https : http).request({
                // null exercises the API directly, without proxy headers.
                socketPath: secure === null ? socket : undefined,
                host: '127.0.0.1', port: secure ? tlsPort : port,
                path: url, method, servername: 'deneb.local', agent: false,
                ca: trusted ? identity.toString() : undefined,
                headers: { Host: 'deneb.local', 'Content-Length': Buffer.byteLength(body), ...headers }
            }, res => {
                let data = '';
                res.setEncoding('utf8').on('data', chunk => {
                    data += chunk;
                    if (res.headers['content-type']?.startsWith('text/event-stream') && data.includes('\n\n')) {
                        resolve({ status: res.statusCode, data, res });
                        if (hold) res.removeAllListeners('data');
                        else res.destroy();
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
    const jobs = '/api/v1/deneb/print_jobs';
    const saved = [{name: 'private.gcode', state: 'completed'}];
    fs.writeFileSync(path.join(root, 'tmp/deneb-print-history.json'), JSON.stringify(saved));
    assert.equal((await request(false, jobs)).status, 403);
    assert.equal((await request(true, jobs)).status, 403);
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
    // This route reaches the API over HTTP. The raw parser rejects '0'
    // before routing, so only the proxy can turn this into a valid request.
    const invalidMarker = {'x-deneb-https': '0'};
    assert.equal((await request(null, cluster, 'GET', '', invalidMarker)).status, 400);
    const stripped = await request(false, cluster, 'GET', '', invalidMarker);
    assert.equal(stripped.status, 200);
    assert.equal(stripped.data, '[]');

    // Lighttpd must reject declared over-limit bodies before reading them
    // or forwarding a request to the application's Unix socket.
    const multipart = {'Content-Type': 'multipart/form-data; boundary=test'};
    const uploadBody = (model, name = 'receipt.gcode') =>
        '--test\r\nContent-Disposition: form-data; name="file"; filename="' + name + '"\r\n' +
        'Content-Type: application/octet-stream\r\n\r\n' + model + '\r\n--test--\r\n';
    const materials = '/cluster-api/v1/materials';
    const guid = '301ac6b9-c885-4b11-903e-a49fbc6bd769';
    const catalog = path.join(root, 'catalog');
    const profile = path.join(catalog, guid + '.json');
    const material = (tls, headers = {}, suffix = '', version = 1) =>
        request(tls, materials + suffix, 'POST',
            uploadBody('<GUID>' + guid + '</GUID><version>' + version + '</version>', 'test.xml'),
            { ...multipart, ...headers });
    const curaSave = async (tls, suffix, version) => {
        const result = await material(tls, {}, suffix, version);
        assert.equal(result.status, 200);
        assert.equal(JSON.parse(result.data).message, 'Material accepted');
        assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version});
        assert.deepEqual(fs.readdirSync(path.join(root, 'tmp')).filter(n => /^deneb-(upload|gcode)-/.test(n)), []);
    };
    await curaSave(false, '', 1);
    assert.equal((await material(true, {Authorization: 'Bearer fake'}, '', 2)).status, 403);
    assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version: 1});
    const unrouted = '/cluster-api/v1/limits-fixture';
    for (const secure of [false, true]) {
        assert.equal((await request(secure, unrouted, 'POST', '', {
            'Content-Length': 4097
        })).status, 413);
        assert.equal((await request(secure, unrouted, 'POST', '', {
            ...multipart, 'Content-Length': 50 * 1024 * 1024 + 1
        })).status, 413);
        // The larger body allowance belongs only to print upload routes.
        assert.equal((await request(secure, unrouted, 'POST', 'x'.repeat(4097), multipart)).status, 413);
        for (const print of [cluster, cluster + '/']) {
            assert.equal((await request(secure, print, 'POST', '', {
                ...multipart, 'Content-Length': 50 * 1024 * 1024 + 1
            })).status, 413);
            const invalid = await request(secure, print, 'POST', 'x'.repeat(4097), multipart);
            assert.equal(invalid.status, 400);
        }
    }

    // Separate the browser's initial trust failure from a pinned, verified connection.
    await assert.rejects(request(true, '/', 'GET', '', {}, false), { code: 'DEPTH_ZERO_SELF_SIGNED_CERT' });
    // The installed LAN dashboard keeps lighttpd's TLS 1.3-only default.
    // Only the RAM preview accepts TLS 1.2 for the bundled wget.
    const peerTLS = await handshake(tlsPort, { ca: identity.toString() });
    assert.equal(peerTLS.protocol, 'TLSv1.3');
    assert.equal(panelFingerprint(), displayed);
    assert.equal(peerTLS.fingerprint, displayed.replaceAll('\n', ':'));
    // The floor is lighttpd's default, which became TLS 1.3 in 1.4.77. The
    // image pins 1.4.85; an older host lighttpd may still accept TLS 1.2, so
    // the bundled-client run always requires the refusal, regardless of version.
    const pem = fs.readFileSync(path.join(dir, 'server.pem'));
    const version = spawnSync(lighttpd, ['-v']).stdout.toString().match(/lighttpd\/(\d+)\.(\d+)\.(\d+)/);
    assert.ok(version, 'Cannot read the host lighttpd version');
    const [major, minor, patch] = version.slice(1).map(Number);
    const client = process.env.DENEB_TEST_UCLIENT;
    if (client || major > 1 || (major === 1 && (minor > 4 || (minor === 4 && patch >= 77)))) {
        await refuses(tlsPort, identity.toString(), { maxVersion: 'TLSv1.2' },
            { key: pem, cert: identity.toString(), maxVersion: 'TLSv1.2' }, PROTOCOL_VERSION);
    } else {
        console.log('SKIP: host lighttpd ' + version.slice(1).join('.') + ' predates the TLS 1.3 default ' +
            '(1.4.77), so the installed TLS 1.2 refusal is checked only with lighttpd 1.4.77 or later');
    }
    if (client)
        bundledClient(client, tlsPort, identity, other, fs.readFileSync(path.join(staged, 'index.html'), 'utf8'));
    const legacy = { minVersion: 'TLSv1', maxVersion: 'TLSv1.1', ciphers: 'DEFAULT@SECLEVEL=0' };
    await refuses(tlsPort, identity.toString(), legacy, { key: pem, cert: identity.toString(), ...legacy }, PROTOCOL_VERSION);
    const index = await request(true, '/');
    assert.equal(index.status, 200);
    assert.equal(index.headers['cache-control'], 'no-store');
    assert.equal(index.headers['referrer-policy'], 'no-referrer');
    const assets = [...index.data.matchAll(/"(assets\/([a-f0-9]{64})\.(?:css|js))"/g)];
    assert.equal(assets.length, 6 + Number(releaseCheck));
    let releaseScripts = 0;
    assert.equal(index.data.includes('release'), false);
    for (const [, asset, digest] of assets) {
        const file = await request(true, '/' + asset);
        const hasCheck = file.data.includes('/deneb/admin/release');
        assert.equal(file.data.includes('id="release-card"'), hasCheck);
        if (hasCheck) releaseScripts++;
        assert.equal(createHash('sha256').update(file.data).digest('hex'), digest);
        assert.match(file.headers['cache-control'], /immutable/);
        const head = await request(true, '/' + asset, 'HEAD');
        assert.ok(head.headers.etag);
        assert.equal(head.data, '');
        assert.equal((await request(true, '/' + asset, 'GET', '', {
            'If-None-Match': head.headers.etag
        })).status, 304);
    }
    assert.equal(releaseScripts, Number(releaseCheck));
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
    const admin = '/api/v1/deneb/admin';
    const usbPanel = path.join(root, 'usr/bin/deneb-ui');
    const versionsMarker = path.join(root, 'usr/share/deneb/usb-versions');
    const usbJobs = async (headers = web) =>
        JSON.parse((await request(true, '/api/v1/deneb/config', 'GET', '', headers)).data).usb_jobs;
    const usbUpdates = async (headers = web) =>
        JSON.parse((await request(true, '/api/v1/deneb/config', 'GET', '', headers)).data).usb_updates;
    const usbVersions = async (headers = web) =>
        JSON.parse((await request(true, '/api/v1/deneb/config', 'GET', '', headers)).data).usb_versions;
    const compareVersions = () => request(true, admin + '/usb', 'POST', 'versions',
        {...web, 'Content-Type': 'text/plain'});
    const usbRoot = () => request(true, admin + '/usb', 'POST', '0\n',
        {...web, 'Content-Type': 'text/plain'});
    fs.mkdirSync(path.dirname(usbPanel), {recursive: true});
    fs.symlinkSync(path.resolve(pages), usbPanel);
    fs.writeFileSync(versionsMarker, '');
    assert.equal(await usbVersions(), undefined);
    assert.equal((await compareVersions()).status, 403);
    fs.unlinkSync(versionsMarker);
    assert.equal(await usbJobs(), undefined);
    assert.equal((await usbRoot()).status, 403);
    assert.equal((await request(true, admin + '/restart', 'POST', 'prepare',
        { ...web, 'Content-Type': 'text/plain' })).status, 403);
    const reserve = () => request(true, admin + '/upload', 'POST', 'reserve',
        { ...web, 'Content-Type': 'text/plain' });
    assert.equal((await reserve()).status, 403);
    const storage = admin + '/storage';
    assert.equal((await request(true, storage)).status, 403);
    const stored = (value, method = 'POST') => request(true, admin + '/files', method,
        value, { ...web, 'Content-Type': 'text/plain' });
    assert.equal((await stored('0')).status, 403);
    const inspect = (file, secure = true, headers = {}) =>
        request(secure, admin + '/files/inspect', 'POST', file.id + '\n' + file.name,
            { ...web, 'Content-Type': 'text/plain', ...headers });
    const unlisted = {id: '0'.repeat(64), name: 'sample.gcode'};
    assert.equal((await inspect(unlisted)).status, 403);
    const reprint = (key, file, secure = true) => request(secure, admin + '/reprint', 'POST',
        key + '\n' + file.id + '\n' + file.name, { ...web, 'Content-Type': 'text/plain' });
    assert.equal((await reprint('bad', {})).status, 403);
    const decision = (id, action, tls = true) => request(tls, admin + '/conflict', 'PUT',
        id + '\n' + action, { ...web, 'Content-Type': 'text/plain' });
    assert.equal((await decision('bad', 'continue')).status, 403);
    const release = (text, secure = true, headers = {}) =>
        request(secure, admin + '/release', 'POST', text, { ...web, ...headers, 'Content-Type': 'text/plain' });
    assert.equal((await release('check')).status, 403);
    const ack = (body, headers = {}, secure = true) =>
        request(secure, admin + '/ack-file-refusal', 'POST', body, { ...web, ...headers, 'Content-Type': 'text/plain' });
    assert.equal((await ack('1')).status, 403);
    const jog = (method, value) => request(true, admin + '/jog', method, value,
        { ...web, 'Content-Type': 'text/plain' });
    assert.equal((await jog('POST', 'feed')).status, 403);
    const policy = path.join(root, 'etc/deneb/reject-job-warnings');
    const setPolicy = (value, headers = {}, tls = true) => request(tls, admin + '/reject-job-warnings',
        'PUT', value, {...web, 'Content-Type': 'text/plain', ...headers});
    const readPolicy = async (headers = {}) =>
        JSON.parse((await request(true, admin, 'GET', '', {...web, ...headers})).data).reject_job_warnings;
    assert.equal((await setPolicy('on')).status, 403);
    const diagnostics = admin + '/diagnostics';
    const lamp = '/api/v1/printer/led';
    const level = lamp + '/brightness';
    const changeLight = (route, text, headers = {}) => request(true, route, 'PUT', text,
        {...web, 'Content-Type': 'application/json', ...headers});
    assert.equal((await changeLight(level, '52')).status, 403);
    const wifi = (body, headers = {}, secure = true) =>
        request(secure, admin + '/wifi', 'PUT', body, { ...web, ...headers, 'Content-Type': 'text/plain' });
    const setupProfile = admin + '/profile';
    assert.equal((await request(true, setupProfile)).status, 403);
    const fixture = "psk2\nTest ' station\nSynthetic key";
    assert.equal((await wifi(fixture)).status, 403);
    assert.equal((await request(true, diagnostics)).status, 403);
    const activity = admin + '/activity';
    assert.equal((await request(true, activity)).status, 403);
    const changeSSH = (body, headers = {}) =>
        request(true, admin + '/ssh', 'PUT', body, { ...web, ...headers, 'Content-Type': 'text/plain' });
    const sound = path.join(root, 'etc/deneb/touch-sound');
    const readSound = async (headers = {}) =>
        JSON.parse((await request(true, admin, 'GET', '', {...web, ...headers})).data).touch_sound;
    const setSound = (value, headers = {}, tls = true) => request(tls, admin + '/touch-sound',
        'PUT', value, {...web, 'Content-Type': 'text/plain', ...headers});
    const password = (body, headers = {}) =>
        request(true, admin + '/password', 'PUT', body, { ...web, ...headers, 'Content-Type': 'text/plain' });
    assert.equal((await request(false, admin + '/password', 'PUT', 'test', {
        ...web, 'X-Deneb-HTTPS': '1', 'Content-Type': 'text/plain'
    })).status, 403);
    const sdFormat = (method, body, secure = true, headers = {}) =>
        request(secure, admin + '/format', method, body, { ...web, ...headers, 'Content-Type': 'text/plain' });
    const confirmation = '0123456789abcdef0123456789abcdef';
    assert.equal((await sdFormat('POST', 'prepare')).status, 403);
    assert.equal((await sdFormat('PUT', confirmation)).status, 403);
    assert.equal((await request(true, admin)).status, 403);
    assert.equal((await changeSSH('on')).status, 403);
    assert.equal((await setSound('on')).status, 403);
    assert.equal((await password('\ntest example')).status, 403);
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
    const proposed = JSON.stringify({...JSON.parse(body), pairing_code: code});
    assert.equal((await request(null, setup, 'POST', proposed, web)).status, 403);
    function readAccessFile() {
        const fd = fs.openSync(path.join(root, 'web-auth.conf'), fs.constants.O_RDONLY | fs.constants.O_NOFOLLOW);
        try {
            assert.equal(fs.fstatSync(fd).mode & 0o777, 0o600);
            return fs.readFileSync(fd);
        } finally {
            fs.closeSync(fd);
        }
    }
    assert.throws(readAccessFile, {code: 'ENOENT'});
    const staging = path.join(root, '.web-auth.conf.tmp');
    function assertNotSaved(reply, outcome) {
        assert.equal(reply.status, 503);
        const data = JSON.parse(reply.data);
        assert.equal(data.outcome, outcome);
        for (const key of ['id', 'key', 'token']) assert.equal(data[key], undefined);
    }
    fs.mkdirSync(staging);
    assertNotSaved(await request(true, setup, 'POST', proposed, web), 'rejected');
    assert.throws(readAccessFile, {code: 'ENOENT'});
    assert.equal(fs.existsSync(pairFile), false, 'a consumed pairing code stays single use');
    assert.equal((await reserve()).status, 403, 'failed initial save must not enable administration');
    fs.rmdirSync(staging);
    const pairCura = headers => request(true, '/api/v1/auth/request', 'POST', '', headers);
    assert.equal((await pairCura(web)).status, 200);
    assert.equal((await reserve()).status, 403, 'Cura pairing must not complete Web setup');
    assert.equal(await pair(open, issue()), 200);
    readAccessFile();
    await curaSave(false, '/', 2);
    assert.equal((await material(true, {Authorization: 'Bearer fake'}, '', 3)).status, 403);
    assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version: 2});
    assert.equal((await request(true, lamp)).status, 503, 'no target received yet');
    assert.equal((await request(true, level)).status, 503);
    for (const invalid of ['-1', '101', '100.1', '050', '"13"', '0x10', '5\x00', '1.', 'NaN', '2,3'])
        assert.equal((await changeLight(level, invalid)).status, 400, invalid);
    for (const invalid of ['{}', '{"hue":0}', '{"brightness":0,"hue":1}',
        '{"brightness":0,"brightness":4}', '{"brightness":4,}', '{"brightness":4} trailing'])
        assert.equal((await changeLight(lamp, invalid)).status, 400, invalid);
    assert.equal((await request(true, level, 'PUT', '50', foreign)).status, 403);
    assert.equal((await changeLight(level, '50', {...foreign, 'Sec-Fetch-Site': 'cross-site'})).status, 403);
    assert.equal((await changeLight(level, ' 49.5 ')).status, 204);
    assert.equal(JSON.parse((await request(true, level)).data), 50);
    assert.equal(JSON.parse((await request(true, '/api/v1/printer')).data).frame_light_pct, 50);
    for (const cause of ['controller-fault', 'controller-offline']) {
        fs.writeFileSync(path.join(root, cause), '');
        const status = JSON.parse((await request(true, '/api/v1/printer')).data);
        assert.equal(status.has_error, cause === 'controller-fault');
        assert.equal(status.connected, cause !== 'controller-offline');
        assert.equal(status.frame_light_pct, status.connected ? 50 : -1);
        assert.equal((await changeLight(level, '3')).status, 409);
        if (status.connected) {
            assert.equal(JSON.parse((await request(true, level)).data), status.frame_light_pct);
            assert.equal(JSON.parse((await request(true, lamp)).data).brightness, 50);
        } else {
            assert.equal((await request(true, level)).status, 503);
            assert.equal((await request(true, lamp)).status, 503);
        }
        fs.unlinkSync(path.join(root, cause));
    }
    assert.equal((await request(true, level)).status, 503, 'no new target after reconnect');
    const full = await changeLight(lamp, '{"hue": 0, "brightness":100.0, "saturation": 0.0}');
    assert.equal(full.status, 204);
    assert.deepEqual(JSON.parse((await request(true, lamp)).data), {hue: 0, saturation: 0, brightness: 100});
    fs.writeFileSync(path.join(root, 'lose-pending-reply'), '');
    const lostLight = await changeLight(level, '0');
    assert.equal(lostLight.status, 503);
    assert.equal(JSON.parse(lostLight.data).outcome, 'unknown');
    assert.equal(JSON.parse((await request(true, level)).data), 0);
    const lightTrace = path.join(root, 'accepted-commands');
    assert.equal(fs.readFileSync(lightTrace, 'utf8'), 'M142 w128\nM142 w255\nM142 w0\n');
    fs.unlinkSync(lightTrace);
    // In Open Access, transport is the only barrier protecting saved history.
    const marker = {'X-Deneb-HTTPS': '1'};
    assert.deepEqual(JSON.parse((await request(null, jobs, 'GET', '', marker)).data).history, saved);
    for (const [secure, headers] of [[null, {}], [false, marker], [false, {'x-deneb-https': '1'}]]) {
        const denied = await request(secure, jobs, 'GET', '', headers);
        assert.equal(denied.status, 403);
        assert.doesNotMatch(denied.data, /private\.gcode/);
    }
    assert.equal((await request(null, jobs, 'GET', '', {'X-Deneb-HTTPS': ['1', '1']})).status, 400);
    assert.deepEqual(JSON.parse((await request(true, jobs, 'GET', '', {'X-Deneb-HTTPS': '0'})).data).history, saved);
    assert.deepEqual(JSON.parse((await request(true, jobs)).data).history, saved);
    const historyFile = path.join(root, 'tmp/deneb-print-history.json');
    fs.unlinkSync(historyFile);
    const empty = JSON.parse((await request(true, jobs)).data);
    assert.deepEqual(empty.history, []);
    assert.equal(empty.history_unavailable, undefined);
    fs.mkdirSync(historyFile);
    const unreadable = JSON.parse((await request(true, jobs)).data);
    assert.deepEqual(unreadable.history, []);
    assert.equal(unreadable.history_unavailable, true);
    fs.rmdirSync(historyFile);
    fs.writeFileSync(historyFile, JSON.stringify(saved));
    assert.equal((await wifi(fixture, {'X-Deneb-HTTPS': '1'}, false)).status, 403);
    assert.equal((await request(true, activity)).status, 200);
    assert.equal((await request(false, activity, 'GET', '', marker)).status, 403);
    assert.equal((await request(null, activity)).status, 403);
    assert.equal((await request(true, activity + '?limit=6')).status, 400);
    for (const method of ['PUT', 'POST', 'DELETE'])
        assert.equal((await request(true, activity, method, '', web)).status, 405);
    assert.equal((await request(false, diagnostics)).status, 403);
    assert.equal((await request(false, setupProfile)).status, 403);
    assert.equal((await request(true, setupProfile + '?file=other')).status, 400);
    const readProfile = async (expected) => {
        const reply = await request(true, setupProfile);
        assert.equal(reply.status, expected ? 200 : 503, reply.data);
        assert.match(reply.headers['cache-control'], /no-store/);
        if (expected) assert.deepEqual(JSON.parse(reply.data), expected);
        else assert.equal(JSON.parse(reply.data).outcome, 'rejected');
    };
    await readProfile({nozzle_mm: '0.4', brand: 'Generic', material: 'PLA', color: 'Generic'});
    const chosen = 'aa55aa55-12ab-43cd-9999-123412340000';
    const entry = path.join(catalog, chosen + '.json');
    fs.writeFileSync(path.join(root, 'profile-saved'), '');
    await readProfile(null);
    fs.writeFileSync(entry, JSON.stringify({guid: chosen, version: 1}));
    await readProfile(null);
    fs.writeFileSync(entry, JSON.stringify({guid: chosen, version: 2,
        brand: 'Workshop', type: 'PETG', color: 'Blau'}));
    await readProfile({nozzle_mm: '0.6', brand: 'Workshop', material: 'PETG', color: 'Blau'});
    for (const flag of ['bad-nozzle', 'list-profile', 'profile-failed']) {
        fs.writeFileSync(path.join(root, flag), '');
        await readProfile(null);
        fs.unlinkSync(path.join(root, flag));
    }
    fs.unlinkSync(entry);
    await readProfile(null);
    fs.unlinkSync(path.join(root, 'profile-saved'));
    for (const invalid of ['none\nTest\n', 'ap\nTest\nSynthetic key', 'sae\n\nSynthetic key',
        'psk2\nx\nshort', fixture + '\nmore', fixture + '\0', 'sae\n' + 'é'.repeat(17) + '\nSynthetic key'])
        assert.equal((await wifi(invalid)).status, 400);
    // The controller stub reports idle. A print already holding a shared
    // lease must still prevent commit even when the status view is stale.
    const lease = fs.openSync(path.join(root, 'tmp/deneb-maintenance.lock'), 'a', 0o600);
    try {
        assert.equal(spawnSync('flock', ['-sn', '3'],
            {stdio: ['ignore', 'ignore', 'ignore', lease]}).status, 0);
        assert.equal((await wifi(fixture)).status, 503);
        assert.equal(fs.existsSync(path.join(root, 'committed-mode')), false);
    } finally {
        fs.closeSync(lease);
    }
    for (const cause of ['wrong-mode', 'second-iface', 'fail-commit']) {
        fs.writeFileSync(path.join(root, cause), '');
        assert.equal((await wifi(fixture)).status, 503);
        fs.unlinkSync(path.join(root, cause));
    }
    assert.equal(fs.existsSync(path.join(root, 'committed-mode')), false);
    fs.writeFileSync(path.join(root, 'missing-wireless'), '');
    const unconfirmed = await wifi(fixture);
    assert.equal(unconfirmed.status, 503);
    assert.equal(JSON.parse(unconfirmed.data).outcome, 'unknown');
    assert.equal(fs.existsSync(path.join(root, 'reload-called')), false);
    fs.unlinkSync(path.join(root, 'missing-wireless'));
    const applied = await wifi(fixture);
    assert.equal(fs.statSync(path.join(root, 'etc/config/wireless')).mode & 0o7777, 0o600);
    assert.equal(fs.existsSync(path.join(root, 'reload-called')), true);
    assert.deepEqual(JSON.parse(applied.data), {saved: true, reload: true});
    assert.equal(fs.readFileSync(path.join(root, 'committed-mode'), 'utf8'), 'psk2');
    fs.writeFileSync(path.join(root, 'fail-reload'), '');
    assert.deepEqual(JSON.parse((await wifi(fixture.replace('psk2', 'sae'))).data),
        {saved: true, reload: false});
    // Wi-Fi is on, as the touchscreen shows, although no station came up.
    fs.mkdirSync(path.join(root, 'net/lo'), { recursive: true });
    fs.writeFileSync(path.join(root, 'interfaces'), 'lo 41 127.0.0.1\neth0 41 192.0.2.5\n');
    assert.deepEqual(JSON.parse((await request(true, '/api/v1/printer/network')).data), {
        ethernet: { connected: true, enabled: true },
        wifi: { connected: false, enabled: true, mode: 'AUTO', ssid: '' }
    });
    fs.unlinkSync(path.join(root, 'interfaces'));
    fs.unlinkSync(path.join(root, 'fail-reload'));
    assert.equal(fs.readFileSync(path.join(root, 'committed-mode'), 'utf8'), 'sae');
    assert.equal((await ack('1')).status, 409);
    assert.equal((await ack('1\0')).status, 400);
    assert.equal((await ack('1', {}, false)).status, 403);
    assert.equal((await jog('POST', 'load')).status, 400);
    assert.equal((await jog('POST', 'feed')).status, 409);
    assert.equal((await jog('PUT', '123')).status, 409);
    const report = await request(true, diagnostics);
    assert.match(report.headers['cache-control'], /no-store/);
    const summary = JSON.parse(report.data);
    assert.match(summary.time, /^20\d\d-\d\d-\d\dT\d\d:\d\d:\d\d[+-]\d{4}$/);
    assert(summary.deneb && Number.isInteger(summary.uptime_s) && summary.uptime_s > 0);
    assert.deepEqual(summary, {
        schema: 2, deneb: summary.deneb, time: summary.time, uptime_s: summary.uptime_s, connected: 1,
        controller: '', machine: '', pcb: -1,
        ack: 0, sent: 0, resend: 0, reject: 0,
        printing: 0, paused: 0, fault: 0, air_manager: 0,
        nozzle_deci_c: 0, bed_deci_c: 0, volume_deci_c: null,
        last_fault: null, log: null
    });
    assert.equal(fs.existsSync(pairFile), false);
    assert.equal(await pair(JSON.parse(body), code), 403);
    assert.equal(JSON.parse((await request(true, '/api/v1/deneb/config')).data).image_admin, true);
    // Free print storage uses the stager's rule: available space less 1 MiB.
    assert.equal((await request(false, storage, 'GET', '', {'X-Deneb-HTTPS': '1'})).status, 403);
    assert.equal((await request(true, storage + '?all=1')).status, 400);
    assert.equal((await stored('-1')).status, 400);
    assert.deepEqual(JSON.parse((await stored('0')).data), {files: [], more: false});
    assert.equal((await inspect(unlisted, false, {'X-Deneb-HTTPS': '1'})).status, 403);
    assert.equal((await inspect(unlisted, true, {'Sec-Fetch-Site': 'cross-site'})).status, 403);
    assert.equal((await inspect(unlisted, true, {'X-Deneb-Request': '0'})).status, 403);
    assert.equal((await inspect(unlisted, true, {'Content-Type': 'application/json'})).status, 400);
    assert.equal((await inspect({...unlisted, id: 'A'.repeat(64)})).status, 400);
    for (const name of ['../part.gcode', '.hidden.gcode', 'a.ufp', 'a\0b.gcode', 'a\nb.gcode'])
        assert.equal((await inspect({...unlisted, name})).status, 400);
    assert.equal((await inspect(unlisted)).status, 409);
    // Other writers on the host can change the volume during a request, and
    // tests running in parallel can do so on every request. An answer counts
    // when it lies between the readings just before and after it.
    // test_storage_upload.c checks the exact 1 MiB reserve.
    const room = () => { const v = fs.statfsSync(root); return Math.max(0, v.bavail * v.bsize - 1024 * 1024); };
    const readings = [];
    for (let attempt = 0; attempt < 20; ++attempt) {
        const before = room();
        const space = await request(true, storage);
        const after = room();
        assert.equal(space.status, 200);
        assert.match(space.headers['cache-control'], /no-store/);
        const {free_bytes: free} = JSON.parse(space.data);
        assert.ok(Number.isSafeInteger(free), space.data);
        readings.push([before, free, after].join(' '));
        if (free >= Math.min(before, after) && free <= Math.max(before, after)) break;
        assert.notEqual(attempt, 19, 'free space was never between its readings: ' + readings.join(', '));
    }
    const reservation = await reserve();
    assert.equal(reservation.status, 200);
    const {key} = JSON.parse(reservation.data);
    assert.match(key, /^[0-9a-f]{32}$/);
    const submit = (value, model, name) => request(true, '/api/v1/print_job', 'POST',
        uploadBody(model, name), { ...web, ...multipart, 'Idempotency-Key': value });
    const model = ';TIME:12\nG28\n';
    assert.equal((await submit('bad', model)).status, 400);
    assert.equal((await submit('A'.repeat(32), model)).status, 400);
    assert.equal((await submit('g'.repeat(32), model)).status, 400);
    assert.equal((await submit('0'.repeat(32), model)).status, 409);
    const pendingPath = path.join(root, 'tmp/deneb-cluster-print-job.json');
    const commands = () => fs.readFileSync(path.join(root, 'accepted-commands'), 'utf8');
    // Drop the peer while the preparation worker holds the claim.
    const restart = (method, value) => request(true, admin + '/restart', method, value,
        {...web, 'Content-Type': 'text/plain'});
    const beforeUpload = await restart('POST', 'prepare');
    assert.equal(beforeUpload.status, 200);
    const hold = path.join(root, 'hold-metadata');
    fs.writeFileSync(hold, '');
    const peer = net.createConnection(socket);
    await once(peer, 'connect');
    const payload = uploadBody(model);
    peer.write('POST /api/v1/print_job HTTP/1.1\r\nX-Deneb-HTTPS: 1\r\nIdempotency-Key: ' + key +
        '\r\nContent-Type: multipart/form-data; boundary=test\r\nContent-Length: ' +
        Buffer.byteLength(payload) + '\r\n\r\n' + payload);
    await until(() => !fs.existsSync(hold), 'upload never reached preparation');
    assert.equal((await restart('PUT', JSON.parse(beforeUpload.data).confirm)).status, 409);
    assert.equal((await restart('POST', 'prepare')).status, 409);
    peer.destroy();
    await once(peer, 'close');
    fs.writeFileSync(path.join(root, 'release-metadata'), '');
    await until(() => !fs.readdirSync(path.join(root, 'spool')).length,
        'disconnected upload did not release its staging files');
    // The saved file list would never show these jobs, so none of them is kept.
    for (const name of ['none.txt', 'part', '.hidden.gcode', '.hidden.ufp', 'a\x7fb.gcode',
        'x'.repeat(122) + '.gcode', 'x'.repeat(121) + '.gcode.txt', 'x'.repeat(122) + '.ufp', '.ufp']) {
        const refused = await submit(key, model, name);
        assert.equal(refused.status, 400, name);
        assert.match(JSON.parse(refused.data).message, /^Rename the file/);
    }
    assert.deepEqual(fs.readdirSync(path.join(root, 'spool')), []);
    fs.writeFileSync(path.join(root, 'fail-metadata-read'), '');
    assert.equal((await submit(key, model, 'x'.repeat(121) + '.gcode')).status, 503);
    const queueLease = fs.openSync(pendingPath + '.lock', 'a', 0o600);
    try {
        assert.equal(spawnSync('flock', ['-xn', '3'],
            {stdio: ['ignore', 'ignore', 'ignore', queueLease]}).status, 0);
        assert.equal((await submit(key, model)).status, 503);
    } finally {
        fs.closeSync(queueLease);
    }
    const accepted = await submit(key, model);
    assert.equal(accepted.status, 201, accepted.data);
    const listed = JSON.parse((await stored('0')).data).files;
    assert.equal(listed.length, 1);
    assert.equal(listed[0].bytes, Buffer.byteLength(model));
    const inspected = async file => {
        const reply = await inspect(file);
        assert.equal(reply.status, 200, reply.data);
        assert.match(reply.headers['cache-control'], /no-store/);
        return JSON.parse(reply.data);
    };
    const unknown = {nozzle_mm: '', material: '', print_time_seconds: 0, bounds: 'unknown'};
    assert.deepEqual(await inspected(listed[0]), {...unknown, print_time_seconds: 12});
    const remove = entry => stored(entry.id + '\n' + entry.name, 'PUT');
    assert.equal((await remove(listed[0])).status, 409, 'must retain a pending job');
    assert.equal(commands(), 'JOB\n');
    const nextKey = JSON.parse((await reserve()).data).key;
    const occupied = await submit(nextKey, model, 'other.gcode');
    assert.equal(occupied.status, 409);
    assert.notEqual(JSON.parse(occupied.data).outcome, 'reservation_closed');
    // Simulate a completed job before retrying after a lost response.
    fs.unlinkSync(pendingPath);
    const retry = await submit(key, model);
    assert.equal(retry.status, 201);
    assert.deepEqual(JSON.parse(retry.data), {replayed: true, accepted: true});
    assert.equal((await request(true, cluster)).data, '[]');
    assert.equal(fs.readdirSync(path.join(root, 'spool')).length, 1);
    assert.equal(commands(), 'JOB\n');
    // The first job failed preflight after upload. Keep the refusal in
    // status while the operator submits a corrected file with a fresh key.
    const refusal = path.join(root, 'policy-refusal');
    fs.writeFileSync(refusal, '', {flag: 'wx'});
    const refused = JSON.parse((await request(true, '/api/v1/printer')).data);
    assert.equal(refused.has_error, true);
    assert.equal(refused.diagnostics.error_detail, 'job policy refused G28 on line 3');
    assert.equal(refused.print_start_allowed, true);
    assert.equal(refused.manual_action_allowed, false);
    assert.equal((await restart('POST', 'prepare')).status, 409);
    assert.equal((await submit(nextKey, model, 'other.gcode')).status, 201);
    fs.unlinkSync(refusal);
    assert.equal(commands(), 'JOB\nJOB\n');
    fs.unlinkSync(pendingPath);
    const spool = path.join(root, 'spool');
    const first = path.join(spool, listed[0].name);
    fs.renameSync(first, first + '.backup');
    fs.writeFileSync(first, 'replacement');
    assert.equal((await inspect(listed[0])).status, 409);
    assert.equal((await remove(listed[0])).status, 409);
    assert.equal(fs.readFileSync(first, 'utf8'), 'replacement');
    assert.equal((await remove({...listed[0], name: '../file.gcode'})).status, 400);
    fs.symlinkSync(first, path.join(spool, 'link.gcode'));
    const refreshedFiles = JSON.parse((await stored('0')).data).files;
    assert.equal(refreshedFiles.length, 2);
    const actual = refreshedFiles.find(entry => entry.name === listed[0].name);
    assert.equal((await inspect({...actual, name: 'link.gcode'})).status, 409);
    assert.deepEqual(await inspected(actual), unknown);
    const sample = path.join(spool, unlisted.name);
    const checkSample = async (contents, expected) => {
        fs.writeFileSync(sample, contents);
        const page = JSON.parse((await stored('0')).data);
        const file = page.files.find(item => item.name === unlisted.name);
        assert.deepEqual(await inspected(file), {...unknown, ...expected});
        assert.equal(fs.readFileSync(sample, 'utf8'), contents);
        fs.unlinkSync(sample);
    };
    const limits = ';PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n' +
        ';PRINT.MAX.X:223\n;PRINT.MAX.Y:220\n;PRINT.MAX.Z:205\n';
    await checkSample(limits + ';EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.60\n;PRINT.TIME:456\n' +
        ';EXTRUDER_TRAIN.0.MATERIAL.GUID:506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9\n',
        {nozzle_mm: '0.6', material: 'Generic PLA', print_time_seconds: 456, bounds: 'inside',
            size_x_um: 223000, size_y_um: 220000, size_z_um: 205000});
    await checkSample(';PRINT.MIN.X:105.5\n;PRINT.MIN.Y:50\n;PRINT.MIN.Z:0.2\n' +
        ';PRINT.MAX.X:120.625\n;PRINT.MAX.Y:50\n;PRINT.MAX.Z:10.2008\n',
        {bounds: 'inside', size_x_um: 15125, size_y_um: 0, size_z_um: 10001});
    const curaLimits = limits.replaceAll('PRINT.', 'PRINT.SIZE.');
    await checkSample(curaLimits,
        {bounds: 'inside', size_x_um: 223000, size_y_um: 220000, size_z_um: 205000});
    await checkSample(curaLimits.replace('223', '310'), {bounds: 'outside'});
    await checkSample(limits.replace(';PRINT.MAX.Z:205\n', ''), {bounds: 'outside'});
    await checkSample(limits.replace('220', 'nan'), {bounds: 'outside'});
    await checkSample(limits.replace('MIN.X:0', 'MIN.X:224'), {bounds: 'outside'});
    await checkSample(limits.replace('223', '223.1'), {bounds: 'outside'});
    await checkSample(';PRINT.MIN.X:bad\n;TIME:-1\n;material_guid:private\n;nozzle_size:99\n',
        {bounds: 'outside'});
    await checkSample(';material_guid:' + chosen + '\n', {material: chosen});
    fs.writeFileSync(entry, JSON.stringify({guid: chosen, version: 1,
        brand: 'Workshop', type: 'PETG', color: 'Blau'}));
    await checkSample(';material_guid:' + chosen + '\n', {material: 'Workshop PETG Blau'});
    fs.unlinkSync(entry);
    await checkSample(';'.repeat(131072) + '\n;TIME:456\n', unknown);
    assert.ok(!fs.readdirSync(path.dirname(pendingPath)).includes(path.basename(pendingPath)));
    assert.equal(commands(), 'JOB\nJOB\n');
    const receipt = JSON.parse((await reserve()).data).key;
    const invalid = path.join(spool, 'invalid.gcode');
    fs.writeFileSync(invalid, ';PRINT.MAX.X:999\n' + model);
    const invalidFile = JSON.parse((await stored('0')).data).files.find(entry => entry.name === 'invalid.gcode');
    assert.equal((await inspected(invalidFile)).bounds, 'outside');
    const blocked = await reprint(receipt, invalidFile);
    assert.equal(blocked.status, 422, blocked.data);
    assert.equal(JSON.parse(blocked.data).outcome, 'rejected');
    assert.equal(fs.readFileSync(invalid, 'utf8'), ';PRINT.MAX.X:999\n' + model);
    fs.unlinkSync(invalid);
    for (const condition of ['service-busy', 'idle-reply-lost']) {
        fs.writeFileSync(path.join(root, condition), '');
        assert.equal((await remove(actual)).status, 409);
        assert.equal(fs.existsSync(first), true);
    }
    assert.deepEqual(JSON.parse((await remove(actual)).data), {deleted: true});
    assert.equal(fs.existsSync(first), false);
    assert.equal((await remove(actual)).status, 409);
    assert.equal(commands(), 'JOB\nJOB\n');
    const extra = Array.from({length: 9}, (_, i) => 'part "' + i + '".gcode');
    for (const name of extra) fs.writeFileSync(path.join(spool, name), model);
    const page = JSON.parse((await stored('0')).data);
    assert.equal(page.more, true);
    assert.equal(page.files.length, 8);
    const last = JSON.parse((await stored('8')).data);
    assert.equal(last.more, false);
    assert.deepEqual(page.files.concat(last.files).map(entry => entry.name).sort(),
        [...extra, 'other.gcode'].sort());
    const selection = refreshedFiles.find(entry => entry.name === 'other.gcode');
    assert.equal((await reprint(receipt, selection, false)).status, 403);
    assert.equal((await reprint('bad', selection)).status, 400);
    assert.equal((await reprint(receipt, {...selection, name: '../other.gcode'})).status, 400);
    assert.equal((await reprint(receipt, listed[0])).status, 409);
    assert.equal((await reprint(receipt, {...selection, name: 'link.gcode'})).status, 409);
    const savedPath = path.join(spool, selection.name);
    const savedFile = () => {
        const fd = fs.openSync(savedPath, fs.constants.O_RDONLY | fs.constants.O_NOFOLLOW);
        try {
            const {dev, ino} = fs.fstatSync(fd);
            return {dev, ino, contents: fs.readFileSync(fd, 'utf8')};
        } finally {
            fs.closeSync(fd);
        }
    };
    const original = savedFile();
    assert.equal(original.contents, model);
    fs.writeFileSync(pendingPath, 'corrupt', {flag: 'wx'});
    const conflict = await reprint(receipt, selection);
    assert.equal(conflict.status, 409);
    assert.equal(JSON.parse(conflict.data).outcome, 'rejected');
    fs.unlinkSync(pendingPath);
    // Registration must not roll back the saved file if the queue is locked.
    const busyQueue = fs.openSync(pendingPath + '.lock', 'a', 0o600);
    try {
        assert.equal(spawnSync('flock', ['-xn', '3'],
            {stdio: ['ignore', 'ignore', 'ignore', busyQueue]}).status, 0);
        const busy = await reprint(receipt, selection);
        assert.equal(busy.status, 503);
        assert.equal(JSON.parse(busy.data).outcome, 'rejected');
        assert.deepEqual(savedFile(), original);
    } finally {
        fs.closeSync(busyQueue);
    }
    fs.writeFileSync(refusal, '', {flag: 'wx'});
    const printed = await reprint(receipt, selection);
    fs.unlinkSync(refusal);
    assert.equal(printed.status, 201, printed.data);
    const [job] = JSON.parse((await request(true, cluster)).data);
    assert.equal(job.name, selection.name);
    assert.notEqual(job.uuid, JSON.parse(accepted.data).uuid);
    assert.equal((await reprint(JSON.parse((await reserve()).data).key, selection)).status, 409);
    fs.unlinkSync(pendingPath);
    assert.deepEqual(JSON.parse((await reprint(receipt, selection)).data), {replayed: true, accepted: true});
    assert.equal(commands(), 'JOB\nJOB\nJOB\n');
    assert.deepEqual(savedFile(), original);
    // Lost service reply after accepting Print again. The original
    // reservation remains closed even when the job leaves the queue.
    const finishReprint = uuid => {
        // Claim the fixture record under the native queue lock. Keep it
        // in the private test directory and verify which job was retired.
        const lease = fs.openSync(pendingPath + '.lock', 'a', 0o600);
        try {
            assert.equal(spawnSync('flock', ['-xn', '3'],
                {stdio: ['ignore', 'ignore', 'ignore', lease]}).status, 0);
            const finished = path.join(fs.mkdtempSync(path.join(root, 'finished-')), 'job.json');
            fs.renameSync(pendingPath, finished);
            const records = JSON.parse(fs.readFileSync(finished, 'utf8'));
            assert.deepEqual(records.map(job => job.uuid), [uuid]);
        } finally {
            fs.closeSync(lease);
        }
    };
    const closed = JSON.parse((await reserve()).data).key;
    fs.writeFileSync(path.join(root, 'lose-pending-reply'), '');
    const uncertainPrint = await reprint(closed, selection);
    assert.equal(uncertainPrint.status, 503);
    assert.equal(JSON.parse(uncertainPrint.data).outcome, 'unknown');
    const [prior] = JSON.parse((await request(true, cluster)).data);
    assert.equal(prior.name, selection.name);
    finishReprint(prior.uuid);
    const sent = commands();
    const old = await reprint(closed, selection);
    assert.equal(old.status, 409);
    assert.equal(JSON.parse(old.data).outcome, 'reservation_closed');
    assert.equal(commands(), sent);
    const distinct = await reprint(JSON.parse((await reserve()).data).key, selection);
    assert.equal(distinct.status, 201, distinct.data);
    const [later] = JSON.parse((await request(true, cluster)).data);
    assert.notEqual(later.uuid, prior.uuid);
    assert.equal(commands(), sent + 'JOB\n');
    finishReprint(later.uuid);
    // The service may already be printing in either failure case.
    for (const cause of ['lose-pending-reply', 'fail-receipt-save']) {
        const uncertain = JSON.parse((await reserve()).data).key;
        const before = commands();
        fs.writeFileSync(path.join(root, 'spool', cause + '.gcode'), 'previous job\n');
        fs.writeFileSync(path.join(root, cause), '');
        const lost = await submit(uncertain, model, cause + '.gcode');
        assert.equal(lost.status, 503);
        assert.equal(JSON.parse(lost.data).outcome, 'unknown');
        const [pending] = JSON.parse((await request(true, cluster)).data);
        assert.ok(pending);
        assert.equal(pending.name, cause + '.gcode');
        assert.equal(fs.readFileSync(path.join(root, 'spool', cause + '.gcode'), 'utf8'), model);
        const another = JSON.parse((await reserve()).data).key;
        assert.equal((await submit(another, model, 'unrelated.gcode')).status, 409);
        // Emulate a native Cura action through the proxy.
        const again = await request(true, cluster + '/' + pending.uuid + '/action',
            'PUT', JSON.stringify({action: 'continue'}), {'Content-Type': 'application/json'});
        assert.equal(again.status, 200, again.data);
        assert.match(JSON.parse(again.data).message, /unconfirmed/);
        assert.equal(commands(), before + 'JOB\n');
        fs.unlinkSync(pendingPath);
        const closedUpload = await submit(uncertain, model, cause + '.gcode');
        assert.equal(closedUpload.status, 409);
        assert.equal(JSON.parse(closedUpload.data).outcome, 'reservation_closed');
        assert.equal(commands(), before + 'JOB\n');
    }
    // Register real mismatches. A second browser or the panel can change
    // the queue before this browser confirms its original selection.
    const mismatch = ';EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.8\n' +
        ';EXTRUDER_TRAIN.0.MATERIAL.GUID:e2409626-b5a0-4025-b73e-b58070219259\n' + model;
    const review = async () => JSON.parse((await request(true, jobs)).data);
    const beforeReview = commands();
    for (const action of ['cancel', 'continue', 'lost']) {
        const key = JSON.parse((await reserve()).data).key;
        assert.equal((await submit(key, mismatch, 'review.gcode')).status, 201);
        const {pending, conflict_id: id} = await review();
        assert.match(id, /^[0-9a-f]{64}$/);
        assert.equal(pending[0].configuration_changes_required.length, 2);
        assert.equal((await decision(id, 'cancel', false)).status, 403);
        assert.equal((await decision(id, 'abort')).status, 400);
        const queueFd = fs.openSync(pendingPath, fs.constants.O_RDWR | fs.constants.O_NOFOLLOW);
        try {
            const record = fs.readFileSync(queueFd);
            const offset = record.indexOf('0.8 mm');
            assert.ok(offset >= 0);
            assert.equal(fs.writeSync(queueFd, '0.6 mm', offset), 6);
        } finally {
            fs.closeSync(queueFd);
        }
        assert.equal((await decision(id, 'continue')).status, 409);
        const next = (await review()).conflict_id;
        assert.notEqual(next, id);
        if (action === 'lost') {
            fs.writeFileSync(path.join(root, 'lose-pending-reply'), '');
            const lost = await decision(next, 'continue');
            assert.equal(lost.status, 503);
            assert.equal(JSON.parse(lost.data).outcome, 'unknown');
            assert.equal((await decision(next, 'continue')).status, 503);
        } else {
            if (action === 'cancel') {
                for (const condition of ['service-busy', 'idle-reply-lost']) {
                    fs.writeFileSync(path.join(root, condition), '');
                    assert.equal((await decision(next, action)).status, 409);
                    assert.equal((await review()).conflict_id, next);
                }
                fs.writeFileSync(path.join(root, 'refuse-idle-abort'), '');
            }
            assert.equal((await decision(next, action)).status, 200);
            if (action === 'cancel') fs.unlinkSync(path.join(root, 'refuse-idle-abort'));
            assert.equal((await decision(next, action)).status, 409);
            assert.equal((await review()).conflict_id, undefined);
        }
        if (action !== 'cancel') fs.unlinkSync(pendingPath);
        else assert.equal(fs.existsSync(pendingPath), false);
    }
    assert.equal(commands(), beforeReview + 'JOB\nJOB\n');
    assert.equal((await release('check', false)).status, 403);
    assert.equal((await release('https://other.invalid')).status, 400);
    assert.equal((await release('check\x00')).status, 400);
    assert.equal(fs.existsSync(path.join(root, 'release-count')), false);
    // The fixture timeout is shorter than the HTTP deadline. A stall
    // must return 503 and the next explicit request must still work.
    for (const mode of ['release-fail', 'release-stall']) {
        const flag = path.join(root, mode);
        fs.writeFileSync(flag, '');
        assert.equal((await release('check')).status, 503, mode);
        fs.unlinkSync(flag);
    }
    const releaseReply = await release('check');
    assert.equal(releaseReply.status, 200);
    assert.deepEqual(JSON.parse(releaseReply.data), { result: 'none', stable: '' });
    assert.equal(fs.readFileSync(path.join(root, 'release-count'), 'utf8'), '...');
    // Settings names the card's state from the readings the touchscreen uses.
    // Naming it never accepts a card, and maintenance is not cut short by
    // advice to take the card out.
    async function cardStates() {
        const problem = async () => JSON.parse((await request(true, admin)).data).card_problem;
        const card = path.join(root, 'sys/class/block/mmcblk0');
        const receipt = path.join(root, 'etc/deneb/card.cid');
        fs.chmodSync(path.dirname(receipt), 0o755); // As installed, whatever this host's umask.
        const set = values => Object.entries(values).forEach(([name, value]) =>
            fs.writeFileSync(path.join(card, name), value + '\n'));
        assert.equal(await problem(), 'missing');
        fs.mkdirSync(path.join(card, 'device'), {recursive: true});
        set({'device/type': 'SD', 'device/cid': 'a'.repeat(32), dev: '179:0', size: 7812499, ro: 0});
        assert.equal(await problem(), 'too_small');
        set({size: 7812500});
        assert.equal(await problem(), 'no_volume');
        set({ro: 1});
        assert.equal(await problem(), 'read_only');
        // An exclusive create fails if one of these readings had accepted the card.
        fs.writeFileSync(receipt, 'b'.repeat(32), {mode: 0o600, flag: 'wx'});
        assert.equal(await problem(), 'changed');
        const maintenance = fs.openSync(path.join(root, 'tmp/deneb-maintenance.lock'), 'a', 0o600);
        assert.equal(spawnSync('flock', ['-xn', '3'],
            {stdio: ['ignore', 'ignore', 'ignore', maintenance]}).status, 0);
        assert.equal(await problem(), 'unavailable');
        fs.closeSync(maintenance);
        assert.equal(await problem(), 'changed');
        assert.equal(fs.readFileSync(receipt, 'utf8'), 'b'.repeat(32));
        fs.unlinkSync(receipt);
        fs.rmSync(path.join(root, 'sys'), {recursive: true});
    }
    // Reformat: HTTPS only, an explicit prepare step, and a confirmation.
    // This fixture, like every image build, has no block-device backend.
    assert.equal(JSON.parse((await request(true, admin)).data).format, false);
    await cardStates();
    assert.equal(await readPolicy(), false);
    for (const tls of [false, null]) assert.equal((await setPolicy('on', {}, tls)).status, 403);
    for (const invalid of ['', 'ON', '1', 'on\n', 'off\0on'])
        assert.equal((await setPolicy(invalid)).status, 400);
    assert.equal((await setPolicy('on', {'Content-Type': 'application/json'})).status, 400);
    fs.writeFileSync(path.join(root, 'fail-worker-start'), '');
    const unstarted = await setPolicy('on');
    assert.equal(unstarted.status, 503);
    assert.equal(JSON.parse(unstarted.data).outcome, 'rejected');
    // Exclusive creation also verifies that the rejected save left no policy file.
    fs.writeFileSync(policy, 'invalid\n', {flag: 'wx', mode: 0o600});
    assert.equal(await readPolicy(), null);
    const blockedWrite = path.join(root, 'etc/deneb/.reject-job-warnings.tmp');
    fs.mkdirSync(blockedWrite);
    const notSaved = await setPolicy('on');
    assert.equal(notSaved.status, 503);
    assert.deepEqual(JSON.parse(notSaved.data), {outcome: 'unknown'});
    assert.equal(fs.readFileSync(policy, 'utf8'), 'invalid\n');
    fs.rmdirSync(blockedWrite);
    const strict = await setPolicy('on');
    assert.equal(strict.status, 200);
    assert.deepEqual(JSON.parse(strict.data), {saved: true, reject_job_warnings: true});
    assert.equal(fs.readFileSync(policy, 'utf8'), '1\n');
    assert.equal(await readPolicy(), true);
    for (const [secure, headers] of [[false, {}], [false, {'X-Deneb-HTTPS': '1'}]]) {
        assert.equal((await sdFormat('POST', 'prepare', secure, headers)).status, 403);
        assert.equal((await sdFormat('PUT', confirmation, secure, headers)).status, 403);
    }
    for (const invalid of ['', 'format', 'prepare\n', 'prepare\x00'])
        assert.equal((await sdFormat('POST', invalid)).status, 400);
    for (const invalid of ['', 'yes', confirmation.toUpperCase(), confirmation + '\n'])
        assert.equal((await sdFormat('PUT', invalid)).status, 400);
    const unsupported = await sdFormat('POST', 'prepare');
    assert.equal(unsupported.status, 409);
    assert.equal(JSON.parse(unsupported.data).outcome, 'rejected');
    assert.equal((await sdFormat('PUT', confirmation)).status, 409);
    // No sound by default. Only the preference file is used by this API.
    assert.equal(await readSound(), false);
    for (const tls of [false, null]) assert.equal((await setSound('on', {}, tls)).status, 403);
    for (const invalid of ['', 'ON', '1', 'on\n', 'off\0on'])
        assert.equal((await setSound(invalid)).status, 400);
    assert.equal((await setSound('on', {'Content-Type': 'application/json'})).status, 400);
    fs.writeFileSync(path.join(root, 'fail-worker-start'), '');
    const notStarted = await setSound('on');
    assert.equal(notStarted.status, 503);
    assert.equal(JSON.parse(notStarted.data).outcome, 'rejected');
    // Exclusive creation also verifies that the rejected save left no preference.
    fs.writeFileSync(sound, 'invalid\n', {flag: 'wx', mode: 0o600});
    assert.equal(await readSound(), null);
    fs.mkdirSync(path.join(root, 'etc/deneb/.touch-sound.tmp'));
    const uncertain = await setSound('on');
    assert.equal(uncertain.status, 503);
    assert.deepEqual(JSON.parse(uncertain.data), {outcome: 'unknown'});
    assert.equal(fs.readFileSync(sound, 'utf8'), 'invalid\n');
    fs.rmdirSync(path.join(root, 'etc/deneb/.touch-sound.tmp'));
    const enabled = await setSound('on');
    assert.equal(enabled.status, 200);
    assert.deepEqual(JSON.parse(enabled.data), {saved: true, touch_sound: true});
    assert.equal(fs.readFileSync(sound, 'utf8'), '1\n');
    assert.equal(await readSound(), true);
    assert.equal(JSON.parse((await request(true, admin)).data).ssh, false);
    for (const invalid of ['start', 'on\x00', 'on\n', ''])
        assert.equal((await changeSSH(invalid)).status, 400);
    assert.equal((await changeSSH('on')).status, 200);
    assert.equal(JSON.parse((await request(true, admin)).data).ssh, true);
    assert.equal(fs.readFileSync(path.join(root, 'setting'), 'utf8').trim(), '1');
    assert.equal(fs.existsSync(path.join(root, 'enabled')), true);
    assert.equal((await changeSSH('off')).status, 200);
    fs.writeFileSync(path.join(root, 'fail-start'), '');
    const failedStart = await changeSSH('on');
    assert.equal(failedStart.status, 503);
    assert.equal(JSON.parse(failedStart.data).outcome, 'unknown');
    assert.equal(fs.readFileSync(path.join(root, 'setting'), 'utf8').trim(), '0');
    assert.equal(fs.existsSync(path.join(root, 'enabled')), false);
    assert.equal(JSON.parse((await request(true, admin)).data).ssh, false);
    // The event loop consumed the invitation before the worker failed.
    const spent = issue();
    fs.writeFileSync(path.join(root, 'fail-worker-start'), '');
    const failedWorker = await password(spent + '\ntest example');
    assert.equal(failedWorker.status, 503);
    assert.deepEqual(JSON.parse(failedWorker.data), {outcome: 'rejected', pairing_consumed: true});
    assert.equal(fs.existsSync(path.join(root, 'changed')), false);
    assert.equal((await password(spent + '\ntest example')).status, 403);
    const fresh = issue();
    for (const invalid of ['', 'short', '          ', 'x'.repeat(64), 'double\nline', 'body\x00cut'])
        assert.equal((await password(fresh + '\n' + invalid)).status, 400);
    assert.equal((await password('\ntest example')).status, 403);
    assert.equal(fs.existsSync(path.join(root, 'changed')), false);
    assert.equal((await password(fresh + '\ntest example')).status, 200);
    assert.equal(fs.existsSync(path.join(root, 'changed')), true);
    assert.equal((await password(fresh + '\ntest example')).status, 403);
    // Swap only the document root while the same proxy continues serving both APIs.
    // A previous touchscreen executable treats unknown commands as
    // normal startup. Never run it to discover its capabilities.
    assert.equal(await usbJobs(), undefined);
    assert.equal((await usbRoot()).status, 403);
    assert.equal(fs.existsSync(path.join(root, 'usb-calls')), false);
    fs.writeFileSync(path.join(root, 'usr/share/deneb/usb-jobs'), '');
    assert.equal(await usbUpdates(), undefined);
    assert.equal((await request(true, admin + '/usb', 'POST', 'updates',
        {...web, 'Content-Type': 'text/plain'})).status, 403);
    fs.writeFileSync(path.join(root, 'usr/share/deneb/usb-updates'), '');
    assert.equal(await usbVersions(), undefined);
    assert.equal((await compareVersions()).status, 403);
    assert.equal(fs.existsSync(path.join(root, 'usb-calls')), false);
    fs.writeFileSync(versionsMarker, '');
    const pendingPages = www + '.next';
    fs.writeFileSync(pendingPages, 'unrelated');
    assert.notEqual(spawnSync(pages, ['off'], { cwd: root }).status, 0);
    assert.equal(fs.readFileSync(pendingPages, 'utf8'), 'unrelated');
    fs.unlinkSync(pendingPages);
    fs.symlinkSync('../usr/share/deneb/empty', pendingPages);
    for (const visible of [false, true]) {
        assert.equal(spawnSync(pages, [visible ? 'on' : 'off'], { cwd: root }).status, 0);
        assert.equal(await usbJobs(), visible ? true : undefined);
        assert.equal(await usbUpdates(), visible ? true : undefined);
        assert.equal(await usbVersions(), visible ? true : undefined);
        if (!visible) assert.equal((await compareVersions()).status, 403);
        assert.equal((await usbRoot()).status, visible ? 409 : 403);
        for (const page of ['/index.html', '/legal/README.txt'])
            assert.equal((await request(true, page)).status, visible ? 200 : 404, page);
        assert.equal(await readSound(), visible ? true : undefined);
        if (!visible) assert.equal((await setSound('off')).status, 403);
        assert.equal((await request(true, admin)).status, 200);
        assert.equal(await readPolicy(), visible ? true : undefined);
        if (!visible) assert.equal((await setPolicy('off')).status, 403);
        assert.equal((await request(false, cluster)).data, '[]');
    }
    // The panel hides the pages after the request was accepted, just before
    // the save takes the admin lock. The save is refused and changes nothing.
    const hideAtLock = path.join(root, 'hide-pages-at-admin-lock');
    for (const [save, file] of [[setSound, sound], [setPolicy, policy]]) {
        const before = fs.readFileSync(file, 'utf8');
        fs.writeFileSync(hideAtLock, '');
        assert.equal((await save(before === '1\n' ? 'off' : 'on')).status, 403);
        assert.equal(fs.existsSync(hideAtLock), false);
        assert.equal(fs.readlinkSync(www), '../usr/share/deneb/empty');
        assert.equal(fs.readFileSync(file, 'utf8'), before);
        assert.equal(spawnSync(pages, ['on'], { cwd: root }).status, 0);
    }
    // Use the installed configuration. All four TLS streams must coexist
    // with same-origin REST and native HTTP Cura clients.
    function descriptors(child) {
        return fs.readdirSync('/proc/' + child.pid + '/fd').length;
    }
    // lighttpd logs "server started" before it opens its event and splice
    // descriptors, and its stat cache keeps static files open for seconds.
    // Its sockets alone show the client and API connections it holds.
    function sockets(child) {
        const dir = '/proc/' + child.pid + '/fd';
        return fs.readdirSync(dir).filter(fd => {
            try { return fs.readlinkSync(path.join(dir, fd)).startsWith('socket:'); }
            catch { return false; }
        }).length;
    }
    async function until(check, reason) {
        for (let i = 0; i < 300; ++i) {
            if (check()) return;
            await delay(20);
        }
        assert.fail(reason);
    }
    async function connectFour() {
        const streams = await Promise.all(Array.from({length: 4}, async () => {
            const event = await request(true, '/api/v1/deneb/events', 'GET', '', {}, true, true);
            assert.equal(event.status, 200);
            assert.match(event.res.headers['cache-control'], /no-store/);
            assert.match(event.data, /^data: /);
            return event.res;
        }));
        const full = await request(true, '/api/v1/deneb/events');
        assert.equal(full.status, 503, 'fifth stream must receive an explicit rejection');
        assert.match(full.headers['cache-control'], /no-store/);
        // The refusal reaches the client before the API closes that
        // connection. Callers count descriptors next, so wait for the close.
        await until(() => descriptors(owner) === base + 4, 'the refused fifth stream stayed open');
        return streams;
    }
    await until(() => descriptors(owner) === base && sockets(proxy) === proxyBase,
        'prior requests did not drain before opening streams');
    const streams = await connectFour();
    assert.equal(descriptors(owner), base + 4);
    assert.ok(sockets(proxy) >= proxyBase + 4);
    fs.writeFileSync(path.join(root, 'hold'), '');
    const slow = password(issue() + '\ntest example');
    slow.catch(() => {});
    await until(() => fs.existsSync(path.join(root, 'waiting')), 'password helper did not start');
    // The helper is waiting for this test. No response can depend on its exit.
    const busy = await request(true, admin);
    assert.equal(busy.status, 503);
    assert.equal((await setPolicy('off')).status, 503);
    assert.equal(JSON.parse(busy.data).outcome, 'rejected');
    assert.equal((await setSound('off')).status, 503);
    const keepalive = Promise.all(streams.map(stream => once(stream, 'data')));
    const [rest, cura] = await Promise.all([request(true, '/api/v1/printer'), request(false, cluster)]);
    assert.equal(rest.status, 200);
    assert.equal(cura.data, '[]');
    assert.match(rest.headers['cache-control'], /no-store/);
    await keepalive;
    fs.unlinkSync(path.join(root, 'hold'));
    assert.equal((await slow).status, 200);
    for (const stream of streams) stream.destroy();
    await until(() => descriptors(owner) === base && sockets(proxy) === proxyBase,
        'first disconnect did not release API and proxy descriptors');

    async function checkTravel(occupied) {
        const position = '/api/v1/printer/heads/0/position';
        const state = JSON.parse((await request(true, '/api/v1/printer')).data);
        assert.equal(state.plate_waiting, occupied);
        assert.equal(state.manual_action_allowed, true);
        assert.equal((await request(true, position)).status, 200);
        for (const [method, body] of [['PUT', {x: 1}], ['POST', {action: 'home'}],
            ['POST', {action: 'bed_up'}]]) {
            const reply = await request(true, position, method, JSON.stringify(body), web);
            assert.equal(reply.status, occupied ? 409 : 200, reply.data);
            if (occupied) assert.match(JSON.parse(reply.data).message, /plate.*touchscreen/);
        }
    }
    await checkTravel(false);
    const plateMarker = path.join(root, 'fixture-occupied-plate');
    for (const signal of ['SIGTERM', 'SIGKILL']) {
        const interrupted = await connectFour();
        const stopped = once(owner, 'exit');
        owner.kill(signal);
        assert.deepEqual(await stopped, signal === 'SIGTERM' ? [0, null] : [null, signal]);
        assert.equal(fs.existsSync(socket), signal === 'SIGKILL', 'socket cleanup after ' + signal);
        const help = await request(true, '/maintenance.html');
        assert.equal(help.status, 200);
        assert.match(help.data, /Check the printer screen/);
        assert.equal(help.headers['cache-control'], 'no-store');
        await until(() => interrupted.every(stream => stream.destroyed) &&
            sockets(proxy) === proxyBase, signal + ' retained a stream');

        if (signal === 'SIGTERM') fs.writeFileSync(plateMarker, '');
        else fs.unlinkSync(plateMarker);
        owner = await startApi();
        await checkTravel(signal === 'SIGTERM');
        const reconnected = await connectFour();
        const inode = fs.statSync(socket).ino;
        const duplicate = spawnSync(api, [], {
            cwd: root, timeout: 2000, killSignal: 'SIGKILL', encoding: 'utf8'
        });
        assert.equal(duplicate.status, 1, 'second API owner was not rejected after ' + signal);
        assert.match(duplicate.stderr, /failed to create listen socket/);
        assert.equal(fs.statSync(socket).ino, inode, 'second API owner replaced the live socket');
        assert.equal(descriptors(owner), base + 4);
        const [printer, curaPoll] = await Promise.all([request(true, '/api/v1/printer'), request(false, cluster)]);
        assert.equal(printer.status, 200);
        assert.equal(curaPoll.status, 200);
        assert.equal(curaPoll.data, '[]');
        for (const stream of reconnected) stream.destroy();
        await until(() => descriptors(owner) === base && sockets(proxy) === proxyBase,
            'reconnect after ' + signal + ' did not release API and proxy descriptors');
    }

    assert.equal(await pair(JSON.parse(body), issue()), 200);
    assert.equal(await pair(open, issue()), 401);
    assert.equal((await request(false, auth, 'POST', body)).status, 403);
    assert.equal((await request(null, auth, 'POST', body, web)).status, 403);
    await require('./check_restart.cjs')(root, request, web, body, async freshBoot => {
        const stopped = once(owner, 'exit');
        owner.kill('SIGTERM');
        assert.deepEqual(await stopped, [0, null]);
        // Only a simulated new boot replaces the fixture's tmpfs marker.
        if (freshBoot) fs.unlinkSync(path.join(root, 'tmp/deneb-maintenance.lock'));
        owner = await startApi();
    });
    const login = await request(true, auth, 'POST', body, web);
    assert.equal(login.status, 200);
    const { token } = JSON.parse(login.data);
    assert.ok(token);
    const session = {Authorization: 'Bearer ' + token};
    assert.equal(await usbJobs(), undefined);
    assert.equal((await usbRoot()).status, 401);
    assert.equal(await usbUpdates(), undefined);
    assert.equal((await request(true, admin + '/usb', 'POST', 'updates',
        {...web, 'Content-Type': 'text/plain'})).status, 401);
    assert.equal(await usbVersions(), undefined);
    assert.equal((await compareVersions()).status, 401);
    assert.equal(await usbJobs({...web, ...session}), true);
    assert.equal(await usbUpdates({...web, ...session}), true);
    assert.equal(await usbVersions({...web, ...session}), true);
    await require('./check_usb.cjs')(root, request, {...web, ...session}, until);
    fs.unlinkSync(usbPanel);
    assert.equal(await usbJobs({...web, ...session}), undefined);
    assert.equal(await usbUpdates({...web, ...session}), undefined);
    assert.equal(await usbVersions({...web, ...session}), undefined);
    // Stock Cura sends no Deneb credentials, even with a Web UI password.
    await curaSave(false, '', 3);
    await curaSave(false, '/', 4);
    await curaSave(true, '/profile', 5);
    assert.equal((await material(null, session, '', 6)).status, 403);
    assert.equal((await material(true, {Authorization: 'Bearer invalid'}, '/', 6)).status, 403);
    assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version: 5});
    assert.equal((await material(true, session, '', 6)).status, 200);
    assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version: 6});
    assert.equal((await ack('1')).status, 401);
    assert.equal((await ack('1', session)).status, 409);
    assert.equal((await jog('POST', 'feed')).status, 401);
    assert.equal((await release('check')).status, 401);
    assert.equal(fs.readFileSync(path.join(root, 'release-count'), 'utf8'), '...');
    assert.equal((await release('check', true, {Authorization: 'Bearer ' + token})).status, 200);
    assert.equal(fs.readFileSync(path.join(root, 'release-count'), 'utf8'), '....');
    assert.equal((await wifi(fixture)).status, 401);
    for (const headers of [{}, {Authorization: 'Bearer invalid'}])
        assert.equal((await setPolicy('off', headers)).status, 401);
    assert.equal(await readPolicy(session), true, 'policy must survive API restart');
    const restoreWarnings = await setPolicy('off', session);
    assert.equal(restoreWarnings.status, 200);
    assert.deepEqual(JSON.parse(restoreWarnings.data), {saved: true, reject_job_warnings: false});
    assert.equal(await readPolicy(session), false);
    assert.equal(fs.readFileSync(policy, 'utf8'), '0\n');
    assert.equal((await request(true, diagnostics)).status, 401);
    assert.equal((await request(true, setupProfile)).status, 401);
    assert.equal((await inspect(selection)).status, 401);
    assert.equal((await inspect(selection, true, session)).status, 200);
    assert.equal((await request(true, setupProfile, 'GET', '', session)).status, 200);
    for (const headers of [{}, {Authorization: 'Bearer invalid'}]) {
        const denied = await request(true, jobs, 'GET', '', headers);
        assert.equal(denied.status, 401);
        assert.doesNotMatch(denied.data, /private\.gcode/);
    }
    await require('./check_activity.cjs')(root, request, web, session);
    const ownerJobs = await request(true, jobs, 'GET', '', {Authorization: 'Bearer ' + token});
    assert.equal(ownerJobs.status, 200);
    assert.deepEqual(JSON.parse(ownerJobs.data).history, saved);
    await require('./check_notices.cjs')(root, request, web, token);
    assert.doesNotMatch((await request(true, cluster)).data, /private\.gcode/);
    assert.equal((await wifi(fixture, {Authorization: 'Bearer ' + token})).status, 200);
    assert.equal((await request(true, diagnostics, 'GET', '', {Authorization: 'Bearer ' + token})).status, 200);
    assert.equal((await password('\ntest example')).status, 401);
    assert.equal((await changeSSH('off')).status, 401);
    assert.equal((await setSound('off')).status, 401);
    assert.equal(await readSound(session), true, 'saved preference must survive API restarts');
    const disabled = await setSound('off', session);
    assert.equal(disabled.status, 200);
    assert.deepEqual(JSON.parse(disabled.data), {saved: true, touch_sound: false});
    assert.equal(await readSound(session), false);
    assert.equal(fs.readFileSync(sound, 'utf8'), '0\n');
    assert.equal((await sdFormat('POST', 'prepare')).status, 401);
    assert.equal((await sdFormat('PUT', confirmation)).status, 401);
    assert.equal((await sdFormat('PUT', confirmation, true, {Authorization: 'Bearer invalid'})).status, 401);
    // Check the latest attempt before another write can rotate the 128 records.
    const auditFile = path.join(root, 'deneb-remote.activity');
    assert.match(fs.readFileSync(auditFile, 'utf8').slice(-64), /denied settings put/);
    assert.equal((await sdFormat('POST', 'prepare', true, {Authorization: 'Bearer ' + token})).status, 409);
    fs.writeFileSync(path.join(root, 'fail-worker-start'), '');
    const signedIn = await password('\ntest example', {Authorization: 'Bearer ' + token});
    assert.equal(signedIn.status, 503);
    assert.equal(JSON.parse(signedIn.data).outcome, 'rejected');
    assert.equal(JSON.parse(signedIn.data).pairing_consumed, undefined);
    assert.equal((await password('\ntest example', {Authorization: 'Bearer ' + token})).status, 200);
    const audit = fs.readFileSync(auditFile, 'utf8');
    assert.match(audit.slice(-64), /routed settings put/);
    assert.ok(audit.length <= 8192 && audit.length % 64 === 0);
    for (const line of audit.trimEnd().split('\n'))
        assert.match(line, /^\d+ (denied|routed) (settings|printer|cluster|job) (post|put|delete) *$/);
    const events = '/api/v1/deneb/events?token=';
    const event = await request(true, events + encodeURIComponent(token), 'GET', '', {}, true, true);
    assert.equal(event.status, 200);
    assert.match(event.data, /^data: /);
    const second = await request(true, auth, 'POST', body, web);
    assert.equal(second.status, 200);
    const otherSession = { Authorization: 'Bearer ' + JSON.parse(second.data).token };
    const next = JSON.stringify({ password: randomBytes(16).toString('hex') });
    const clock = path.join(root, 'login-clock-ms');
    const advanceTo = ms => fs.writeFileSync(clock, String(ms));
    const signIn = value => request(true, auth, 'POST', value, web);
    async function fourFailures() {
        for (let i = 0; i < 4; ++i)
            assert.equal((await signIn(next)).status, 401);
    }
    async function limited(value, seconds) {
        const reply = await signIn(value);
        assert.equal(reply.status, 429);
        assert.equal(reply.headers['retry-after'], String(seconds));
        assert.equal(reply.headers['cache-control'], 'no-store');
        assert.equal(JSON.parse(reply.data).retry_after, seconds);
        assert.equal(JSON.parse(reply.data).token, undefined);
    }
    advanceTo(1000);
    await fourFailures();
    advanceTo(61000); // Old failures expire. A successful sign-in resets the count too.
    await fourFailures();
    assert.equal((await signIn(body)).status, 200);
    assert.equal((await signIn('{}')).status, 400);
    await fourFailures();
    await limited(next, 15);
    assert.equal((await request(false, cluster)).status, 200);
    assert.equal((await request(true, '/api/v1/print_job/state', 'PUT', 'abort', { ...web, ...session })).status, 200);
    assert.match(commands(), /ABORT\n$/);
    advanceTo(75999);
    await limited(body, 1); // Even a correct password waits, without extending the deadline.
    advanceTo(76000);
    assert.equal((await signIn(body)).status, 200);
    await fourFailures();
    await limited(next, 15);
    assert.equal((await request(true, setup, 'POST', next, web)).status, 401);
    fs.writeFileSync(path.join(root, 'short-random-read'), '');
    const failedChange = await request(true, setup, 'POST', next, { ...web, ...session });
    assert.equal(failedChange.status, 503);
    assert.equal(JSON.parse(failedChange.data).token, undefined);
    assert.equal((await request(true, jobs, 'GET', '', session)).status, 200);
    assert.equal((await request(true, jobs, 'GET', '', otherSession)).status, 200);
    assert.equal(event.res.destroyed, false);
    await limited(body, 15); // A refused access change cannot reset the limit.

    const changed = await request(true, setup, 'POST', next, { ...web, ...session });
    assert.equal(changed.status, 200);
    const replacement = { Authorization: 'Bearer ' + JSON.parse(changed.data).token };
    for (const old of [session, otherSession])
        assert.equal((await request(true, jobs, 'GET', '', old)).status, 401);
    assert.equal((await request(true, events + token)).status, 401);
    assert.equal((await request(true, jobs, 'GET', '', replacement)).status, 200);
    assert.equal((await request(true, auth, 'POST', body, web)).status, 401);
    assert.equal((await request(true, auth, 'POST', next, web)).status, 200);

    // Digest accepts the same password, so it shares the limit.
    const verify = '/api/v1/auth/verify';
    const right = JSON.parse(next).password;
    const digest = (url = verify, headers = {}) => request(true, url, 'GET', '', headers);
    async function challenge() {
        const reply = await digest();
        assert.equal(reply.status, 401);
        return reply.headers['www-authenticate'];
    }
    const answer = async (given, secret, { uri = verify, user = 'operator', method = 'GET' } = {}) =>
        ({ Authorization: await digestAnswer(given, user, secret, method, uri) });
    async function wrongDigests(count) {
        const given = await challenge();
        for (let i = 0; i < count; ++i)
            assert.equal((await digest(verify, await answer(given, 'wrong' + i))).status, 401);
    }
    async function digestPaused(headers, seconds, url = verify, method = 'GET', body = '') {
        const reply = await request(true, url, method, body, headers);
        assert.equal(reply.status, 429);
        assert.equal(reply.headers['retry-after'], String(seconds));
        assert.equal(reply.headers['www-authenticate'], undefined, 'a challenge invites an automatic retry');
        assert.equal(JSON.parse(reply.data).retry_after, seconds);
    }
    advanceTo(200000);
    let given = await challenge();
    // The uri may carry the query or omit it.
    for (const [url, uri] of [[verify, verify], [verify + '?a=1', verify + '?a=1'], [verify + '?a=1', verify]])
        assert.equal((await digest(url, await answer(given, right, { uri }))).status, 200, uri);
    // None of these checks a password, so none counts.
    const change = (from, to) => async fresh =>
        [verify, { Authorization: (await answer(fresh, right)).Authorization.replace(from, to) }];
    const uncounted = {
        'another path': async fresh => [jobs, await answer(fresh, right)],
        'longer path': async fresh => [verify, await answer(fresh, right, { uri: verify + '/' })],
        'no path': change(/uri="[^"]*"/, 'uri="https://deneb.local"'),
        'unknown nonce': async fresh =>
            [verify, await answer(fresh.replace(/nonce="[^"]*"/, 'nonce="' + '0'.repeat(63) + '"'), right)],
        'unknown user': async fresh => [verify, await answer(fresh, right, { user: 'someone' })],
        'short response': change(/response="[^"]*"/, 'response=""'),
        'invalid response': change(/response="[^"]*"/, 'response="' + 'z'.repeat(32) + '"'),
        'no cnonce': change(/cnonce="[^"]*", /, ''),
        'oversized cnonce': change(/cnonce="[^"]*"/, 'cnonce="' + 'x'.repeat(64) + '"'),
        'oversized header': async fresh => [verify, await answer(fresh + ', opaque="' + 'x'.repeat(300) + '"', right)]
    };
    for (const [name, make] of Object.entries(uncounted)) {
        const [url, headers] = await make(await challenge());
        for (let i = 0; i < 2; ++i) {
            const refused = await digest(url, headers);
            assert.equal(refused.status, 401, name);
            assert.ok(refused.headers['www-authenticate'], name);
        }
    }
    // Config is public, but shows the USB pages only to a right answer.
    const config = '/api/v1/deneb/config';
    const usbWith = async secret => usbJobs(await answer(given, secret, { uri: config }));
    fs.writeFileSync(usbPanel, '#!/bin/sh\nexit 1\n', { mode: 0o700 });
    given = await challenge();
    assert.equal(await usbWith(right), true);
    // A right Digest answer does not clear wrong ones. Both sign-ins add up.
    await wrongDigests(3);
    // curl signs only a path. With an absolute uri its answer is wrong, but it
    // names this path. It must count, or the pause below starts too late.
    const absolute = (await answer(given, right)).Authorization.replace('uri="', 'uri="https://deneb.local');
    assert.equal((await digest(verify, { Authorization: absolute })).status, 401);
    assert.equal((await digest(verify, await answer(given, right))).status, 200);
    await limited(JSON.stringify({ password: 'wrong' }), 15);
    // During the pause a right answer looks like a wrong one everywhere.
    for (const secret of [right, 'wrong']) {
        await digestPaused(await answer(given, secret), 15);
        for (const uri of [setup, '/api/v1/auth/request'])
            await digestPaused({ ...web, ...await answer(given, secret, { uri, method: 'POST' }) }, 15, uri, 'POST', next);
        assert.equal(await usbWith(secret), undefined);
    }
    fs.unlinkSync(usbPanel);
    assert.equal((await digest(jobs, replacement)).status, 200);
    assert.equal((await digest(jobs, { Authorization: 'Bearer invalid' })).status, 401);
    assert.equal((await request(false, cluster)).status, 200);
    advanceTo(214999);
    await digestPaused(await answer(given, right), 1);
    advanceTo(215000);
    assert.equal((await digest(verify, await answer(given, right))).status, 200);
    // Five wrong Digest answers alone also pause Web sign-in.
    await wrongDigests(4);
    await digestPaused(await answer(given, 'wrong'), 15);
    await limited(next, 15);
    // Pairing works during the pause and replaces the Digest credentials.
    const paired = await pairCura({ ...web, ...replacement });
    assert.equal(paired.status, 200);
    advanceTo(230000);
    const issued = JSON.parse(paired.data);
    given = await challenge();
    const pairedAnswer = await answer(given, issued.key, { user: issued.id });
    assert.ok(pairedAnswer.Authorization.length > 255, 'a paired client needs the larger header limit');
    assert.equal((await digest(verify, pairedAnswer)).status, 200);
    assert.equal((await digest(verify, await answer(given, right))).status, 401);
    fs.unlinkSync(clock);
    await until(() => event.res.destroyed, 'prior live status feed stayed open');

    // Restoring password protection must not restore tokens issued before
    // or during Open Access, even when the stored password is reused.
    const digestAs = async (secret, user = 'operator') =>
        (await digest(verify, await answer(await challenge(), secret, { user }))).status;
    const unlock = headers => request(true, setup, 'POST', JSON.stringify(open), { ...web, ...headers });
    let unlocked = await unlock(replacement);
    assert.equal(unlocked.status, 200);
    assert.equal(await pair({ auth_required: true }, issue()), 200);
    assert.equal(await digestAs(issued.key, issued.id), 200, 'a client paired by the owner stays paired');
    // In Open Access anyone may ask for Digest credentials. They end with it,
    // also when a build that did not note their origin saved them.
    let guest;
    for (const earlier of [true, false]) {
        unlocked = await unlock(await accessSession(next));
        assert.equal(unlocked.status, 200);
        assert.equal((await request(true, jobs)).status, 200);
        guest = JSON.parse((await pairCura(web)).data);
        if (earlier) {
            fs.writeFileSync(path.join(root, 'web-auth.conf'),
                             readAccessFile().toString().replace(/^digest_guest=.*\n/m, ''));
            await restartApi();
        }
        assert.equal(await pair({ auth_required: true }, issue()), 200);
        assert.equal(await digestAs(guest.key, guest.id), 401);
    }
    assert.equal((await request(true, jobs, 'GET', '', replacement)).status, 401);
    assert.equal((await request(true, events + JSON.parse(unlocked.data).token)).status, 401);
    assert.equal((await request(true, cluster)).data, '[]');

    async function restartApi() {
        const exited = once(owner, 'exit');
        owner.kill('SIGTERM');
        assert.deepEqual(await exited, [0, null]);
        owner = await startApi();
    }
    async function accessSession(password) {
        const reply = await request(true, auth, 'POST', password, web);
        assert.equal(reply.status, 200);
        return { ...web, Authorization: 'Bearer ' + JSON.parse(reply.data).token };
    }
    await restartApi();
    assert.equal(await digestAs(guest.key, guest.id), 401);
    let access = await accessSession(next);
    assert.equal(await digestAs(right), 200);
    // Open Access did not give the owner's own Digest sign-in to anyone.
    assert.equal((await unlock(access)).status, 200);
    assert.equal(await pair({ auth_required: true }, issue()), 200);
    assert.equal(await digestAs(right), 200);
    access = await accessSession(next);
    const pairing = await pairCura(access);
    assert.equal(pairing.status, 200);
    const { id, key: pairingKey } = JSON.parse(pairing.data);
    assert.ok(id && pairingKey);
    const checkCura = async () => JSON.parse((await request(true, '/api/v1/auth/check/' + id)).data).message;
    const accessOriginal = readAccessFile();
    fs.writeFileSync(path.join(root, 'short-random-read'), '');
    assertNotSaved(await pairCura(access), 'rejected');
    for (const change of [() => pairCura(access),
        () => request(true, setup, 'POST', body, access),
        () => request(true, setup, 'POST', JSON.stringify(open), access)]) {
        fs.writeFileSync(path.join(root, 'fail-auth-file-sync'), '');
        assertNotSaved(await change(), 'rejected');
        assert.ok(accessOriginal.equals(readAccessFile()));
        assert.equal(fs.existsSync(staging), false);
        assert.equal((await request(true, jobs)).status, 401);
        assert.equal((await request(true, jobs, 'GET', '', access)).status, 200);
        assert.equal(await checkCura(), 'authorized');
    }
    await restartApi();
    assert.equal(await checkCura(), 'authorized');
    const restored = await accessSession(next);
    fs.writeFileSync(path.join(root, 'fail-auth-directory-sync'), '');
    assertNotSaved(await request(true, setup, 'POST', body, restored), 'unknown');
    assert.equal((await request(true, jobs, 'GET', '', restored)).status, 401);
    assert.equal(await checkCura(), 'unauthorized');
    await accessSession(body);
    await restartApi();
    const ownerSession = await accessSession(body);
    assert.equal((await request(true, auth, 'POST', next, web)).status, 401);
    fs.writeFileSync(path.join(root, 'fail-auth-directory-sync'), '');
    assertNotSaved(await pairCura(ownerSession), 'unknown');
    assert.equal((await request(true, jobs, 'GET', '', ownerSession)).status, 200);

    // Updates keep the access file. Earlier builds saved a Digest hash there
    // that no correct answer matches. Such answers must not pause Web sign-in.
    async function startWithOldRecord(open) {
        fs.writeFileSync(path.join(root, 'web-auth.conf'), readAccessFile().toString()
            .replace(/^digest_.*\n/gm, '').replace(/^auth_disabled=.*/m, 'auth_disabled=' + open) +
            'digest_ha1=' + '0'.repeat(32) + '\ndigest_user=operator\n');
        await restartApi();
    }
    const current = JSON.parse(body).password;
    const signDigest = async () => (await digest(verify, await answer(await challenge(), current))).status;
    await startWithOldRecord(0);
    for (let i = 0; i < 6; ++i)
        assert.equal(await signDigest(), 401);
    // A sign-in has the password, so it saves a new hash. If that fails, the
    // sign-in still works and the next one tries again.
    fs.writeFileSync(path.join(root, 'fail-auth-file-sync'), '');
    await accessSession(body);
    assert.equal(fs.existsSync(path.join(root, 'fail-auth-file-sync')), false);
    assert.equal(await signDigest(), 401);
    await accessSession(body);
    assert.equal(await signDigest(), 200);
    await restartApi();
    assert.equal(await signDigest(), 200);
    // Without a Digest hash, Open Access can still return to the saved password.
    await startWithOldRecord(1);
    assert.equal(await pair({ auth_required: true }, issue()), 200);
    assert.equal(await signDigest(), 401);
    await accessSession(body);
}

run().catch(error => {
    console.error(error);
    // The server logs show what the API and lighttpd saw before the failure.
    for (const child of children)
        console.error('--- ' + path.basename(child.spawnfile) + ' stderr\n' + child.log());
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
