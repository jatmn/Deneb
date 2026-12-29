// SPDX-License-Identifier: MPL-2.0
'use strict';
// Host-only server setup and teardown for the image transport tests.
const { spawnSync } = require('node:child_process');
const { once } = require('node:events');
const fs = require('node:fs');
const {fixtureRoot, signalExit, startService, unusedPort} = require('./service_fixture.cjs');
const path = require('node:path');
const {socketAddress} = require('./socket_address.cjs');
const { setTimeout: delay } = require('node:timers/promises');

const files = path.resolve(__dirname, '../../image/packages/deneb-web/files');

// Keep the original poll count and interval, including the last wait on failure.
async function waitFor(ready, attempts = 100) {
    for (let i = 0; i < attempts; ++i) {
        if (ready()) return true;
        await delay(20);
    }
    return false;
}

// Start binary in root and wait until its stderr satisfies ready.
async function start(root, children, binary, args, ready) {
    const service = startService(binary, args, root);
    await once(service.child, 'spawn');
    children.push(service);
    if (await waitFor(() => ready(service.log) || service.stopped) && ready(service.log)) return service.child;
    throw new Error('Server startup failed: ' + service.log);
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
    const root = fixtureRoot(prefix);
    const helper = path.join(root, 'px5g');
    const socket = socketAddress(root, 'api.sock');
    const staged = path.resolve(path.dirname(api), 'image-www');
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

    function prepareProxy(dir, www) {
        const installed = proxyConfig('lighttpd.conf', dir, www, socket, px5g);
        const configure = (port, tlsPort) => installed
            .replace('server.port = 80', 'server.port = ' + port)
            .replace('":443"', '"127.0.0.1:' + tlsPort + '"');
        return () => startProxy(root, children, lighttpd, configure);
    }

    // After SIGKILL the stale socket path alone cannot signal readiness.
    const startApi = () => start(root, children, api, [], log => log.includes('deneb-api: listening on api.sock'));

    function run(test) {
        return test().catch(error => {
            console.error(error);
            // The server logs show what the API and lighttpd saw before the failure.
            for (const {child, log} of children)
                console.error('--- ' + path.basename(child.spawnfile) + ' stderr\n' + log);
            process.exitCode = 1;
        }).finally(async () => {
            for (const {child} of children.reverse()) {
                if (child.exitCode !== null || child.signalCode !== null) continue;
                await signalExit(child);
            }
            fs.rmSync(root, { recursive: true, force: true });
        });
    }

    return { root, helper, socket, staged, installPx5g, generate, prepareProxy, startApi, run };
};

module.exports.waitFor = waitFor;

// Keep the packaged proxy rules. Substitute only host fixture locations,
// the loopback listener and the host TLS adapter.
function proxyConfig(name, dir, www, socket, px5g) {
    return fs.readFileSync(path.join(files, name), 'utf8')
        .replace('server.bind = "0.0.0.0"', 'server.bind = "127.0.0.1"')
        .replace('/etc/deneb/tls', dir)
        .replace('/www/deneb', www)
        .replaceAll('/var/run/deneb-api.sock', socket)
        .replace('mod_mbedtls', px5g ? 'mod_mbedtls' : 'mod_openssl');
}
module.exports.proxyConfig = proxyConfig;
