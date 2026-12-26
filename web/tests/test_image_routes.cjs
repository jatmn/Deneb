// SPDX-License-Identifier: MPL-2.0
// Transport matrix for every route class of the installed lighttpd.conf:
// browser pages, Web API reads, Web actions and passwords, the event
// stream and the Cura cluster routes, each over HTTP and over HTTPS. The
// API routes come from the route table, so a new route is covered here.
'use strict';
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const { X509Certificate, randomBytes } = require('node:crypto');
const { EventEmitter, once } = require('node:events');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const tls = require('node:tls');
const server = require('./image_server.cjs');
const { socketAddress } = require('./socket_address.cjs');

const browsers = process.argv[2] === '--browsers';
const [api, lighttpd, px5g] = browsers
    ? [path.resolve(process.argv[3], 'deneb-api-upload-fixture'), 'lighttpd']
    : process.argv.slice(2);
const files = path.resolve(__dirname, '../../image/packages/deneb-web/files');
const routeTable = fs.readFileSync(path.resolve(__dirname, '../src/api_http.c'), 'utf8');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-routes-'));
const children = [];
const start = (...args) => server.start(root, children, ...args);

// The material route allowance in lighttpd.conf, in bytes.
const MATERIAL_LIMIT = 128 * 1024;
// The microSD reformat route and a well-formed, never-issued confirmation.
const FORMAT = '/api/v1/deneb/admin/format';
const CONFIRMATION = '0123456789abcdef0123456789abcdef';

// Cura 5.14 encodes `firmware` as text, refuses a version below 4.0.0 and
// looks up `typeid` among the machines that the Deneb plugin adds. mDNS
// announces the same two values.
function checkCuraIdentity(system) {
    const plugin = fs.readFileSync(path.resolve(__dirname,
        '../../cura/plugins/DenebUM2CNetworkPrinting/__init__.py'), 'utf8');
    const machine = plugin.match(/^DENEB_BOM_NUMBER = "([^"]+)"$/m)[1];
    assert.equal(system.hardware.typeid, machine);
    assert.equal(typeof system.firmware, 'string');
    assert.match(system.firmware, /^[4-9]\.\d+\.\d+$/);
    for (const name of ['guid', 'hostname', 'name', 'platform', 'variant'])
        assert.equal(typeof system[name], 'string', name);
}

