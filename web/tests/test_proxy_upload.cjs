// SPDX-License-Identifier: MPL-2.0
const assert = require('node:assert/strict');
const { spawn, execFileSync } = require('node:child_process');
const { createHash, randomBytes } = require('node:crypto');
const { once } = require('node:events');
const fs = require('node:fs');
const http = require('node:http');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { socketAddress } = require('./socket_address.cjs');
const { setTimeout: delay } = require('node:timers/promises');
const { deflateSync } = require('node:zlib');

const [apiBinary, lighttpd, packagedConfig, cmake, unzip, digestFixture] = process.argv.slice(2);
const DEADLINE_MS = 2000;
const SSE_CLIENTS = 4;
const STATUS_PATH = '/api/v1/printer/status';
const LOCALE_PATH = '/api/v1/deneb/locale/test';
const UPLOAD_PATH = '/cluster-api/v1/print_jobs';
const AUTH_UPLOAD_PATH = '/api/v1/print_job';
const boundary = 'deneb-host-upload';
const sockets = new Set();
const children = [];

async function withinDeadline(description, predicate, timeout = DEADLINE_MS) {
    const end = performance.now() + timeout;
    do {
        if (predicate()) return;
        await delay(25);
    } while (performance.now() < end);
    assert.fail(description);
}

async function unusedPort() {
    const server = net.createServer();
    await new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(0, '127.0.0.1', resolve);
    });
    const port = server.address().port;
    await new Promise((resolve, reject) => {
        server.close((error) => error ? reject(error) : resolve());
    });
    return port;
}

function startService(binary, args, cwd, env) {
    const process = spawn(binary, args, { cwd, env, stdio: ['ignore', 'ignore', 'pipe'] });
    const service = { process, log: '', stopped: false };
    process.stderr.setEncoding('utf8').on('data', (chunk) => { service.log += chunk; });
    process.on('error', (error) => { service.log += error.message + '\n'; });
    service.closed = new Promise((resolve) => {
        process.on('close', () => {
            service.stopped = true;
            resolve();
        });
    });
    children.push(service);
    return service;
}

async function stopService(service) {
    if (service.stopped) return;
    const timer = setTimeout(() => service.process.kill('SIGKILL'), DEADLINE_MS);
    service.process.kill('SIGTERM');
    try {
        await service.closed;
    } finally {
        clearTimeout(timer);
    }
}

function request(port, pathname, options, onResponse) {
    const req = http.request({
        host: '127.0.0.1', port, path: pathname, agent: false, ...options
    }, onResponse);
    req.on('socket', trackSocket);
    return req;
}

function trackSocket(socket) {
    sockets.add(socket);
    socket.once('close', () => sockets.delete(socket));
}

function collect(response, resolve, reject) {
    const chunks = [];
    response.on('data', (chunk) => chunks.push(chunk));
    response.once('error', reject);
    response.once('end', () => resolve({
        code: response.statusCode, headers: response.headers, data: Buffer.concat(chunks).toString()
    }));
}

function get(port, pathname) {
    return new Promise((resolve, reject) => {
        const req = request(port, pathname, {}, (response) => collect(response, resolve, reject));
        req.once('error', reject);
        req.setTimeout(DEADLINE_MS, () => req.destroy(new Error('GET deadline exceeded for ' + pathname)));
        req.end();
    });
}

function localeBody(length) {
    const prefix = '{"example":"';
    const suffix = 'é"}\n';
    return prefix + 'x'.repeat(length - Buffer.byteLength(prefix + suffix)) + suffix;
}

function pausedLocale(apiSocket, timeout = DEADLINE_MS) {
    const flag = path.join(path.dirname(apiSocket), 'small-send-buffer');
    fs.writeFileSync(flag, '', { flag: 'wx' });
    const socket = net.createConnection({ path: apiSocket, allowHalfOpen: true, highWaterMark: 1024 });
    trackSocket(socket);
    socket.setTimeout(timeout, () => socket.destroy(new Error('Paused locale response timed out')));
    const received = [];
    const reply = new Promise((resolve, reject) => {
        socket.once('error', reject);
        socket.once('end', () => resolve(Buffer.concat(received)));
        socket.once('close', () => reject(new Error('Locale socket closed before reply')));
    });
    reply.catch(() => {});
    socket.pause();
    const started = once(socket, 'readable').then(() => {
        assert.equal(fs.existsSync(flag), false, 'API did not arm the slow-reader socket');
    });
    socket.once('connect', () => socket.end(
        'GET ' + LOCALE_PATH + ' HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n'));
    return {
        started,
        finish: () => {
            socket.on('data', (chunk) => received.push(chunk));
            socket.resume();
            return reply;
        },
        disconnect: () => socket.destroy()
    };
}

// A local Unix socket lets us split the proxy's upstream writes precisely.
function stagedRequest(apiSocket, first) {
    const socket = net.createConnection({ path: apiSocket });
    trackSocket(socket);
    let data = '';
    const result = new Promise((resolve, reject) => {
        socket.setEncoding('utf8').on('data', chunk => { data += chunk; });
        socket.once('error', reject);
        socket.once('end', () => resolve(data));
    });
    result.catch(() => {});
    if (first) socket.write(first);
    return {
        finish(last) {
            assert.equal(data, '', 'API responded to an incomplete request');
            socket.setTimeout(DEADLINE_MS, () => socket.destroy(new Error('API reply timed out')));
            socket.end(last);
            return result;
        },
        result
    };
}

function liveStatus(port, token) {
    const client = { events: 0 };
    const pathname = '/api/v1/deneb/events' + (token ? '?token=' + encodeURIComponent(token) : '');
    const req = request(port, pathname, {}, (response) => {
        try {
            assert.equal(response.statusCode, 200);
            assert.match(response.headers['content-type'], /^text\/event-stream\b/);
        } catch (error) {
            client.error = error;
        }
        let pending = '';
        response.setEncoding('utf8');
        response.on('data', (chunk) => {
            pending += chunk;
            let end;
            while ((end = pending.indexOf('\n\n')) !== -1) {
                const event = pending.slice(0, end);
                if (event === 'event: ping\ndata: 1') client.ping = true;
                if (event.startsWith('data: ')) {
                    client.lastEvent = event;
                    client.events++;
                }
                pending = pending.slice(end + 2);
            }
        });
        response.on('error', (error) => { client.error = error; });
    });
    req.on('error', (error) => { client.error = error; });
    req.end();
    client.close = () => req.destroy();
    return client;
}

function multipartPayload(body, filename) {
    return Buffer.concat([
        Buffer.from('--' + boundary + '\r\nContent-Disposition: form-data; name="owner"\r\n\r\nCura\r\n' +
            '--' + boundary + '\r\nContent-Disposition: form-data; name="file"; filename="' + filename +
            '"\r\nContent-Type: application/octet-stream\r\n\r\n'),
        body,
        Buffer.from('\r\n--' + boundary + '--\r\n')
    ]);
}

