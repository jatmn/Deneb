// SPDX-License-Identifier: MPL-2.0
'use strict';
// Unix socket addresses for host fixtures under a deeply nested TMPDIR.
const fs = require('node:fs');
const path = require('node:path');

// Linux sun_path holds 108 bytes, including the terminating NUL.
const SUN_PATH_MAX = 107;
const SIGNALS = ['SIGTERM', 'SIGINT', 'SIGHUP'];
const links = [];

function removeLinks() {
    while (links.length) fs.rmSync(links.pop(), { recursive: true, force: true });
}

// A signal skips the exit event. Remove the aliases, then let the signal
// end the process as it would have, so the exit status stays the same.
function onSignal(signal) {
    removeLinks();
    for (const name of SIGNALS) process.removeListener(name, onSignal);
    process.kill(process.pid, signal);
}

// Return the address that reaches the socket a fixture creates as name in
// dir. The fixture binds the short relative name in its working directory.
// When dir/name fits sun_path it is returned unchanged. Otherwise dir is
// reached through a symlink in a new private directory in /tmp, which is
// removed when this process exits or is stopped by a signal.
function socketAddress(dir, name) {
    const direct = path.join(dir, name);
    if (Buffer.byteLength(direct) <= SUN_PATH_MAX) return direct;
    const link = fs.mkdtempSync('/tmp/deneb-sock-');
    if (!links.length) {
        process.once('exit', removeLinks);
        for (const name of SIGNALS) process.once(name, onSignal);
    }
    links.push(link);
    fs.symlinkSync(path.resolve(dir), path.join(link, 'd'));
    return path.join(link, 'd', name);
}

module.exports = { socketAddress };
