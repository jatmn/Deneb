// SPDX-License-Identifier: MPL-2.0
'use strict';
// socketAddress() keeps short paths and removes its /tmp alias when the test
// process ends, whether it exits or is stopped by a signal.
const assert = require('node:assert/strict');
const { once } = require('node:events');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const {fixtureRoot} = require('./service_fixture.cjs');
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

async function run(dir, signal) {
    const proc = spawn(process.execPath, ['-e', child, helper, dir, signal ? 'wait' : 'exit'],
        {stdio: ['ignore', 'pipe', 'inherit'], timeout: 10000, killSignal: 'SIGKILL'});
    async function published() {
        let out = '';
        for await (const chunk of proc.stdout) {
            out += chunk;
            if (!out.includes('\n')) continue;
            const alias = out.slice(0, out.indexOf('\n'));
            if (signal) {
                try {
                    assert.ok(fs.lstatSync(path.join(alias, 'd')).isSymbolicLink(), 'alias published');
                } catch (error) {
                    proc.kill('SIGKILL');
                    fs.rmSync(alias, {recursive: true, force: true});
                    throw error;
                }
                proc.kill(signal);
            }
            return alias;
        }
    }
    return Promise.all([once(proc, 'exit'), published()]);
}

async function main() {
    const root = fixtureRoot('deneb-socket-address-');
    try {
        // A short path is returned as is, whatever TMPDIR is. It is not created.
        assert.equal(socketAddress('/tmp/deneb-short', 'api.sock'), '/tmp/deneb-short/api.sock');

        let deep = root;
        // Both names must need an alias, so nest past the shorter one.
        while (Buffer.byteLength(path.join(deep, 'api.sock')) <= 107)
            deep = path.join(deep, 'nested-temporary-directory');
        fs.mkdirSync(deep, { recursive: true });

        for (const signal of [undefined, 'SIGTERM', 'SIGINT', 'SIGHUP']) {
            const [exit, alias] = await run(deep, signal);
            assert.deepEqual(exit, signal ? [null, signal] : [0, null],
                signal && signal + ' exit status');
            assert.ok(alias && !fs.existsSync(alias), 'alias removed on ' + (signal || 'exit'));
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