function upFilteredRgbaPng(width, height, colors) {
    function chunk(type, data) {
        const body = Buffer.concat([Buffer.from(type), data]);
        const result = Buffer.alloc(body.length + 8);
        let crc = -1;
        for (const byte of body) {
            crc ^= byte;
            for (let bit = 0; bit < 8; bit++) {
                crc = (crc >>> 1) ^ (crc & 1 ? 0xedb88320 : 0);
            }
        }
        result.writeUInt32BE(data.length);
        body.copy(result, 4);
        result.writeUInt32BE((~crc) >>> 0, result.length - 4);
        return result;
    }

    const header = Buffer.alloc(13);
    header.writeUInt32BE(width);
    header.writeUInt32BE(height, 4);
    header[8] = 8;
    header[9] = 6;
    const stride = width * 4 + 1;
    const scanlines = Buffer.alloc(stride * height);
    const pixel = Buffer.alloc(4);
    const previous = Buffer.alloc(4);
    for (let y = 0; y < height; y++) {
        const row = scanlines.subarray(y * stride, (y + 1) * stride);
        pixel.writeUInt32BE(colors[y % colors.length]);
        row[0] = 2; // Up filter predicts each channel from the previous row.
        row.fill(pixel.map((channel, index) => channel - previous[index]), 1);
        pixel.copy(previous);
    }
    return Buffer.concat([
        Buffer.from('89504e470d0a1a0a', 'hex'),
        chunk('IHDR', header),
        chunk('IDAT', deflateSync(scanlines)),
        chunk('IEND', Buffer.alloc(0))
    ]);
}

function startUpload(port, body, filename, { chunked = false, declaredLength } = {}) {
    const payload = multipartPayload(body, filename);
    const split = Math.floor(payload.length / 2);
    let req;
    const result = new Promise((resolve, reject) => {
        req = request(port, UPLOAD_PATH, {
            method: 'POST',
            headers: {
                'Content-Type': 'multipart/form-data; boundary=' + boundary,
                ...(chunked ? { 'Transfer-Encoding': 'chunked' } :
                    { 'Content-Length': declaredLength ?? payload.length })
            }
        }, (response) => collect(response, resolve, reject));
        req.once('error', reject);
    });
    // Cancellation rejects the client request before its response is awaited.
    result.catch(() => {});
    req.write(payload.subarray(0, split));
    return {
        finish: () => {
            req.setTimeout(DEADLINE_MS, () => req.destroy(new Error('Upload response deadline exceeded')));
            req.end(payload.subarray(split));
            return result;
        },
        cancel: () => req.destroy(),
        reset: () => req.socket.resetAndDestroy()
    };
}

function startSocketPost(apiSocket, pathname, contentType, firstBody, restBody, authorizations = []) {
    const socket = net.createConnection({ path: apiSocket, allowHalfOpen: true });
    trackSocket(socket);
    const result = new Promise((resolve, reject) => {
        socket.on('error', reject);
        let response = '';
        socket.setEncoding('utf8').on('data', (chunk) => { response += chunk; });
        socket.once('end', () => resolve(response));
    });
    result.catch(() => {});
    const headers = 'POST ' + pathname + ' HTTP/1.1\r\n' +
        'Host: localhost\r\nConnection: close\r\n' +
        (pathname === '/api/v1/deneb/auth' ? 'X-Deneb-HTTPS: 1\r\n' : '') +
        authorizations.map((value) => 'Authorization: ' + value + '\r\n').join('') +
        'Content-Type: ' + contentType + '\r\n' +
        'Content-Length: ' + (firstBody.length + restBody.length) + '\r\n\r\n';
    socket.write(Buffer.concat([Buffer.from(headers), firstBody]));
    return {
        finish: () => {
            socket.setTimeout(DEADLINE_MS, () => socket.destroy(new Error('Half-closed upload reply timed out')));
            socket.end(restBody);
            return result;
        },
        cancel: () => socket.destroy()
    };
}

function startSocketUpload(apiSocket, archive, filename,
    { pathname = UPLOAD_PATH, authorizations = [] } = {}) {
    const payload = multipartPayload(archive, filename);
    const split = Math.floor(payload.length / 2);
    return startSocketPost(apiSocket, pathname, 'multipart/form-data; boundary=' + boundary,
        payload.subarray(0, split), payload.subarray(split), authorizations);
}

function halfClosedUpload(apiSocket, archive, filename) {
    return startSocketUpload(apiSocket, archive, filename).finish();
}

async function enableAuth(port, password, root, apiSocket) {
    const pairing_code = execFileSync(apiBinary, ['--pair'], { cwd: root, encoding: 'utf8' }).trim();
    const setup = (socketPath) => new Promise((resolve, reject) => {
        const body = JSON.stringify({ password, auth_required: true, pairing_code });
        const req = request(port, '/api/v1/deneb/setup', {
            method: 'POST', socketPath,
            headers: { 'Content-Type': 'application/json', 'Content-Length': body.length, 'X-Deneb-HTTPS': '1' }
        }, (response) => collect(response, resolve, reject));
        req.once('error', reject);
        req.setTimeout(DEADLINE_MS, () => req.destroy(new Error('Auth setup timed out')));
        req.end(body);
    });
    // The stock HTTP proxy must strip the forged header. Only the direct
    // fixture connection represents the installed image's HTTPS proxy.
    assert.equal((await setup()).code, 403);
    return setup(apiSocket);
}

