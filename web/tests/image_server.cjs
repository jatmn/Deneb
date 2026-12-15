// SPDX-License-Identifier: MPL-2.0
'use strict';
// Host-only server startup and port selection for the image HTTPS tests.
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const net = require('node:net');
const { setTimeout: delay } = require('node:timers/promises');

// Start binary in root and wait until its stderr satisfies ready.
// The child is added to children so the test can stop it.
async function start(root, children, binary, args, ready) {
    const child = spawn(binary, args, { cwd: root, stdio: ['ignore', 'ignore', 'pipe'] });
    let log = '';
    child.stderr.setEncoding('utf8').on('data', chunk => { log += chunk; });
    children.push(child);
    for (let i = 0; i < 100; ++i) {
        if (ready(log)) return child;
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

module.exports = { start, unusedPort };
