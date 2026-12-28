// SPDX-License-Identifier: MPL-2.0
'use strict';
// Host-only server setup and teardown for the image transport tests.
const { spawn, spawnSync } = require('node:child_process');
const { once } = require('node:events');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const { setTimeout: delay } = require('node:timers/promises');

const files = path.resolve(__dirname, '../../image/packages/deneb-web/files');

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

module.exports = function imageServer(prefix, api, lighttpd, px5g) {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), prefix));
    const helper = path.join(root, 'px5g');
    const children = [];

    function installPx5g() {
        if (px5g) {
            fs.symlinkSync(path.resolve(px5g), helper);
        } else {
            // Distribution CI uses the equivalent OpenSSL certificate options.
            fs.writeFileSync(helper, '#!/bin/sh\n[ "$1" = selfsigned ] || exit 1\nshift\n' +
                'exec openssl req -x509 -nodes -sha256 "$@"\n', { mode: 0o700 });
        }
    }

    const generate = (dir, clock = '') => spawnSync('sh', [path.join(files, 'deneb-web-certificate'), dir], {
        env: { ...process.env, PATH: clock + root + path.delimiter + process.env.PATH }
    });

    function prepareProxy(dir, www, socket) {
        const installed = fs.readFileSync(path.join(files, 'lighttpd.conf'), 'utf8');
        const configure = (port, tlsPort) => installed
            .replace('server.port = 80', 'server.port = ' + port)
            .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
            .replace('":443"', '"127.0.0.1:' + tlsPort + '"')
            .replace('/etc/deneb/tls', dir)
            .replace('/www/deneb', www)
            .replaceAll('/var/run/deneb-api.sock', socket)
            .replace('mod_mbedtls', px5g ? 'mod_mbedtls' : 'mod_openssl');
        return () => startProxy(root, children, lighttpd, configure);
    }

    // After SIGKILL the stale socket path alone cannot signal readiness.
    const startApi = () => start(root, children, api, [], log => log.includes('deneb-api: listening on api.sock'));

    function run(test) {
        return test().catch(error => {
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
    }

    return { root, helper, installPx5g, generate, prepareProxy, startApi, run };
};