function digestAuthorization(challenge, password) {
    const match = /WWW-Authenticate: Digest realm="([^"]+)", nonce="([^"]+)"/i.exec(challenge);
    assert.ok(match, 'Digest challenge is present');
    const [, realm, nonce] = match;
    const nc = '00000001';
    const cnonce = 'upload-fixture';
    // Match the running Deneb server's existing Digest hash implementation.
    const md5 = (value) => execFileSync(digestFixture, { input: value, encoding: 'utf8' });
    const ha1 = md5('operator:' + realm + ':' + password);
    const ha2 = md5('POST:' + AUTH_UPLOAD_PATH);
    const response = md5([ha1, nonce, nc, cnonce, 'auth', ha2].join(':'));
    return 'Digest username="operator", realm="' + realm + '", nonce="' + nonce +
        '", uri="' + AUTH_UPLOAD_PATH + '", response="' + response +
        '", qop=auth, nc=' + nc + ', cnonce="' + cnonce + '"';
}

// A single persistent sibling lock serializes metadata replacement and cleanup.
const pendingFiles = ['deneb-cluster-print-job.json', 'deneb-cluster-print-job.json.lock'];

function countDescriptors(pid) {
    return fs.readdirSync('/proc/' + pid + '/fd').length;
}

function receiveBodies(pid) {
    const dir = '/proc/' + pid + '/fd';
    const bodies = new Map();
    for (const fd of fs.readdirSync(dir)) {
        const file = path.join(dir, fd);
        try {
            if (!path.basename(fs.readlinkSync(file)).startsWith('deneb-upload-')) continue;
            const stat = fs.statSync(file);
            // The extraction worker can have a second handle on this body.
            if (stat.size) bodies.set(stat.ino, file);
        } catch (error) {
            if (error.code !== 'ENOENT') throw error;
        }
    }
    return [...bodies.values()];
}

function extractorState(pid) {
    try {
        return fs.readFileSync('/proc/' + pid + '/status', 'utf8').match(/^State:\s*(.*)$/m)?.[1];
    } catch (error) {
        if (error.code !== 'ENOENT') throw error;
        return 'exited';
    }
}

async function assertResponsive(port, clients, advanceStatus, phase) {
    const before = clients.map((client) => client.events);
    const expected = advanceStatus();
    const freshEvents = withinDeadline('Four fresh SSE updates exceeded the deadline ' + phase, () =>
        clients.every((client, index) => {
            if (client.error) throw client.error;
            return client.events > before[index] && client.lastEvent === expected;
        }));
    const replies = Promise.all([get(port, STATUS_PATH), get(port, STATUS_PATH)]).then((results) => {
        for (const result of results) {
            assert.equal(result.code, 200);
            assert.equal(JSON.parse(result.data), 'idle');
        }
    });
    const checks = await Promise.allSettled([replies, freshEvents]);
    const failures = checks.filter((check) => check.status === 'rejected').map((check) => check.reason);
    if (failures.length) throw new AggregateError(failures, 'Status stalled ' + phase);
}

async function main() {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'du-'));
    let statusRevision = 1;
    function advanceStatus() {
        ++statusRevision;
        const pending = path.join(root, 'next-status-revision');
        fs.writeFileSync(pending, String(statusRevision));
        fs.renameSync(pending, path.join(root, 'status-revision'));
        return 'data: ' + JSON.stringify({ revision: statusRevision, fixture: '0'.repeat(1100) });
    }
    const extractionStarted = path.join(root, 'extraction-started');
    const releaseExtraction = path.join(root, 'release-extraction');
    const delayExtraction = path.join(root, 'delay-extraction');
    const failExtraction = path.join(root, 'fail-extraction');
    let releaseFd;
    function armExtraction() {
        fs.rmSync(extractionStarted, { force: true });
        fs.writeFileSync(delayExtraction, '');
    }
    async function blockedExtractor() {
        await withinDeadline('UFP extraction did not start', () =>
            fs.statSync(extractionStarted, { throwIfNoEntry: false })?.size > 0);
        const pid = Number(fs.readFileSync(extractionStarted, 'utf8'));
        assert.ok(pid > 1 && fs.existsSync('/proc/' + pid));
        return pid;
    }
    try {
        const temp = path.join(root, 'tmp');
        const pendingJob = path.join(temp, 'deneb-cluster-print-job.json');
        const spool = path.join(root, 'spool');
        const apiSocket = socketAddress(root, 'api.sock');
        fs.mkdirSync(temp);
        execFileSync('mkfifo', [releaseExtraction]);
        releaseFd = fs.openSync(releaseExtraction, fs.constants.O_RDWR | fs.constants.O_NONBLOCK);
        const bin = path.join(root, 'bin');
        fs.mkdirSync(bin);
        fs.writeFileSync(path.join(bin, 'unzip'), [
            '#!/bin/sh',
            'if [ -f "$DENEB_FAIL_EXTRACTION" ]; then',
            '    printf ";TIME:12\\n"',
            '    exit 50',
            'fi',
            'if [ "$3" = "3D/model.gcode" ] && [ -f "$DENEB_DELAY_EXTRACTION" ]; then',
            '    printf "%s\\n" "$$" > "$DENEB_EXTRACTION_STARTED"',
            '    IFS= read -r release < "$DENEB_RELEASE_EXTRACTION" || exit 1',
            'fi',
            'exec "$DENEB_REAL_UNZIP" "$@"',
            ''
        ].join('\n'), { mode: 0o700 });
        fs.mkdirSync(path.join(root, '3D'));
        fs.mkdirSync(path.join(root, 'Metadata'));
        fs.writeFileSync(path.join(root, 'web-auth.conf'), 'setup_complete=1\nauth_disabled=1\n');
        // Keep the compressed upload larger than the API's receive chunk.
        const comments = Array.from({ length: 512 }, (_, index) =>
            ';' + createHash('sha256').update(String(index)).digest('hex') + '\n');
        const gcode = ';TIME:12\nG28\n' + comments.join('');
        fs.writeFileSync(path.join(root, '3D', 'model.gcode'), gcode);
        // A 1×1 opaque red RGBA PNG. The accepted upload must publish a red preview.
        fs.writeFileSync(path.join(root, 'Metadata', 'thumbnail.png'), Buffer.from(
            'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==',
            'base64'));
        execFileSync(cmake, ['-E', 'tar', 'cf', 'job.ufp', '--format=zip',
            '3D/model.gcode', 'Metadata/thumbnail.png'], { cwd: root });
        const archive = fs.readFileSync(path.join(root, 'job.ufp'));
        const uploadedBodyExists = () => receiveBodies(api.pid).length > 0;

        const port = await unusedPort();
        const config = path.join(root, 'lighttpd.conf');
        const isolatedConfig = fs.readFileSync(packagedConfig, 'utf8')
            .replace('"/www/deneb"', JSON.stringify(root))
            .replace('server.port = 80', 'server.port = ' + port)
            .replace('"0.0.0.0"', '"127.0.0.1"')
            .replaceAll('"/var/run/deneb-api.sock"', JSON.stringify(apiSocket));
        fs.writeFileSync(config, isolatedConfig + '\nserver.upload-dirs = (' + JSON.stringify(temp) + ')\n');

        const api = startService(apiBinary, [], root, {
            ...process.env,
            PATH: bin + path.delimiter + process.env.PATH,
            DENEB_REAL_UNZIP: unzip,
            DENEB_FAIL_EXTRACTION: failExtraction,
            DENEB_DELAY_EXTRACTION: delayExtraction,
            DENEB_EXTRACTION_STARTED: extractionStarted,
            DENEB_RELEASE_EXTRACTION: releaseExtraction
        }).process;
        await withinDeadline('deneb-api socket did not start', () => fs.existsSync(apiSocket));
        const proxy = startService(lighttpd, ['-D', '-f', config], root).process;
        await withinDeadline('lighttpd did not start listening', () => children[1].log.includes('server started'));
        assert.equal((await get(port, STATUS_PATH)).code, 200);
        await withinDeadline('REST client socket did not close', () => sockets.size === 0);
        const baseline = [process.pid, api.pid, proxy.pid].map(countDescriptors);

        let clients = Array.from({ length: SSE_CLIENTS }, () => liveStatus(port));
        await withinDeadline('Four SSE streams did not deliver initial status and ping through lighttpd', () =>
            clients.every((client) => {
                if (client.error) throw client.error;
                return client.events === 1 && client.lastEvent === 'data: {"status":"idle","connected":true}' && client.ping;
            }));
        const active = [api.pid, proxy.pid].map(countDescriptors);
        assert.ok(active[0] >= baseline[1] + SSE_CLIENTS, 'API accepted four SSE clients');

        const owner = fs.statSync(apiSocket).ino;
        const secondOwner = startService(apiBinary, [], root);
        await withinDeadline('A second API owner remained alive', () => secondOwner.stopped);
        assert.equal(secondOwner.process.exitCode, 1);
        assert.match(secondOwner.log, /failed to create listen socket/);
        assert.equal(fs.statSync(apiSocket).ino, owner);

        const partial = stagedRequest(apiSocket, 'GET ' + STATUS_PATH + ' HTTP/1.1\r\nHo');
        await assertResponsive(port, clients, advanceStatus, 'with a split upstream header');
        assert.match(await partial.finish('st: localhost\r\n\r\n'), /^HTTP\/1\.1 200 OK\r\n/);
        for (const header of ['Bad header', 'Content-Length : 0', 'Content-Length: 12x',
            'Content-Length: 0\r\nContent-Length: 0',
            'Transfer-Encoding: chunked', 'Content-Length: 4096', 'Content-Length: 52428801']) {
            const malformed = stagedRequest(apiSocket);
            const rejection = await malformed.finish('GET ' + STATUS_PATH + ' HTTP/1.1\r\n' +
                header + '\r\n\r\n');
            assert.match(rejection, /^HTTP\/1\.1 400 Bad Request\r\n/);
            assert.equal(JSON.parse(rejection.split('\r\n\r\n')[1]).outcome, 'rejected');
        }

        const interrupted = startUpload(port, archive, 'interrupted.ufp');
        await withinDeadline('Partial multipart data did not reach the API', uploadedBodyExists);
        await assertResponsive(port, clients, advanceStatus, 'during incomplete upload');
        const overflow = await startUpload(port, archive, 'over-budget.ufp', {
            declaredLength: 50 * 1024 * 1024
        }).finish();
        assert.equal(overflow.code, 500, overflow.data);
        assert.equal(JSON.parse(overflow.data).message, 'Upload failed');
        interrupted.cancel();

        await assertResponsive(port, clients, advanceStatus, 'after cancellation');
        await withinDeadline('Cancellation did not release proxy/API upload resources', () =>
            fs.readdirSync(temp).length === 0 &&
            countDescriptors(api.pid) === active[0] && countDescriptors(proxy.pid) === active[1] &&
            sockets.size === SSE_CLIENTS);
        assert.equal(fs.existsSync(pendingJob), false);
        assert.ok(!fs.readdirSync(root).includes(path.basename(spool)),
            'An interrupted upload reached print storage');

        armExtraction();
        const cancelled = startUpload(port, archive, 'cancelled-finalization.ufp');
        // lighttpd registers a client socket for events only once it has to
        // wait for request data. If the whole request is already buffered at
        // its first read, the socket is never registered and the reset below
        // goes unseen until the API replies. Wait for part of the body to
        // reach the API, as a large upload would, before sending the rest.
        await withinDeadline('Partial finalization upload did not reach the API', uploadedBodyExists);
        void cancelled.finish();
        const cancelledPid = await blockedExtractor();
        assert.deepEqual(fs.readdirSync(temp), []);
        const [receiveSpool] = receiveBodies(api.pid);
        const bodyFd = fs.openSync(receiveSpool, 'r');
        try {
            assert.equal(fs.fstatSync(bodyFd).nlink, 0);
            assert.deepEqual(fs.readFileSync(bodyFd), archive);
        } finally {
            fs.closeSync(bodyFd);
        }
        const [staged, ...otherSpoolEntries] = fs.readdirSync(spool);
        assert.deepEqual(otherSpoolEntries, []);
        assert.match(staged, /^\.upload-/);
        assert.deepEqual(fs.readdirSync(path.join(spool, staged)), ['job']);
        await assertResponsive(port, clients, advanceStatus, 'while a later-cancelled UFP is extracted');
        // A TCP FIN after the full body is also a valid write-side half-close.
        // Send a reset so the proxy recognizes that the client discarded its reply.
        cancelled.reset();
        try {
            await withinDeadline('Finalization cancellation did not release its child and temp files', () =>
                !fs.existsSync('/proc/' + cancelledPid) && fs.readdirSync(temp).length === 0 &&
                countDescriptors(api.pid) === active[0] && countDescriptors(proxy.pid) === active[1]);
        } catch (error) {
            console.error('Upload finalization cancellation', {
                extractorPid: cancelledPid,
                extractorState: extractorState(cancelledPid),
                tempFiles: fs.readdirSync(temp),
                apiDescriptors: { actual: countDescriptors(api.pid), expected: active[0] },
                proxyDescriptors: { actual: countDescriptors(proxy.pid), expected: active[1] },
                clientSockets: { actual: sockets.size, expected: SSE_CLIENTS }
            });
            throw error;
        }
        assert.equal(fs.existsSync(pendingJob), false);
        assert.deepEqual(fs.readdirSync(spool), []);

        fs.writeFileSync(failExtraction, '');
        const failedExtraction = await startUpload(port, archive, 'failed-extraction.ufp').finish();
        fs.rmSync(failExtraction);
        assert.equal(failedExtraction.code, 400, failedExtraction.data);
        assert.equal(JSON.parse(failedExtraction.data).message, 'Failed to extract UFP model.gcode');
        assert.deepEqual(fs.readdirSync(spool), []);
        assert.deepEqual(fs.readdirSync(temp), []);

        const complete = startUpload(port, archive, 'completed.ufp');
        await withinDeadline('Second partial upload did not reach the API', uploadedBodyExists);
        await assertResponsive(port, clients, advanceStatus, 'during the subsequent upload');
        armExtraction();
        const completing = complete.finish();
        await blockedExtractor();
        await assertResponsive(port, clients, advanceStatus, 'while UFP extraction is blocked');
        fs.writeSync(releaseFd, 'continue\n');
        const result = await completing;
        fs.rmSync(delayExtraction);
        assert.equal(result.code, 201, result.data);
        const response = JSON.parse(result.data);
        assert.equal(response.message, 'Print job accepted');
        assert.match(response.uuid, /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
        assert.equal(response.name, 'completed.gcode');
        assert.equal(fs.readFileSync(path.join(spool, 'completed.gcode'), 'utf8'), gcode);
        assert.deepEqual(fs.readFileSync(path.join(root, 'deneb-active-thumb.rgb565')),
            Buffer.alloc(116 * 116 * 2, Buffer.from([0x00, 0xf8])));
        const pending = JSON.parse(fs.readFileSync(pendingJob, 'utf8'));
        assert.equal(pending.length, 1);
        assert.equal(pending[0].path, 'spool/completed.gcode');
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);

        // The proxy still translates chunked requests for the Content-Length API.
        const chunkedRetry = startUpload(port, archive, 'completed.ufp', { chunked: true });
        await assertResponsive(port, clients, advanceStatus, 'during a chunked multipart upload');
        const duplicate = await chunkedRetry.finish();
        assert.equal(duplicate.code, 200, duplicate.data);
        assert.equal(JSON.parse(duplicate.data).message, 'Print job already queued');
        assert.equal(JSON.parse(duplicate.data).uuid, response.uuid);

        // Keep the pending job while making the spool path unusable for staging.
        const savedSpool = path.join(root, 'saved-spool');
        fs.renameSync(spool, savedSpool);
        const blocker = fs.openSync(spool, 'wx', 0o600);
        try {
            fs.closeSync(blocker);
            const failedStage = await startUpload(port, archive, 'completed.ufp').finish();
            assert.equal(failedStage.code, 500, failedStage.data);
            assert.equal(JSON.parse(failedStage.data).message, 'Failed to save file');
            assert.deepEqual(JSON.parse(fs.readFileSync(pendingJob, 'utf8')), pending);
            assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        } finally {
            fs.rmSync(spool, { force: true });
            fs.renameSync(savedSpool, spool);
        }
        assert.equal(fs.readFileSync(path.join(spool, 'completed.gcode'), 'utf8'), gcode);

        const halfClosed = await halfClosedUpload(apiSocket, archive, 'completed.ufp');
        assert.match(halfClosed, /^HTTP\/1\.1 200 OK\r\n/);
        assert.match(halfClosed, /Print job already queued/);

        // Change from Open Access while a Web job is being prepared and
        // a Cura job is still being received. Only Cura may finish.
        armExtraction();
        const previous = startSocketUpload(apiSocket, archive, 'previous.ufp', { pathname: AUTH_UPLOAD_PATH });
        const discarded = previous.finish();
        const previousPid = await blockedExtractor();
        const cura = startSocketUpload(apiSocket, archive, 'completed.ufp');
        await withinDeadline('Cura body did not reach the API', () =>
            receiveBodies(api.pid).length === 2);
        const password = randomBytes(16).toString('hex');
        const setup = await enableAuth(port, password, root, apiSocket);
        assert.equal(setup.code, 200, setup.data);
        const credentials = JSON.parse(setup.data);
        assert.equal(credentials.auth_enabled, true);
        assert.equal(await discarded, '');
        await withinDeadline('Old Web upload or streams stayed active', () =>
            !fs.existsSync('/proc/' + previousPid) && sockets.size === 1 &&
            fs.readdirSync(spool).length === 1);
        fs.unlinkSync(delayExtraction);
        assert.match(await cura.finish(), /^HTTP\/1\.1 200 OK\r\n/);
        assert.deepEqual(fs.readdirSync(spool), ['completed.gcode']);
        clients = Array.from({ length: SSE_CLIENTS }, () => liveStatus(port, credentials.token));

        const loginBody = JSON.stringify({ password });
        const split = stagedRequest(apiSocket, 'POST /api/v1/deneb/auth HTTP/1.1\r\n' +
            'X-Deneb-HTTPS: 1\r\n' +
            'Content-Type: application/json\r\nContent-Length: ' + Buffer.byteLength(loginBody) +
            '\r\n\r\n' + loginBody.slice(0, 5));
        await assertResponsive(port, clients, advanceStatus, 'with a split login body');
        assert.match(await split.finish(loginBody.slice(5)), /^HTTP\/1\.1 200 OK\r\n/);

        // A boundary parameter selects spooling. Login still needs the complete JSON body.
        const login = startSocketPost(apiSocket, '/api/v1/deneb/auth',
            'application/json; boundary=' + boundary,
            Buffer.from(loginBody.slice(0, 5)), Buffer.from(loginBody.slice(5)));
        await withinDeadline('JSON login did not enter the spooled POST path', uploadedBodyExists);
        await assertResponsive(port, clients, advanceStatus, 'during the spooled JSON login');
        const loginReply = await login.finish();
        assert.match(loginReply, /^HTTP\/1\.1 200 OK\r\n/);
        const { token } = JSON.parse(loginReply.slice(loginReply.indexOf('\r\n\r\n') + 4));
        assert.ok(token);
        const bearer = 'Bearer ' + token;
        const authorizedUpload = (authorizations) => startSocketUpload(
            apiSocket, archive, 'completed.ufp', { pathname: AUTH_UPLOAD_PATH, authorizations });

        // Keep all eight API slots occupied while REST and SSE use the proxy.
        const uploads = [
            authorizedUpload(['Basic unused', bearer]),
            authorizedUpload(['Bearer invalid', bearer]),
            ...Array.from({ length: 6 }, () => authorizedUpload([bearer]))
        ];
        await withinDeadline('Eight partial uploads did not reach the API', () =>
            receiveBodies(api.pid).length === 8);
        await assertResponsive(port, clients, advanceStatus, 'with eight pending multipart uploads');
        const accepted = await uploads[0].finish();
        assert.match(accepted, /^HTTP\/1\.1 200 OK\r\n/);
        assert.match(accepted, /Print job already queued/);
        const rejected = await uploads[1].finish();
        assert.match(rejected, /^HTTP\/1\.1 401 Unauthorized\r\n/);
        for (const upload of uploads.slice(2)) upload.cancel();
        await withinDeadline('Eight-slot test retained upload files or descriptors', () =>
            countDescriptors(api.pid) === active[0] &&
            fs.readdirSync(temp).sort().join() === pendingFiles.join());

        const digest = digestAuthorization(rejected, password);
        const digestAccepted = await authorizedUpload([digest]).finish();
        assert.match(digestAccepted, /^HTTP\/1\.1 200 OK\r\n/);
        assert.match(digestAccepted, /Print job already queued/);
        const challenge = await authorizedUpload([]).finish();
        assert.match(challenge, /^HTTP\/1\.1 401 Unauthorized\r\n/);
        const badDigest = digestAuthorization(challenge, randomBytes(16).toString('hex'));
        const digestRejected = await authorizedUpload([badDigest]).finish();
        assert.match(digestRejected, /^HTTP\/1\.1 401 Unauthorized\r\n/);
        assert.deepEqual(JSON.parse(fs.readFileSync(pendingJob, 'utf8')), pending);

        // Keep response I/O tests separate from the upload cancellation sequence.
        const locales = path.join(root, 'locales');
        fs.mkdirSync(locales);
        const localePath = path.join(locales, 'test.json');
        for (const length of [65023, 65024, 65025, 65536]) {
            const expected = localeBody(length);
            fs.writeFileSync(localePath, expected);
            const response = await get(port, LOCALE_PATH);
            assert.equal(response.code, 200);
            assert.equal(response.headers['content-length'], String(length), 'locale Content-Length');
            assert.ok(Buffer.from(response.data).equals(Buffer.from(expected)), 'byte-exact locale response');
            assert.deepEqual(JSON.parse(response.data), JSON.parse(expected));
        }
        await withinDeadline('Locale proxy sockets did not close', () =>
            countDescriptors(api.pid) === active[0] && sockets.size === SSE_CLIENTS);

        const fullLocale = Buffer.from(localeBody(65536));
        const paused = pausedLocale(apiSocket);
        await paused.started;
        await assertResponsive(port, clients, advanceStatus, 'while a locale reader paused');
        await withinDeadline('Paused reader did not retain the pending API response', () =>
            countDescriptors(api.pid) === active[0] + 1 && sockets.size === SSE_CLIENTS + 1);
        const received = await paused.finish();
        const headerEnd = received.indexOf('\r\n\r\n');
        assert.ok(headerEnd > 0);
        const headers = received.subarray(0, headerEnd + 2).toString();
        assert.match(headers, /^HTTP\/1\.1 200 OK\r\n/);
        assert.match(headers, /\r\nContent-Length: 65536\r\n/);
        const body = received.subarray(headerEnd + 4);
        assert.equal(body.length, fullLocale.length, 'paused reader received the declared body length');
        assert.ok(body.equals(fullLocale), 'byte-exact locale response after resuming');

        const abandoned = pausedLocale(apiSocket);
        await abandoned.started;
        abandoned.disconnect();
        await withinDeadline('Paused responses did not release their sockets', () =>
            countDescriptors(api.pid) === active[0] && sockets.size === SSE_CLIENTS);

        // No client-side timers. Only the server can release these three descriptors.
        const stalled = pausedLocale(apiSocket, 0);
        await stalled.started;
        const idle = stagedRequest(apiSocket);
        const unfinished = stagedRequest(apiSocket, 'GET ' + STATUS_PATH + ' HTTP/1.1\r\n');
        await withinDeadline('Stalled reader and two waiting requests did not connect', () =>
            countDescriptors(api.pid) === active[0] + 3);
        await assertResponsive(port, clients, advanceStatus, 'with blocked API peers');
        await withinDeadline('HTTP wait deadlines did not release all three API sockets', () =>
            countDescriptors(api.pid) === active[0], 5000);
        assert.deepEqual(await Promise.all([idle.result, unfinished.result]), ['', '']);
        stalled.disconnect();
        await assertResponsive(port, clients, advanceStatus, 'after expiring blocked API peers');

        const latestStatus = clients[0].lastEvent;
        for (const client of clients) client.close();
        await withinDeadline('Client, API, or lighttpd descriptors did not return to idle', () =>
            sockets.size === 0 &&
            [process.pid, api.pid, proxy.pid].every((pid, index) => countDescriptors(pid) === baseline[index]));

        const reconnected = liveStatus(port, token);
        await withinDeadline('Reconnected SSE stream missed the current status', () => {
            if (reconnected.error) throw reconnected.error;
            return reconnected.events === 1 && reconnected.lastEvent === latestStatus;
        });
        reconnected.close();
        await withinDeadline('Reconnected SSE stream did not release its descriptors', () =>
            sockets.size === 0 &&
            [process.pid, api.pid, proxy.pid].every((pid, index) => countDescriptors(pid) === baseline[index]));

        const beforeRestart = Array.from({ length: SSE_CLIENTS }, () => liveStatus(port, token));
        await assertResponsive(port, beforeRestart, advanceStatus, 'before API restart');
        armExtraction();
        const terminating = startUpload(port, archive, 'shutdown-finalization.ufp');
        void terminating.finish();
        const terminatingPid = await blockedExtractor();
        api.kill('SIGTERM');
        await withinDeadline('API shutdown left an active extractor', () =>
            children[0].stopped && !fs.existsSync('/proc/' + terminatingPid));
        assert.equal(api.exitCode, 0);
        await withinDeadline('Shutdown left proxy or client sockets open', () =>
            sockets.size === 0 && countDescriptors(proxy.pid) === baseline[2]);
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        assert.deepEqual(fs.readdirSync(spool), ['completed.gcode']);

        const restarted = startService(apiBinary, [], root).process;
        await withinDeadline('Authenticated deneb-api socket did not start', () => fs.existsSync(apiSocket));
        const unauthorized = await get(port, '/api/v1/auth/verify');
        assert.equal(unauthorized.code, 401);
        assert.match(unauthorized.headers['www-authenticate'], /^Digest realm="[^"]+", nonce="[a-f0-9]+", qop="auth"$/);
        assert.deepEqual(JSON.parse(unauthorized.data), { message: 'Unauthorized' });
        const session = await startSocketPost(apiSocket, '/api/v1/deneb/auth', 'application/json',
            Buffer.from(loginBody), Buffer.alloc(0)).finish();
        assert.match(session, /^HTTP\/1\.1 200 OK\r\n/);
        const restored = JSON.parse(session.slice(session.indexOf('\r\n\r\n') + 4));
        assert.ok(restored.token);
        const afterRestart = Array.from({ length: SSE_CLIENTS }, () => liveStatus(port, restored.token));
        await assertResponsive(port, afterRestart, advanceStatus, 'after API restart');
        for (const client of afterRestart) client.close();
        await withinDeadline('Restarted stack did not return to idle', () =>
            sockets.size === 0 && [process.pid, restarted.pid, proxy.pid].every(
                (pid, index) => countDescriptors(pid) === baseline[index]));

        const pendingBodyAtExit = startSocketUpload(apiSocket, archive, 'incomplete.ufp');
        await withinDeadline('No body received before abrupt exit', () => receiveBodies(restarted.pid).length === 1);
        const stopped = once(restarted, 'close');
        assert.ok(restarted.kill('SIGKILL'));
        await stopped;
        pendingBodyAtExit.cancel();
        assert.equal(restarted.signalCode, 'SIGKILL');
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        assert.equal(fs.readFileSync(path.join(spool, 'completed.gcode'), 'utf8'), gcode);
    } catch (error) {
        for (const child of children) process.stderr.write(child.log);
        throw error;
    } finally {
        if (releaseFd !== undefined) {
            fs.writeSync(releaseFd, 'continue\n');
            fs.closeSync(releaseFd);
        }
        for (const socket of sockets) socket.destroy();
        await Promise.all(children.map(stopService));
        fs.rmSync(root, { recursive: true, force: true });
    }
}

