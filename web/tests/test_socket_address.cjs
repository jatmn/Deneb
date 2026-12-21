// SPDX-License-Identifier: MPL-2.0
'use strict';
// socketAddress() keeps short paths and removes its /tmp alias when the test
// process ends, whether it exits or is stopped by a signal.
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { socketAddress } = require('./socket_address.cjs');

const helper = path.join(__dirname, 'socket_address.cjs');
// The child prints the alias directory, then waits or exits as told.
const child = `
const { socketAddress } = require(process.argv[1]);
const address = socketAddress(process.argv[2], 'api.sock');
socketAddress(process.argv[2], 'preview.sock');
process.stdout.write(address.slice(0, address.lastIndexOf('/d/')) + '\\n');
if (process.argv[3] === 'wait') setInterval(() => {}, 1000);
`;

function run(dir, mode, signal) {
    return new Promise((resolve, reject) => {
        const proc = spawn(process.execPath, ['-e', child, helper, dir, mode],
            { stdio: ['ignore', 'pipe', 'inherit'] });
        let out = '';
        let alias = null;
        const timer = setTimeout(() => {
            proc.kill('SIGKILL');
            reject(new Error(`child did not finish (${mode})`));
        }, 10000);
        proc.stdout.on('data', (chunk) => {
            out += chunk;
            if (alias !== null || !out.includes('\n')) return;
            alias = out.slice(0, out.indexOf('\n'));
            if (!signal) return;
            try {
                assert.ok(fs.lstatSync(path.join(alias, 'd')).isSymbolicLink(), 'alias published');
            } catch (error) {
                proc.kill('SIGKILL');
                fs.rmSync(alias, { recursive: true, force: true });
                reject(error);
                return;
            }
            proc.kill(signal);
        });
        proc.on('error', reject);
        proc.on('exit', (code, sig) => {
            clearTimeout(timer);
            resolve({ alias, code, signal: sig });
        });
    });
}

async function main() {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deneb-socket-address-'));
    try {
        // A short path is returned as is, whatever TMPDIR is. It is not created.
        assert.equal(socketAddress('/tmp/deneb-short', 'api.sock'), '/tmp/deneb-short/api.sock');

        let deep = root;
        // Both names must need an alias, so nest past the shorter one.
        while (Buffer.byteLength(path.join(deep, 'api.sock')) <= 107)
            deep = path.join(deep, 'nested-temporary-directory');
        fs.mkdirSync(deep, { recursive: true });

        const exited = await run(deep, 'exit');
        assert.deepEqual([exited.code, exited.signal], [0, null]);
        assert.ok(exited.alias && !fs.existsSync(exited.alias), 'alias removed on exit');

        for (const signal of ['SIGTERM', 'SIGINT', 'SIGHUP']) {
            const stopped = await run(deep, 'wait', signal);
            assert.deepEqual([stopped.code, stopped.signal], [null, signal], `${signal} exit status`);
            assert.ok(stopped.alias && !fs.existsSync(stopped.alias), `alias removed on ${signal}`);
        }
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
    console.log('socket address tests passed');
}

main().catch((error) => {
    console.error(error);
    process.exit(1);
});
