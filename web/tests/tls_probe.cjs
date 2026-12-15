// SPDX-License-Identifier: MPL-2.0
'use strict';
// Host-only TLS handshake probes for the image HTTPS tests.
const assert = require('node:assert/strict');
const { once } = require('node:events');
const tls = require('node:tls');

// OpenSSL 3 renamed the SSLv3 alert prefix to SSL/TLS.
const PROTOCOL_VERSION = /^ERR_SSL_TLSV1_ALERT_PROTOCOL_VERSION$/;
const HANDSHAKE_FAILURE = /^ERR_SSL_(SSLV3|SSL\/TLS)_ALERT_HANDSHAKE_FAILURE$/;

function handshake(port, options) {
    return new Promise((resolve, reject) => {
        const socket = tls.connect({ host: '127.0.0.1', port, servername: 'deneb.local', ...options }, () => {
            resolve({ protocol: socket.getProtocol(), cipher: socket.getCipher().standardName,
                fingerprint: socket.getPeerCertificate()?.fingerprint256 });
            socket.end();
        });
        socket.once('error', reject);
        socket.setTimeout(3000, () => socket.destroy(new Error('TLS handshake deadline exceeded')));
    });
}

// First complete the client's offer against a local server that accepts it,
// so a client unable to offer it cannot pass. Certificate checks stay on.
// When the control has a certificate (control.cert, which must name
// deneb.local), it is the trusted CA. A certificate-less control, such as
// the PSK one, falls back to the caller's ca, which no certificate is
// checked against. Then require the server under test to
// refuse the same offer with a TLS alert. A timeout or a client-side error
// has no alert code and fails the assertion.
async function refuses(port, ca, client, control, code) {
    const server = tls.createServer(control, socket => socket.end());
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    try {
        await handshake(server.address().port, { ...client, ca: control.cert ?? ca });
    } finally {
        server.close();
    }
    await assert.rejects(handshake(port, { ca, ...client }), { code });
}

module.exports = { handshake, refuses, PROTOCOL_VERSION, HANDSHAKE_FAILURE };
