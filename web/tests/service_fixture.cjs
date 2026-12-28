// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const {execFileSync} = require('node:child_process');
const fs = require('node:fs');
const http = require('node:http');
const path = require('node:path');
const net = require('node:net');
const {setTimeout: delay} = require('node:timers/promises');

// Each caller keeps its original polling interval and deadline.
function pollEvery(interval, deadline) {
    return async (description, predicate, timeout = deadline) => {
        const end = performance.now() + timeout;
        do {
            if (predicate()) return;
            await delay(interval);
        } while (performance.now() < end);
        assert.fail(description);
    };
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

// Collect complete local replies as bytes. The caller owns status, encoding
// and framing assertions. Streaming and half-closed requests stay separate.
function localReply(options, body, timeout, message) {
    return new Promise((resolve, reject) => {
        const req = http.request({...options, agent: false}, res => {
            const chunks = [];
            res.on('data', chunk => chunks.push(chunk));
            res.once('error', reject);
            res.once('end', () => resolve({status: res.statusCode, headers: res.headers, data: Buffer.concat(chunks)}));
        });
        req.once('error', reject);
        req.setTimeout(timeout, () => req.destroy(new Error(message)));
        req.end(body);
    });
}

function previewCertificate(root, openssl, stdio) {
    execFileSync(openssl, ['req', '-x509', '-nodes', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
        '-subj', '/CN=deneb.local', '-addext', 'subjectAltName=DNS:deneb.local', '-days', '1',
        '-keyout', 'key', '-out', 'cert'], {cwd: root, stdio});
    return fs.readFileSync(path.join(root, 'cert'), 'utf8');
}

module.exports = {localReply, previewCertificate, pollEvery, unusedPort};
