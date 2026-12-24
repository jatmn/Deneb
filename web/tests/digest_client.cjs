// SPDX-License-Identifier: MPL-2.0
'use strict';
// Let curl, a standard Digest client, answer a challenge from the API.
// curl sends its answer to a local server that repeats the challenge.
// The test then sends that same header to the API, as often and to
// whichever path it needs.
const assert = require('node:assert/strict');
const { execFile } = require('node:child_process');
const { once } = require('node:events');
const http = require('node:http');
const { promisify } = require('node:util');

async function digestAnswer(challenge, user, password, method, uri) {
    let answer;
    const server = http.createServer((req, res) => {
        answer = req.headers.authorization;
        res.writeHead(answer ? 204 : 401, { 'WWW-Authenticate': challenge, Connection: 'close' });
        res.end();
    }).listen(0, '127.0.0.1');
    await once(server, 'listening');
    try {
        await promisify(execFile)('curl', ['--disable', '--silent', '--show-error', '--noproxy', '*',
            '--max-time', '5', '--digest', '--user', user + ':' + password, '--request', method,
            'http://127.0.0.1:' + server.address().port + uri]);
    } finally {
        server.close();
    }
    assert.match(answer, /^Digest /);
    return answer;
}

module.exports = { digestAnswer };