// Preview decoding has separate fixtures so the proxy cancellation test keeps
// its original request sizes, connection sequence, and descriptor baseline.
async function testThumbnailUploads() {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'du-'));
    const temp = path.join(root, 'tmp');
    const apiSocket = socketAddress(root, 'api.sock');
    const thumbnailPath = path.join(root, 'deneb-active-thumb.rgb565');
    const pendingJob = path.join(temp, 'deneb-cluster-print-job.json');
    function acceptedUuid(reply) {
        assert.match(reply, /^HTTP\/1\.1 201 Created\r\n/);
        const {uuid} = JSON.parse(reply.slice(reply.indexOf('\r\n\r\n') + 4));
        assert.match(uuid, /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
        return uuid;
    }
    async function preview(id, suffix = '/preview_image', code = 404, headers = {}) {
        const request = http.get({socketPath: apiSocket, path: UPLOAD_PATH + '/' + id + suffix,
            headers, agent: false});
        request.setTimeout(DEADLINE_MS, () => request.destroy(new Error('preview timeout')));
        const [response] = await once(request, 'response');
        const chunks = [];
        for await (const chunk of response) chunks.push(chunk);
        const body = Buffer.concat(chunks);
        assert.equal(response.statusCode, code, suffix);
        assert.equal(response.headers['cache-control'], 'no-store');
        if (code === 404) assert.equal(body.length, 0);
        if (code === 200) assert.equal(response.headers['content-type'], 'image/bmp');
        return body;
    }
    let api;
    try {
        fs.mkdirSync(temp);
        fs.mkdirSync(path.join(root, '3D'));
        fs.mkdirSync(path.join(root, 'Metadata'));
        const gcode = ';TIME:12\nG28\n';
        fs.writeFileSync(path.join(root, '3D/model.gcode'), gcode);
        fs.writeFileSync(path.join(root, 'web-auth.conf'), 'setup_complete=1\nauth_disabled=1\n');

        function makeArchive(images, metadata = []) {
            const thumbnails = images.map((image, index) => {
                const name = 'Metadata/thumbnail-' + index + '.png';
                fs.writeFileSync(path.join(root, name), image);
                return name;
            });
            execFileSync(cmake, ['-E', 'tar', 'cf', 'job.ufp', '--format=zip',
                '3D/model.gcode', ...metadata, ...thumbnails], { cwd: root });
            return fs.readFileSync(path.join(root, 'job.ufp'));
        }

        api = startService(apiBinary, [], root, {
            ...process.env, PATH: path.dirname(unzip) + path.delimiter + process.env.PATH
        });
        await withinDeadline('deneb-api preview socket did not start', () => fs.existsSync(apiSocket));

        const overBudget = upFilteredRgbaPng(1024, 1025, [0xff000080]);
        const archive = makeArchive([overBudget]);
        const spool = path.join(root, 'spool');
        const saved = path.join(spool, 'large-preview.gcode');
        fs.mkdirSync(spool);
        const original = fs.openSync(saved, 'wx+');
        try {
            // Keep the read position at zero and pin the original inode through rollback.
            const previous = 'earlier job\n';
            assert.equal(fs.writeSync(original, previous, 0), Buffer.byteLength(previous));
            const before = fs.fstatSync(original, { bigint: true });
            // Deny queue registration after UFP extraction and publication.
            fs.mkdirSync(pendingJob + '.lock');
            const rejected = await halfClosedUpload(apiSocket, archive, 'large-preview.ufp');
            assert.match(rejected, /^HTTP\/1\.1 503 Service Unavailable\r\n/);
            assert.deepEqual(fs.readdirSync(spool), ['large-preview.gcode']);
            assert.equal(fs.readFileSync(original, 'utf8'), previous);
            const restored = fs.lstatSync(saved, { bigint: true });
            assert.equal(restored.dev, before.dev);
            assert.equal(restored.ino, before.ino);
        } finally {
            fs.closeSync(original);
        }
        assert.deepEqual(fs.readdirSync(temp), ['deneb-cluster-print-job.json.lock']);
        assert.equal(fs.existsSync(path.join(root, 'accepted-commands')), false);
        fs.rmdirSync(pendingJob + '.lock');
        const skipped = await halfClosedUpload(apiSocket, archive, 'large-preview.ufp');
        assert.match(skipped, /^HTTP\/1\.1 201 Created\r\n/);
        assert.deepEqual(fs.readdirSync(spool), ['large-preview.gcode']);
        assert.equal(fs.existsSync(thumbnailPath), false);
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        assert.equal(fs.readFileSync(path.join(root, 'spool/large-preview.gcode'), 'utf8'), gcode);
        fs.rmSync(pendingJob);

        const metadata = Array.from({ length: 255 }, (_, index) => {
            const name = 'Metadata/note-' + index + '.txt';
            fs.writeFileSync(path.join(root, name), 'Fixture metadata\n');
            return name;
        });

        // The eligible image occupies the last record within the lookup budget.
        const eligible = upFilteredRgbaPng(2048, 512, [0xff000080, 0x00ff0080, 0x0000ff80, 0xffff0080]);
        const mixed = await halfClosedUpload(apiSocket,
            makeArchive([overBudget, eligible], metadata.slice(0, -2)), 'mixed-preview.ufp');
        const id = acceptedUuid(mixed);
        assert.equal(fs.readFileSync(path.join(root, 'spool/mixed-preview.gcode'), 'utf8'), gcode);
        const expectedPreview = Buffer.alloc(116 * 116 * 2);
        const rowColors = [0x8021, 0x0421, 0x0031, 0x8421];
        for (let pixel = 0; pixel < 116 * 116; pixel++) {
            const y = Math.floor(pixel / 116);
            // The 4:1 source produces 29 image rows centered in the output.
            const color = y >= 43 && y < 72
                ? rowColors[Math.floor((y - 43) * 512 / 29) % rowColors.length] : 0x0843;
            expectedPreview.writeUInt16LE(color, pixel * 2);
        }
        assert.deepEqual(fs.readFileSync(thumbnailPath), expectedPreview);
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        const [queued] = JSON.parse(fs.readFileSync(pendingJob));
        assert.equal(queued.uuid, id);
        // The panel slot can be replaced by a different source at any time.
        const replacement = path.join(root, 'other-thumb.rgb565');
        fs.writeFileSync(replacement, Buffer.alloc(expectedPreview.length, 0xff), {flag: 'wx'});
        fs.renameSync(replacement, thumbnailPath);
        const bmp = await preview(id, '/preview_image', 200);
        assert.equal(bmp.toString('ascii', 0, 2), 'BM');
        assert.equal(bmp.readUInt32LE(2), bmp.length);
        assert.equal(bmp.readInt32LE(18), 116);
        assert.equal(bmp.readInt32LE(22), -116);
        assert.equal(bmp.readUInt16LE(28), 16);
        assert.equal(bmp.readUInt32LE(30), 3);
        assert.deepEqual([54, 58, 62].map(at => bmp.readUInt32LE(at)), [0xf800, 0x07e0, 0x001f]);
        assert.deepEqual(bmp.subarray(bmp.readUInt32LE(10)), expectedPreview);
        assert.deepEqual(await preview(id, '/preview', 200), bmp);
        await preview(id, '/preview_image', 401, {Authorization: 'Bearer invalid'});
        await preview('22222222-2222-4333-8aaa-bbbbbbbbbbbb');
        for (const suffix of ['/action', '/preview/extra', '/preview_image/', '/../preview_image'])
            await preview(id, suffix);
        assert.deepEqual(JSON.parse(fs.readFileSync(pendingJob)), [queued]);
        fs.writeFileSync(pendingJob, JSON.stringify([{...queued, deneb_tracker: queued.deneb_tracker + 1}]));
        await preview(id);
        fs.writeFileSync(pendingJob, JSON.stringify([{...queued, source: 'USB'}]));
        await preview(id);
        fs.writeFileSync(pendingJob, JSON.stringify([queued]));
        await stopService(api);
        api = startService(apiBinary, [], root, process.env);
        await withinDeadline('restarted preview socket', () => fs.existsSync(apiSocket));
        await preview(id);
        fs.rmSync(pendingJob);
        fs.rmSync(thumbnailPath);
        await preview(id);

        const late = await halfClosedUpload(apiSocket,
            makeArchive([eligible], metadata), 'late-preview.ufp');
        const lateId = acceptedUuid(late);
        assert.equal(fs.existsSync(thumbnailPath), false);
        assert.equal(fs.readFileSync(path.join(root, 'spool/late-preview.gcode'), 'utf8'), gcode);
        assert.deepEqual(fs.readdirSync(temp).sort(), pendingFiles);
        assert.equal(JSON.parse(fs.readFileSync(pendingJob))[0].uuid, lateId);
        await preview(lateId);
        // No publication for Web or Digital Factory uploads, even on UUID reuse.
        const image = makeArchive([upFilteredRgbaPng(2, 2, [0xff0000ff])]);
        for (const route of [UPLOAD_PATH + '/', AUTH_UPLOAD_PATH, UPLOAD_PATH]) {
            fs.rmSync(pendingJob);
            const field = (key, value) => '--' + boundary + '\r\nContent-Disposition: form-data; name="' +
                key + '"\r\n\r\n' + value + '\r\n';
            const prefix = field('job_instance_uuid', id) +
                (route === UPLOAD_PATH ? field('cloud_job_id', 'cloud-job') : '');
            const result = await startSocketPost(apiSocket, route, 'multipart/form-data; boundary=' + boundary,
                Buffer.from(prefix), multipartPayload(image, 'mixed-preview.ufp')).finish();
            assert.match(result, /^HTTP\/1\.1 201 Created\r\n/);
            assert.equal(JSON.parse(fs.readFileSync(pendingJob))[0].uuid, id);
            await preview(id, '/preview_image', route === UPLOAD_PATH + '/' ? 200 : 404);
        }
    } catch (error) {
        if (api) process.stderr.write(api.log);
        throw error;
    } finally {
        for (const socket of sockets) socket.destroy();
        if (api) await stopService(api);
        fs.rmSync(root, { recursive: true, force: true });
    }
}