function routes() {
    const materials = fs.readFileSync(path.resolve(__dirname, '../src/api_cluster.h'), 'utf8')
        .match(/#define CLUSTER_MATERIALS_PATH "([^"]+)"/)[1];
    const found = [];
    const pattern = /\{"(GET|POST|PUT|DELETE)",\s*(?:"([^"]+)"|CLUSTER_MATERIALS_PATH(?:\s*"([^"]*)")?)\s*,/g;
    for (const [, method, literal, suffix] of routeTable.matchAll(pattern))
        found.push({ method, path: literal ?? materials + (suffix ?? '') });
    // The reformat route erases the card, so it must be in the table the
    // transport checks below walk.
    for (const method of ['POST', 'PUT'])
        assert.ok(found.some(r => r.method === method && r.path === FORMAT), method + ' ' + FORMAT);
    assert.ok(found.length > 80, 'route table not found');
    return found;
}

async function run() {
    const helper = path.join(root, 'px5g');
    if (px5g) {
        fs.symlinkSync(path.resolve(px5g), helper);
    } else {
        fs.writeFileSync(helper, '#!/bin/sh\n[ "$1" = selfsigned ] || exit 1\nshift\n' +
            'exec openssl req -x509 -nodes -sha256 "$@"\n', { mode: 0o700 });
    }
    const dir = path.join(root, 'tls');
    const generate = (clock = '') => spawnSync('sh', [path.join(files, 'deneb-web-certificate'), dir], {
        env: { ...process.env, PATH: clock + root + path.delimiter + process.env.PATH }
    });
    // A clock that was never set would make an expired certificate. The
    // generator refuses it, leaves no identity and succeeds once time is set.
    // The touchscreen names the clock as the cause from the same limit.
    const floor = /^#define DENEB_CLOCK_FLOOR (\d+)$/m.exec(fs.readFileSync(
        path.join(__dirname, '../../common/print/admin_settings.h'), 'utf8'))[1];
    const unset = path.join(root, 'unset-clock');
    fs.mkdirSync(unset);
    for (const [seconds, ok] of [['0', false], [String(floor - 1), false], [floor, true]]) {
        fs.writeFileSync(path.join(unset, 'date'), '#!/bin/sh\necho ' + seconds + '\n', { mode: 0o700 });
        const early = generate(unset + path.delimiter);
        assert.equal(early.status === 0, ok, 'clock ' + seconds);
        assert.equal(fs.existsSync(path.join(dir, 'server.pem')), ok, 'clock ' + seconds);
        fs.rmSync(dir, { recursive: true, force: true });
    }
    const made = generate();
    assert.equal(made.status, 0, made.stderr.toString());
    const pem = fs.readFileSync(path.join(dir, 'server.pem'));
    const identity = new X509Certificate(pem);
    // Ten years from generation, P-256, named deneb.local only.
    const days = (Date.parse(identity.validTo) - Date.parse(identity.validFrom)) / 86400000;
    assert.equal(days, 3650);
    assert.equal(identity.publicKey.asymmetricKeyDetails.namedCurve, 'prime256v1');
    assert.equal(identity.subjectAltName, 'DNS:deneb.local');

    const socket = socketAddress(root, 'api.sock');
    const www = path.join(root, 'www');
    for (const name of ['tmp', 'catalog', 'spool'])
        fs.mkdirSync(path.join(root, name));
    const staged = path.resolve(path.dirname(api), 'image-www');
    fs.cpSync(staged, www, { recursive: true });
    fs.writeFileSync(path.join(www, 'private.conf'), 'private');
    // The licence notices, linked into the static root as in the package.
    const notices = path.join(root, 'doc/deneb');
    for (const name of ['licenses', 'notices'])
        fs.mkdirSync(path.join(notices, name), { recursive: true });
    const notice = 'Notices from tool\nCopyright © 2026 Example\n';
    for (const name of ['README.txt', 'SOURCE-OFFER.txt', 'licenses/GPL-2.0.txt', 'notices/tool-1.0~a1b2.txt'])
        fs.writeFileSync(path.join(notices, name), notice);
    fs.writeFileSync(path.join(notices, 'index.html'), '<!DOCTYPE html>');
    for (const name of ['.init', '.sh', '.md', '.conf', '.pem'].map(suffix => 'notices/private' + suffix))
        fs.writeFileSync(path.join(notices, name), 'private');
    for (const file of [path.join(www, 'private.txt'), path.join(root, 'doc/private.txt')])
        fs.writeFileSync(file, 'private');
    fs.symlinkSync('../doc/deneb', path.join(www, 'legal'));
    const installed = fs.readFileSync(path.join(files, 'lighttpd.conf'), 'utf8');
    const configure = (port, tlsPort) => installed
        .replace('server.port = 80', 'server.port = ' + port)
        .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
        .replace('":443"', '"127.0.0.1:' + tlsPort + '"')
        .replace('/etc/deneb/tls', dir)
        .replace('/www/deneb', www)
        .replaceAll('/var/run/deneb-api.sock', socket)
        .replace('mod_mbedtls', px5g ? 'mod_mbedtls' : 'mod_openssl');
    if (browsers) {
        // Open Access in the private host fixture only. No setup or job writes.
        fs.writeFileSync(path.join(root, 'web-auth.conf'), 'setup_complete=1\nauth_disabled=1\n');
        fs.cpSync(path.resolve(__dirname, '../www/locales'), path.join(root, 'locales'), { recursive: true });
        fs.writeFileSync(path.join(root, 'tmp/deneb-print-history.json'),
            JSON.stringify([{ name: 'sample.gcode', state: 'error' }]));
    }
    await start(api, [], log => log.includes('deneb-api: listening on api.sock'));
    const { port, tlsPort } = await server.startProxy(root, children, lighttpd, configure);
    if (browsers) return require('./check_browsers.cjs')(tlsPort);

    // A reset or timeout bypasses parseReply. Keep the response head for
    // those failures too, never the request headers or either body.
    function readReply(conn, what) {
        return new Promise((resolve, reject) => {
            const chunks = [];
            const deadline = setTimeout(() => conn.destroy(new Error('response deadline exceeded')), 3000);
            function failed(error) {
                clearTimeout(deadline);
                const head = Buffer.concat(chunks).toString('latin1').split('\r\n\r\n', 1)[0];
                reject(new Error(shown({ head }, what) + ' (' + error.message + ')', { cause: error }));
            }
            const closed = () => failed(new Error('closed before EOF'));
            conn.on('data', chunk => chunks.push(chunk));
            conn.once('error', error => {
                conn.off('close', closed);
                failed(error);
            });
            conn.once('close', closed);
            conn.once('end', () => {
                conn.off('close', closed);
                clearTimeout(deadline);
                resolve(Buffer.concat(chunks).toString('latin1'));
            });
        });
    }
    // A failure names the reply it saw, or that none came.
    const shown = (reply, what) => what + ' replied ' +
        (reply.head ? JSON.stringify(reply.head.slice(0, 400)) : 'nothing before the connection ended');
    function parseReply(text, method, what) {
        const split = text.indexOf('\r\n\r\n');
        if (split < 0) assert.fail(shown({ head: text }, what) + ' (incomplete headers)');
        const head = text.slice(0, split);
        const lines = head.split('\r\n');
        const headers = {};
        for (const line of lines.slice(1)) {
            const at = line.indexOf(':');
            const name = line.slice(0, at).toLowerCase();
            headers[name] = headers[name] === undefined ? line.slice(at + 1).trim()
                : headers[name] + ', ' + line.slice(at + 1).trim();
        }
        const status = Number(lines[0].split(' ')[1]);
        const reply = { status, headers, body: text.slice(split + 4), head };
        // Latin-1 preserves one character per byte. HEAD and 304 can describe
        // the length of a representation without sending the body.
        if (method !== 'HEAD' && status >= 200 && status !== 204 && status !== 304 &&
            headers['content-length'] !== undefined)
            assert.equal(reply.body.length, Number(headers['content-length']),
                shown(reply, what) + ' (body length differs from Content-Length)');
        return reply;
    }
    // EOF can leave the expected Content-Type intact.
    const sample = 'HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n';
    assert.throws(() => parseReply(sample, 'GET', 'fixture'), /incomplete headers/);
    assert.throws(() => parseReply(sample + '\r\n{', 'GET', 'fixture'), /body length/);
    assert.equal(parseReply(sample + '\r\n', 'HEAD', 'fixture').body, '');
    const cached = 'HTTP/1.1 304 Not Modified\r\nContent-Length: 2\r\n\r\n';
    assert.equal(parseReply(cached, 'GET', 'fixture').body, '');

    const reset = new EventEmitter();
    const partial = readReply(reset, 'fixture GET /materials');
    reset.emit('data', Buffer.from(sample + '\r\nprivate body'));
    reset.emit('error', new Error('reset'));
    reset.emit('close');
    await assert.rejects(partial, error => {
        assert.match(error.message, /fixture GET \/materials replied .*HTTP\/1\.1 200 OK.*reset/);
        assert.doesNotMatch(error.message, /private body/);
        return true;
    });
    const closed = new EventEmitter();
    const empty = readReply(closed, 'fixture');
    closed.emit('close');
    await assert.rejects(empty, /fixture replied nothing.*closed before EOF/);

    const browser = {
        Origin: 'https://deneb.local', 'Sec-Fetch-Site': 'same-origin', 'X-Deneb-Request': '1'
    };
    async function request(secure, target, method = 'GET', body = '', headers = {}) {
        const all = { Host: 'deneb.local', Connection: 'close', ...headers };
        if (body || !['GET', 'HEAD'].includes(method))
            all['Content-Length'] ??= Buffer.byteLength(body);
        const head = method + ' ' + target + ' HTTP/1.1\r\n' +
            Object.entries(all).map(([name, value]) => name + ': ' + value + '\r\n').join('') + '\r\n';
        const what = (secure ? 'HTTPS ' : 'HTTP ') + method + ' ' + target;
        const options = { host: '127.0.0.1', port: secure ? tlsPort : port };
        const conn = secure
            ? tls.connect({ ...options, servername: 'deneb.local', ca: identity.toString() })
            : net.connect(options);
        conn.once(secure ? 'secureConnect' : 'connect', () => conn.end(head + body));
        return parseReply(await readReply(conn, what), method, what);
    }
    // lighttpd's own refusals are HTML. The API always answers JSON or SSE.
    const refusedByProxy = (reply, what) => {
        assert.equal(reply.status, 403, shown(reply, what));
        assert.match(reply.headers['content-type'] ?? '', /^text\/html/, shown(reply, what));
    };
    const reachedApi = (reply, what) => {
        assert.match(reply.headers['content-type'] ?? '', /^(application\/json|text\/event-stream)/,
            shown(reply, what));
        assert.notEqual(reply.status, 413, shown(reply, what));
    };
    // HSTS would turn a self-signed or replaced certificate into a hard
    // failure with no way past it. No route sets a cookie.
    const transportHeaders = (reply, what) => {
        assert.equal(reply.headers['strict-transport-security'], undefined, what);
        assert.equal(reply.headers['set-cookie'], undefined, what);
        // The API also sets nosniff itself; a repeated value is still nosniff.
        for (const [name, value] of [['x-content-type-options', 'nosniff'],
            ['x-frame-options', 'DENY'], ['referrer-policy', 'no-referrer']])
            assert.deepEqual([...new Set((reply.headers[name] ?? '').split(', '))], [value], what + ' ' + name);
    };

    // Browser pages: HTTP GET and HEAD redirect to the same path on HTTPS.
    // The Web UI routes with the fragment, which browsers keep across the
    // redirect. A query string is dropped; no page reads one.
    const asset = 'assets/' + fs.readdirSync(path.join(www, 'assets')).find(name => name.endsWith('.css'));
    const pages = { '/': 200, '/index.html': 200, '/maintenance.html': 200, ['/' + asset]: 200,
                    '/missing.html': 404, '/legal/': 200, '/legal/README.txt': 200,
                    '/legal/notices/tool-1.0~a1b2.txt': 200, '/legal/missing.txt': 404 };
    // Private file types are refused on both transports, before any redirect.
    for (const secure of [false, true])
        for (const file of ['/private.conf', '/private.txt',
            ...['.init', '.sh', '.md', '.conf', '.pem'].map(suffix => '/legal/notices/private' + suffix)])
            refusedByProxy(await request(secure, file), file);
    for (const [page, status] of Object.entries(pages)) {
        for (const method of ['GET', 'HEAD']) {
            const redirect = await request(false, page + '?q=1', method);
            assert.equal(redirect.status, 301, page);
            assert.equal(redirect.headers.location, 'https://deneb.local' + page, page);
            assert.equal(redirect.headers['set-cookie'], undefined, page);
            // An authorization header is refused rather than redirected.
            refusedByProxy(await request(false, page, method, '', { Authorization: 'Bearer x' }), page);
        }
        for (const method of ['POST', 'PUT', 'DELETE', 'PATCH', 'OPTIONS'])
            refusedByProxy(await request(false, page, method, 'x'), method + ' ' + page);
        const secure = await request(true, page);
        assert.equal(secure.status, status, page);
        transportHeaders(secure, page);
    }
    // Monitor in Cura opens these two addresses in the browser.
    for (const [page, target] of [['/print_jobs', '/#/jobs'], ['/printers', '/#/status']]) {
        const first = await request(false, page);
        assert.equal(first.status, 301, shown(first, page));
        assert.equal(first.headers.location, 'https://deneb.local' + page);
        const second = await request(true, page);
        assert.equal(second.status, 301, shown(second, page));
        assert.equal(second.headers.location, target);
        assert.equal((await request(true, page + '/x')).status, 404, page);
        for (const secure of [false, true])
            assert.notEqual((await request(secure, page, 'POST', 'x')).status, 200, page);
    }
    // The notices are plain text files, sent as they are, to same-origin
    // and direct requests only, and lead nowhere outside their folder.
    for (const name of ['README.txt', 'SOURCE-OFFER.txt', 'licenses/GPL-2.0.txt', 'notices/tool-1.0~a1b2.txt']) {
        const reply = await request(true, '/legal/' + name, 'GET', '', { 'Sec-Fetch-Site': 'same-origin' });
        assert.equal(reply.status, 200, name);
        assert.equal(Buffer.from(reply.body, 'latin1').toString(), notice);
        assert.equal(reply.headers['content-type'], 'text/plain; charset=utf-8');
        assert.equal(reply.headers['cache-control'], 'no-store');
    }
    refusedByProxy(await request(true, '/legal/README.txt', 'GET', '', { 'Sec-Fetch-Site': 'cross-site' }), 'cross-site');
    refusedByProxy(await request(true, '/legal/README.txt', 'OPTIONS'), 'OPTIONS');
    refusedByProxy(await request(true, '/legal/licenses/'), 'folder without an index');
    for (const target of ['/legal/../private.txt', '/legal/%2e%2e/private.txt', '/legal/..%2fprivate.txt',
        '/legal/../../doc/private.txt', '/legal/%2e%2e%2f%2e%2e%2fdoc/private.txt', '/legal/..%5cprivate.txt']) {
        const reply = await request(true, target);
        assert.ok([400, 403, 404].includes(reply.status), shown(reply, target));
        assert.doesNotMatch(reply.body, /private$/, target);
    }
    // Mixed content: staged pages and assets load nothing over plain HTTP.
    const svgNamespace = /http:\/\/www\.w3\.org\/2000\/svg/g;
    for (const file of ['index.html', 'maintenance.html',
        ...fs.readdirSync(path.join(www, 'assets')).map(name => 'assets/' + name)]) {
        const text = fs.readFileSync(path.join(www, file), 'utf8').replace(svgNamespace, '');
        assert.doesNotMatch(text, /\b(?:http|ws):\/\//i, file);
        assert.doesNotMatch(text, /(?:src|href|action)\s*=\s*["']?\/\//i, file);
    }

    // Web API: every /api/ route and method but one is refused over HTTP before
    // the API sees it, with full browser headers and a forged HTTPS marker.
    const forged = { ...browser, 'X-Deneb-HTTPS': '1', 'Content-Type': 'text/plain' };
    const table = routes();
    const password = JSON.stringify({ password: randomBytes(12).toString('hex') });
    // Cura reads this one when a person adds the printer by address.
    const byAddress = '/api/v1/system';
    assert.ok(table.some(r => r.method === 'GET' && r.path === byAddress), byAddress);
    for (const { method, path: route } of table.filter(r => r.path.startsWith('/api/'))) {
        const target = route.endsWith('/') ? route + 'en' : route;
        if (method === 'GET' && target === byAddress) continue;
        refusedByProxy(await request(false, target, method, method === 'GET' ? '' : password, forged),
            'HTTP ' + method + ' ' + target);
        refusedByProxy(await request(false, target + '?token=x', method), 'HTTP ' + method + ' ' + target);
    }
    const system = await request(false, byAddress);
    assert.equal(system.status, 200, shown(system, byAddress));
    reachedApi(system, byAddress);
    checkCuraIdentity(JSON.parse(system.body));
    // Cura does not read this route. It keeps UltiMaker's number.
    const hardware = await request(true, byAddress + '/hardware');
    assert.deepEqual(JSON.parse(hardware.body), { typeid: 9065, revision: 0 });
    for (const method of ['HEAD', 'POST', 'PUT', 'DELETE', 'OPTIONS'])
        refusedByProxy(await request(false, byAddress, method, '', forged), 'HTTP ' + method + ' ' + byAddress);
    for (const headers of [{ Authorization: 'Bearer x' }, { Origin: 'null' }, { 'Sec-Fetch-Site': 'cross-site' }])
        refusedByProxy(await request(false, byAddress, 'GET', '', headers), JSON.stringify(headers));
    for (const target of [byAddress + '/', byAddress + 's', byAddress + '/../deneb/admin',
        byAddress + '%2f..%2fdeneb/admin'])
        refusedByProxy(await request(false, target), target);
    // Encoded and dot segments cannot reach /api/ through the Cura prefix.
    for (const target of ['/cluster-api/v1/../../api/v1/deneb/setup',
        '/cluster-api/v1/%2e%2e/%2e%2e/api/v1/deneb/setup', '//api/v1/deneb/setup',
        '/cluster-api/v1/./../../api/v1/deneb/setup'])
        refusedByProxy(await request(false, target, 'POST', password, forged), target);
    const encoded = await request(false, '/cluster-api/v1/..%2f..%2fapi/v1/deneb/admin', 'GET');
    assert.notEqual(encoded.status, 200);
    assert.doesNotMatch(encoded.body, /"ssh"/);
    // Nothing reached a Web action: no password and no activity record.
    for (const name of ['web-auth.conf', 'deneb-remote.activity'])
        assert.equal(fs.existsSync(path.join(root, name)), false, name);

    // Over HTTPS, reads reach the API; writes need the Web client's header.
    for (const { method, path: route } of table.filter(r => r.path.startsWith('/api/'))) {
        const target = route.endsWith('/') ? route + 'en' : route;
        if (target === '/api/v1/deneb/events') continue;
        if (method === 'GET') {
            const reply = await request(true, target);
            reachedApi(reply, 'HTTPS GET ' + target);
            transportHeaders(reply, target);
        } else {
            refusedByProxy(await request(true, target, method, 'x', { 'Content-Type': 'text/plain' }),
                'HTTPS ' + method + ' ' + target + ' without the Web header');
        }
    }
    // Header checks must stay on the small form route, even with a multipart boundary.
    const validate = (body, type = 'application/x-www-form-urlencoded') =>
        request(true, '/api/v1/printer/validate_header', 'POST', body, { ...browser, 'Content-Type': type });
    for (const body of ['', 'file=', 'missing=x', 'file=x&file=y', 'file=%', 'file=%FG',
        'file=%1F%8B', 'file=PK%03%04', 'file=%E1%83', 'file=x%00y', 'file=x'.padEnd(4096, 'x')])
        assert.equal((await validate(body)).status, 400, body.slice(0, 20));
    assert.equal((await validate('file=x'.padEnd(4097, 'x'))).status, 413);
    for (const type of ['text/plain', 'application/json', 'multipart/form-data; boundary=foo']) {
        const reply = await validate('file=x', type);
        assert.equal(reply.status, 400, type);
        assert.match(JSON.parse(reply.body).message, /form-encoded/);
    }
    const header = ';FLAVOR:UltiGCode\n;MINX:0\n;MINY:0\n;MINZ:0\n;MAXX:223\n;MAXY:220\n;MAXZ:205\n';
    const form = new URLSearchParams({file: header}).toString();
    const valid = await validate(form.padEnd(4095, ' '), 'application/x-www-form-urlencoded; charset=UTF-8');
    assert.equal(valid.status, 200);
    assert.deepEqual(JSON.parse(valid.body), []);
    const invalid = await validate(form.replace('223', '224'));
    assert.equal(invalid.status, 200);
    assert.equal(JSON.parse(invalid.body)[0].fault_code, 'MACHINE_TOO_SMALL_FOR_GCODE');
    const classic = size => validate(new URLSearchParams({file: header + ';NOZZLE_DIAMETER:' + size}).toString());
    assert.deepEqual(JSON.parse((await classic('0.40')).body), []);
    assert.deepEqual(JSON.parse((await classic('0.6')).body).map(f => [f.fault_code, f.fault_level]),
        [['NOZZLE_MISMATCH', 'WARNING']]);
    assert.equal(JSON.parse((await classic('bad')).body)[0].fault_code, 'HEADER_MISSING_ITEM');
    if (fs.existsSync(path.join(root, 'spool'))) assert.deepEqual(fs.readdirSync(path.join(root, 'spool')), []);
    for (const name of ['accepted-commands', 'tmp/deneb-cluster-print-job.json'])
        assert.equal(fs.existsSync(path.join(root, name)), false, name);

    const events = await new Promise((resolve, reject) => {
        const conn = tls.connect({ host: '127.0.0.1', port: tlsPort, servername: 'deneb.local',
                                   ca: identity.toString() });
        let text = '';
        conn.once('secureConnect', () => conn.write('GET /api/v1/deneb/events HTTP/1.1\r\n' +
            'Host: deneb.local\r\n\r\n'));
        conn.setEncoding('latin1').on('data', chunk => {
            text += chunk;
            if (/\r\n\r\n[\s\S]*data: /.test(text)) { conn.destroy(); resolve(text); }
        });
        conn.once('error', reject);
        conn.setTimeout(3000, () => conn.destroy(new Error('event stream deadline exceeded')));
    });
    assert.match(events, /^HTTP\/1\.1 200/);
    assert.match(events, /content-type: text\/event-stream/i);
    assert.doesNotMatch(events, /strict-transport-security|set-cookie/i);
    // The HTTPS setup action itself reaches the API, which needs a code.
    const unpaired = await request(true, '/api/v1/deneb/setup', 'POST', password, browser);
    assert.equal(unpaired.status, 403);
    reachedApi(unpaired, 'HTTPS setup');

    // Before setup, the Web API still reports status and can stop a job.
    // All other printer controls must be refused before reaching the backend.
    const formatHeaders = { ...browser, 'Content-Type': 'text/plain' };
    const printState = '/api/v1/print_job/state';
    const bed = '/api/v1/printer/bed/temperature';
    const job = '/api/v1/print_job';
    const commands = path.join(root, 'accepted-commands');
    const heat = '{"target":35}';
    const model = '--b\r\nContent-Disposition: form-data; name="file"; filename="part.gcode"\r\n\r\n;TIME:12\r\n--b--\r\n';
    const multipart = { 'Content-Type': 'multipart/form-data; boundary=b' };
    assert.equal((await request(true, '/api/v1/printer/status')).status, 200);
    for (const [method, target, body, headers = browser] of [
        ['PUT', bed, heat],
        ['PUT', '/api/v1/printer/bed/pre_heat', heat],
        ['PUT', '/api/v1/printer/heads/0/extruders/0/hotend/temperature', heat],
        ['PUT', '/api/v1/printer/heads/0/position', '{"x":1}'],
        ['POST', '/api/v1/printer/heads/0/position', '{"command":"home"}'],
        ['PUT', '/api/v1/printer/led', '{}'],
        ['PUT', '/api/v1/printer/led/brightness', '50'],
        ['POST', job, 'x'],
        ['POST', job, model, { ...browser, ...multipart }],
        ['PUT', printState, 'pause'],
        ['PUT', printState, '{"action":"resume"}', { ...browser, Authorization: 'Bearer invalid' }]
    ]) {
        const rejected = await request(true, target, method, body, headers);
        assert.equal(rejected.status, 403, method + ' ' + target);
        assert.equal(JSON.parse(rejected.body).outcome, 'rejected');
    }
    assert.equal(fs.existsSync(commands), false);
    assert.match(fs.readFileSync(path.join(root, 'deneb-remote.activity'), 'utf8'), /denied job post/);
    for (const action of ['stop', '"abort"', '{"action":"cancel"}'])
        assert.equal((await request(true, printState, 'PUT', action, formatHeaders)).status, 200);
    assert.equal(fs.readFileSync(commands, 'utf8'), 'ABORT\nABORT\nABORT\n');

    // The reformat route reaches the API over HTTPS with the Web header,
    // which refuses it before Web setup.
    for (const [method, body] of [['POST', 'prepare'], ['PUT', CONFIRMATION]]) {
        const reply = await request(true, FORMAT, method, body, formatHeaders);
        assert.equal(reply.status, 403, 'HTTPS ' + method + ' ' + FORMAT + ' before setup');
        reachedApi(reply, 'HTTPS ' + method + ' ' + FORMAT);
        transportHeaders(reply, FORMAT);
    }
    assert.equal(fs.existsSync(path.join(root, 'web-auth.conf')), false);

    // Cura: every cluster route reaches the API over HTTP and HTTPS.
    const cluster = table.filter(r => r.path.startsWith('/cluster-api/'));
    assert.ok(cluster.length >= 10);
    for (const secure of [false, true]) {
        for (const { method, path: route } of cluster) {
            const target = route.endsWith('/') && route !== '/cluster-api/v1/materials/'
                ? route + '00000000-0000-4000-8000-000000000000' + (method === 'PUT' ? '/action' : '')
                : route;
            const body = method === 'PUT' ? '{"action":"print"}' : '';
            const reply = await request(secure, target, method, body,
                method === 'PUT' ? { 'Content-Type': 'application/json' } : {});
            reachedApi(reply, (secure ? 'HTTPS ' : 'HTTP ') + method + ' ' + target);
            transportHeaders(reply, target);
        }
    }
    assert.equal(JSON.parse((await request(false, '/cluster-api/v1/print_jobs')).body).length, 0);
    const cura = await request(false, '/cluster-api/v1/print_jobs', 'POST', model, multipart);
    assert.equal(cura.status, 201, cura.body);
    assert.match(fs.readFileSync(commands, 'utf8'), /JOB\n$/);

    // Stock Cura uploads full material files without a Deneb session.
    // UltiMaker's material files reach about 12 KiB, well above the 4 KiB
    // default request limit.
    const guid = '0e01be8c-e425-4fb1-b4a3-b79f255f1db9';
    const material = (version, size) => {
        const xml = '<?xml version="1.0"?><fdmmaterial><metadata><GUID>' + guid +
            '</GUID><version>' + version + '</version></metadata><!--';
        const padded = xml + 'x'.repeat(Math.max(0, size - xml.length - 18)) + '--></fdmmaterial>\n';
        return '--b\r\nContent-Disposition: form-data; name="file"; filename="test.xml.fdm_material"\r\n' +
            'Content-Type: application/x-ultimaker-material-profile\r\n\r\n' + padded + '\r\n--b--\r\n';
    };
    const profile = path.join(root, 'catalog', guid + '.json');
    async function save(secure, target, version, size) {
        const reply = await request(secure, target, 'POST', material(version, size), multipart);
        assert.equal(reply.status, 200, target + ' ' + size + ': ' + reply.body);
        assert.equal(JSON.parse(reply.body).message, 'Material accepted');
        assert.deepEqual(JSON.parse(fs.readFileSync(profile)), { guid, version });
    }
    await save(false, '/cluster-api/v1/materials/', 1, 12 * 1024);
    await save(false, '/cluster-api/v1/materials', 2, 64 * 1024);
    await save(true, '/cluster-api/v1/materials/', 3, 12 * 1024);
    const tooLarge = await request(false, '/cluster-api/v1/materials/', 'POST', '',
        { ...multipart, 'Content-Length': MATERIAL_LIMIT + 1 });
    assert.equal(tooLarge.status, 413);
    // The allowance belongs only to multipart material and print uploads.
    for (const target of ['/cluster-api/v1/printers', '/cluster-api/v1/materialsx'])
        assert.equal((await request(false, target, 'POST', 'x'.repeat(4097), multipart)).status, 413, target);
    assert.equal((await request(false, '/cluster-api/v1/materials/', 'POST', 'x'.repeat(4097),
        { 'Content-Type': 'application/xml' })).status, 413);
    // Browsers cannot use the Cura routes on either transport.
    for (const secure of [false, true])
        refusedByProxy(await request(secure, '/cluster-api/v1/materials/', 'POST', material(9, 1024),
            { ...multipart, Origin: 'https://deneb.local' }), 'browser material upload');

    // With a Web UI password, stock Cura still saves materials over HTTP.
    const code = spawnSync(api, ['--pair'], { cwd: root, encoding: 'utf8' }).stdout.trim();
    assert.match(code, /^[a-f0-9]{16}$/);
    const setup = await request(true, '/api/v1/deneb/setup', 'POST',
        JSON.stringify({ ...JSON.parse(password), pairing_code: code }), browser);
    assert.equal(setup.status, 200, setup.body);
    refusedByProxy(await request(false, '/api/v1/deneb/auth', 'POST', password, browser), 'HTTP login');
    const login = await request(true, '/api/v1/deneb/auth', 'POST', password, browser);
    assert.equal(login.status, 200);
    const session = { ...formatHeaders, Authorization: 'Bearer ' + JSON.parse(login.body).token };
    assert.equal((await request(true, printState, 'PUT', 'abort', formatHeaders)).status, 401);
    assert.equal((await request(true, bed, 'PUT', heat, formatHeaders)).status, 401);
    assert.equal((await request(true, bed, 'PUT', heat, session)).status, 200);
    // With a password, the reformat route needs the session over HTTPS and
    // is still refused over HTTP with it. No build has a formatter, so a
    // signed-in preparation is refused and a never-issued value is expired.
    for (const [method, body] of [['POST', 'prepare'], ['PUT', CONFIRMATION]]) {
        refusedByProxy(await request(false, FORMAT, method, body, { ...session, 'X-Deneb-HTTPS': '1' }),
            'HTTP ' + method + ' ' + FORMAT + ' with a session');
        assert.equal((await request(true, FORMAT, method, body, formatHeaders)).status, 401, method + ' without a session');
    }
    assert.equal((await validate(form)).status, 401);
    const signedIn = await request(true, '/api/v1/printer/validate_header', 'POST', form,
        { ...session, 'Content-Type': 'application/x-www-form-urlencoded' });
    assert.equal(signedIn.status, 200);
    assert.deepEqual(JSON.parse(signedIn.body), []);
    const prepared = await request(true, FORMAT, 'POST', 'prepare', session);
    assert.equal(prepared.status, 409, prepared.body);
    assert.equal(JSON.parse(prepared.body).outcome, 'rejected');
    const confirmed = await request(true, FORMAT, 'PUT', CONFIRMATION, session);
    assert.equal(confirmed.status, 409, confirmed.body);
    assert.equal(JSON.parse(confirmed.body).outcome, 'expired');
    await save(false, '/cluster-api/v1/materials/', 4, 12 * 1024);
    assert.equal((await request(false, '/cluster-api/v1/materials/', 'POST', material(5, 1024),
        { ...multipart, Authorization: 'Bearer x' })).status, 403);
    assert.deepEqual(JSON.parse(fs.readFileSync(profile)), { guid, version: 4 });

    // Explicit Open Access permits the same command without a session.
    const open = await request(true, '/api/v1/deneb/setup', 'POST', '{"auth_required":false}', session);
    assert.equal(open.status, 200, open.body);
    assert.equal((await request(true, bed, 'PUT', heat, formatHeaders)).status, 200);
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
