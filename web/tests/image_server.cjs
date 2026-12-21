// SPDX-License-Identifier: MPL-2.0
'use strict';
// Host-only server startup and port selection for the image HTTPS tests.
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const fs = require('node:fs');
const net = require('node:net');
const path = require('node:path');
const { setTimeout: delay } = require('node:timers/promises');

// Start binary in root and wait until its stderr satisfies ready.
// The child is added to children so the test can stop it.
// child.log() returns its stderr so far, for failure reports.
async function start(root, children, binary, args, ready) {
    const child = spawn(binary, args, { cwd: root, stdio: ['ignore', 'ignore', 'pipe'] });
    // Let the caller clean up earlier children if this executable is missing.
    await once(child, 'spawn');
    let log = '';
    let closed = false;
    child.stderr.setEncoding('utf8').on('data', chunk => { log += chunk; });
    // 'close' comes after the exit and the last stderr bytes.
    child.once('close', () => { closed = true; });
    child.log = () => log;
    children.push(child);
    for (let i = 0; i < 100; ++i) {
        if (ready(log)) return child;
        if (closed) break;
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

// Write root/test.conf from configure(port, tlsPort) and start lighttpd on it.
// unusedPort() frees each port before lighttpd binds it, so a test running
// in parallel can take one first. Only that bind failure starts again, on
// new ports; any other startup failure is reported at once.
async function startProxy(root, children, lighttpd, configure) {
    for (let attempt = 1; ; ++attempt) {
        const port = await unusedPort();
        let tlsPort;
        do { tlsPort = await unusedPort(); } while (tlsPort === port);
        fs.writeFileSync(path.join(root, 'test.conf'), configure(port, tlsPort));
        try {
            const proxy = await start(root, children, lighttpd, ['-D', '-f', 'test.conf'],
                log => log.includes('server started'));
            return { proxy, port, tlsPort };
        } catch (error) {
            if (attempt === 3 || !/bind\(\) [^\n]*Address already in use/.test(error.message))
                throw error;
        }
    }
}

module.exports = { start, startProxy, unusedPort };