async function testMultipartFileRange() {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'du-'));
    const temp = path.join(root, 'tmp');
    const apiSocket = socketAddress(root, 'api.sock');
    const contentType = 'multipart/form-data; boundary=' + boundary;
    let api;
    try {
        fs.mkdirSync(temp);
        fs.writeFileSync(path.join(root, 'web-auth.conf'), 'setup_complete=1\nauth_disabled=1\n');
        api = startService(apiBinary, [], root, process.env);
        await withinDeadline('deneb-api multipart socket did not start', () => fs.existsSync(apiSocket));

        const field = (name, value, padding = '') => '--' + boundary + padding +
            '\r\nContent-Disposition: form-data; name="' + name + '"\r\n\r\n' + value + '\r\n';
        const headers = Buffer.from(field('cloud_job_id', 'cloud-fixture', ' \t') + '--' + boundary +
            '\r\nContent-Disposition: form-data; name="file"; filename="range.gcode"\r\n\r\n');
        const text = Buffer.from(';TIME:12\n; nozzle_size=0.8\n; file bytes\0\r\n--' + boundary + '-text\r\n;');
        // The real delimiter starts at the end of the first parser buffer.
        const gcode = Buffer.concat([text, Buffer.alloc(8190 - headers.length - text.length, 0x61)]);
        const uuid = '12345678-1234-4567-89ab-1234567890ab';
        const suffix = Buffer.from('\r\n' + field('job_instance_uuid', uuid, '\t' + ' '.repeat(8192)) +
            field('job_instance_uuid', 'aaaaaaaa-bbbb-4ccc-adef-1234567890ab') + field('owner', 'Cura') +
            '--' + boundary + '-- \t');

        const truncated = await startSocketPost(apiSocket, UPLOAD_PATH, contentType, headers, gcode).finish();
        assert.match(truncated, /^HTTP\/1\.1 400 Bad Request\r\n/);
        assert.deepEqual(fs.readdirSync(temp), []);

        fs.writeFileSync(path.join(root, 'fail-metadata-read'), '');
        const unreadable = await startSocketPost(apiSocket, UPLOAD_PATH, contentType,
            Buffer.concat([headers, gcode]), suffix).finish();
        assert.match(unreadable, /^HTTP\/1\.1 503 Service Unavailable\r\n/);
        assert.deepEqual(fs.readdirSync(path.join(root, 'spool')), []);
        assert.deepEqual(fs.readdirSync(temp), []);

        // Six large but finite coordinates used to truncate the JSON reply.
        const outside = Buffer.from(';PRINT.MIN.X:-1e38\n;PRINT.MIN.Y:-1e38\n;PRINT.MIN.Z:-1e38\n' +
            ';PRINT.MAX.X:1e38\n;PRINT.MAX.Y:1e38\n;PRINT.MAX.Z:1e38\n');
        const rejected = await startSocketPost(apiSocket, UPLOAD_PATH, contentType,
            Buffer.concat([headers, outside]), suffix).finish();
        assert.match(rejected, /^HTTP\/1\.1 422 /);
        assert.match(JSON.parse(rejected.split('\r\n\r\n')[1]).message, /X min 0 mm, got -1e\+38 mm/);
        assert.deepEqual(fs.readdirSync(path.join(root, 'spool')), []);
        assert.deepEqual(fs.readdirSync(temp), []);

        const uploaded = await startSocketPost(apiSocket, UPLOAD_PATH, contentType,
            Buffer.concat([headers, gcode]), suffix).finish();
        assert.match(uploaded, /^HTTP\/1\.1 201 Created\r\n/);
        assert.deepEqual(fs.readFileSync(path.join(root, 'spool/range.gcode')), gcode);
        const pending = JSON.parse(fs.readFileSync(path.join(temp, 'deneb-cluster-print-job.json'), 'utf8'));
        assert.equal(pending[0].uuid, uuid);
        assert.equal(pending[0].cloud_job_id, 'cloud-fixture');
        assert.equal(pending[0].owner, 'Cura');
        assert.equal(pending[0].name, 'range.gcode');
        assert.equal(pending[0].path, 'spool/range.gcode');
        assert.equal(pending[0].configuration[0].print_core_id, '0.8 mm');
        assert.equal(pending[0].status, 'wait_user_action');
    } catch (error) {
        if (api) process.stderr.write(api.log);
        throw error;
    } finally {
        for (const socket of sockets) socket.destroy();
        if (api) await stopService(api);
        fs.rmSync(root, { recursive: true, force: true });
    }
}

main().then(testThumbnailUploads).then(testMultipartFileRange).catch((error) => {
    console.error(error);
    process.exitCode = 1;
});
