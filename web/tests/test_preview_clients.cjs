// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const {execFileSync} = require('node:child_process');
const {once} = require('node:events');
const fs = require('node:fs');
const https = require('node:https');
const os = require('node:os');
const path = require('node:path');
const {setTimeout: delay} = require('node:timers/promises');
const run = require('./preview_clients.cjs');

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-clients-'));
function certificate() {
    execFileSync(process.argv[2] || 'openssl', ['req', '-x509', '-nodes', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
        '-subj', '/CN=deneb.local', '-addext', 'subjectAltName=DNS:deneb.local', '-days', '1',
        '-keyout', 'key', '-out', 'cert'], {cwd: root, stdio: 'ignore'});
    return fs.readFileSync(path.join(root, 'cert'), 'utf8');
}

async function test() {
    const other = certificate();
    const cert = certificate();
    const key = fs.readFileSync(path.join(root, 'key'));
    const streams = new Set();
    const ping = 'event: ping\ndata: 1\n\n';
    const state = {status: 'idle', connected: true, has_error: false};
    let mode;
    const server = https.createServer({key, cert}, (req, res) => {
        assert.ok(mode, 'A mismatched certificate must stop before the HTTP request');
        assert.equal(req.method, 'GET');
        if (req.url === '/api/v1/printer') {
            assert.ok(streams.size === 1 || streams.size === 4);
            if (mode === 'stall') return res.write('{');
            if (mode === 'busy') res.statusCode = 503;
            if (mode === 'drop' && streams.size === 4) streams.values().next().value.end();
            res.end(JSON.stringify({...state, connected: mode !== 'offline',
                bed: {temperature: {current: 20}},
                heads: [{extruders: [{hotend: {temperature: {current: 21}}}]}]}));
            return;
        }
        assert.equal(req.url, '/api/v1/deneb/events');
        streams.add(res);
        // Keep the stream healthy during failed REST reads. A stalled status
        // call must time out independently of the SSE watchdog.
        const heartbeat = mode !== 'silent' ? setInterval(() => res.write(ping), 50) : null;
        res.once('close', () => {
            clearInterval(heartbeat);
            streams.delete(res);
        });
        res.writeHead(200, {'Content-Type': 'text/event-stream'});
        if (mode === 'ping') return res.write(ping);
        if (mode === 'invalid') return res.write('data: {"filename":"private"}\n\n');
        res.write('data: ' + JSON.stringify({...state, nozzle_temp_cur: 21, bed_temp_cur: 20}) + '\n\n');
        if (mode !== 'silent') res.write(ping);
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    const url = 'https://127.0.0.1:' + server.address().port;
    try {
        await assert.rejects(run(url, other));
        await assert.rejects(run(url, cert + key));
        await assert.rejects(run(url + '/path', cert));
        for (mode of ['ping', 'invalid', 'silent', 'stall', 'busy', 'offline', 'drop']) {
            const lines = [];
            await assert.rejects(run(url, cert, {hold: 60, timeout: 200, silence: 600, log: s => lines.push(s)}),
                mode === 'drop' ? /during sse4/ : /during sse1/);
            assert.equal(lines.filter(s => s.startsWith('Collect sse1')).length, mode === 'drop' ? 1 : 0);
            assert.ok(lines.every(s => !/PASS|private/.test(s)));
            for (let i = 0; streams.size && i < 100; ++i) await delay(10);
            assert.equal(streams.size, 0);
        }
    } finally {
        server.close();
        server.closeAllConnections();
    }
    console.log('PASS: invalid preview origin, TLS mismatch, broken streams and failed status reads');
}

test().finally(() => fs.rmSync(root, {recursive: true, force: true}))
    .catch(error => { console.error(error); process.exitCode = 1; });
