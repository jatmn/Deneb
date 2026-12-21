// SPDX-License-Identifier: MPL-2.0
'use strict';
// Unix socket addresses for host fixtures under a deeply nested TMPDIR.
const fs = require('node:fs');
const path = require('node:path');

// Linux sun_path holds 108 bytes, including the terminating NUL.
const SUN_PATH_MAX = 107;

// Return the address that reaches the socket a fixture creates as name in
// dir. The fixture binds the short relative name in its working directory.
// When dir/name fits sun_path it is returned unchanged. Otherwise dir is
// reached through a symlink in a new private directory in /tmp, which is
// removed when this process exits.
function socketAddress(dir, name) {
    const direct = path.join(dir, name);
    if (Buffer.byteLength(direct) <= SUN_PATH_MAX) return direct;
    const link = fs.mkdtempSync('/tmp/deneb-sock-');
    process.once('exit', () => fs.rmSync(link, { recursive: true, force: true }));
    fs.symlinkSync(path.resolve(dir), path.join(link, 'd'));
    return path.join(link, 'd', name);
}

module.exports = { socketAddress };
