// SPDX-License-Identifier: MPL-2.0
'use strict';
const assert = require('node:assert/strict');
const {execFileSync, spawn} = require('node:child_process');
const {once} = require('node:events');
const fs = require('node:fs');
const http = require('node:http');
const path = require('node:path');
const net = require('node:net');
const os = require('node:os');
const {setTimeout: delay} = require('node:timers/promises');
const {format} = require('node:util');

const fixtureRoot = prefix => fs.mkdtempSync(path.join(os.tmpdir(), prefix));
const countDescriptors = pid => fs.readdirSync('/proc/' + pid + '/fd').length;

// Check each worker handoff before removing its marker for the next request.
function consumeText(file, expected) {
    assert.equal(fs.readFileSync(file, 'utf8'), expected, path.basename(file));
    fs.unlinkSync(file);
}

function writeFixture(dir, name, contents, options) {
    const file = path.join(dir, name);
    fs.writeFileSync(file, contents, options);
    return file;
}

// Publish the worker's input before dispatch, with no intervening promise
// turn. Keep the record for the worker or an explicit postcondition.
function primeRequest(file, data, send, options) {
    fs.writeFileSync(file, data, options);
    return send();
}

// An absent record is itself an input. ENOENT during the transition must
// fail the test rather than silently dispatching against an old snapshot.
function afterUnlink(file, send) {
    fs.unlinkSync(file);
    return send();
}

const inject = (root, flag, send) => primeRequest(path.join(root, flag), '', send);

// Use the same open file for checks and I/O, even if its name is replaced.
function withFileSync(file, flags, inspect) {
    const fd = fs.openSync(file, flags);
    try {
        return inspect(fd);
    } finally {
        fs.closeSync(fd);
    }
}

// Keep stderr until close, including output written just before exit.
// History writers also report readiness on stdout and must propagate spawn errors.
function startService(binary, args, cwd, env, {captureOutput = false, children} = {}) {
    const child = spawn(binary, args, {cwd, env, stdio: captureOutput ? 'pipe' : ['ignore', 'ignore', 'pipe']});
    const service = {child, log: '', output: '', stopped: false};
    child.stderr.setEncoding('utf8').on('data', chunk => { service.log += chunk; });
    if (captureOutput) child.stdout.setEncoding('utf8').on('data', chunk => { service.output += chunk; });
    service.done = new Promise((resolve, reject) => {
        child.on('error', error => {
            if (captureOutput) reject(error);
            else service.log += error.message + '\n';
        });
        child.once('close', (code, signal) => {
            service.stopped = true;
            resolve({code, signal});
        });
    });
    service.done.catch(() => {}); // A writer can fail before its caller awaits it.
    children?.push(service);
    return service;
}

// Several fixtures check the exact exit signal or restart on exit, before close.
function signalExit(child, signal = 'SIGTERM') {
    const exited = once(child, 'exit');
    child.kill(signal);
    return exited;
}

async function stopService(service, timeout) {
    if (service.stopped) return;
    const {child} = service;
    if (child.exitCode === null && child.signalCode === null) child.kill('SIGTERM');
    const force = setTimeout(() => child.kill('SIGKILL'), timeout);
    try {
        await service.done;
    } finally {
        clearTimeout(force);
    }
}

// Each caller keeps its original polling interval and deadline.
function pollEvery(interval, deadline) {
    return async (description, predicate, timeout = deadline) => {
        const end = performance.now() + timeout;
        do {
            if (predicate()) return;
            await delay(interval);
        } while (performance.now() < end);
        assert.fail(description);
    };
}

function listenLocal(server) {
    server.listen(0, '127.0.0.1');
    return once(server, 'listening');
}

async function unusedPort() {
    const server = net.createServer();
    await listenLocal(server);
    const port = server.address().port;
    await new Promise((resolve, reject) => {
        server.close((error) => error ? reject(error) : resolve());
    });
    return port;
}

// Check only the selected fields in order, then allow further inspection.
function expectFields(record, expected) {
    for (const [name, value] of Object.entries(expected)) assert.equal(record[name], value, name);
    return record;
}

// Check an HTTP reply or host command before using its output.
// Include the response body or stderr where the caller needs it.
function expectStatus(reply, expected, message) {
    const detail = typeof message === 'function' ? message(reply) : message;
    assert.equal(reply.status, expected, detail);
    return reply;
}

// Run each input only after the preceding response was checked. Avoid
// including credentials in failures unless the caller selects a safe label.
async function expectReplies(status, send, inputs, describe) {
    for (const [index, input] of inputs.entries())
        expectStatus(await send(input), status, describe ? describe(input) : 'case ' + (index + 1));
}

const parseJson = reply => JSON.parse(reply.data);

function expectJson(reply, status, message) {
    return parseJson(expectStatus(reply, status, message));
}

function expectOutcome(reply, status, outcome, message) {
    assert.equal(expectJson(reply, status, message).outcome, outcome);
}

function expectBody(reply, status, body, message) {
    assert.deepEqual(expectJson(reply, status, message), body);
}

function privateResult(reply, status, message) {
    expectStatus(reply, status, message);
    assert.match(reply.headers['cache-control'], /no-store/);
    return parseJson(reply);
}

function materialCheck(root, guid) {
    const profile = path.join(root, 'catalog', guid + '.json');
    return (reply, status, version, message, detail) => {
        expectStatus(reply, status, detail);
        if (message) assert.equal(parseJson(reply).message, message);
        assert.deepEqual(JSON.parse(fs.readFileSync(profile)), {guid, version});
    };
}

// Keep the framing identical for single-file forms and split binary uploads.
// Some clients omit the file's Content-Type entirely.
function multipart(boundary) {
    const type = 'multipart/form-data; boundary=' + boundary;
    const header = (name, mime) => '--' + boundary + '\r\nContent-Disposition: form-data; name="file"; filename="' +
        name + '"\r\n' + (mime ? 'Content-Type: ' + mime + '\r\n' : '') + '\r\n';
    const end = '\r\n--' + boundary + '--\r\n';
    return {type, header, end, file: (name, text, mime) => header(name, mime) + text + end};
}

// Raw replies for the local API, UTF-8 for the tracked proxy. A split
// upload must not start its response deadline until its last write.
function startReply(options, timeout, message, {trackSocket, encoding} = {}) {
    let req;
    const result = new Promise((resolve, reject) => {
        req = http.request({...options, agent: false}, res => {
            const chunks = [];
            res.on('data', chunk => chunks.push(chunk));
            res.once('error', reject);
            res.once('end', () => {
                const bytes = Buffer.concat(chunks);
                resolve({status: res.statusCode, headers: res.headers, data: encoding ? bytes.toString(encoding) : bytes});
            });
        });
        if (trackSocket) req.on('socket', trackSocket);
        req.once('error', reject);
    });
    function finish(body) {
        if (req) {
            req.setTimeout(timeout, () => req.destroy(new Error(message)));
            req.end(body);
        }
        return result;
    }
    return {req, result, finish};
}

function localReply(options, body, timeout, message) {
    return startReply(options, timeout, message).finish(body);
}

function previewCertificate(root, openssl, stdio) {
    execFileSync(openssl, ['req', '-x509', '-nodes', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
        '-subj', '/CN=deneb.local', '-addext', 'subjectAltName=DNS:deneb.local', '-days', '1',
        '-keyout', 'key', '-out', 'cert'], {cwd: root, stdio});
    return fs.readFileSync(path.join(root, 'cert'), 'utf8');
}

function reportFailure(error) {
    process.exitCode = 1;
    // Preserve the stack as one log entry, including line separators JSON leaves literal.
    const message = JSON.stringify(format(error));
    console.error(message.replace(/[\u0085\u2028\u2029]/gu, c => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0')));
}

// A pending promise alone lets Node exit successfully before the last assertion.
function runChecks(first, ...rest) {
    const stalled = () => reportFailure(Error('Stalled checks from ' + first.name));
    process.once('beforeExit', stalled);
    let done = first();
    for (const next of rest) done = done.then(next);
    done.catch(reportFailure).finally(() => process.off('beforeExit', stalled));
}

module.exports = {
    // Keep the host suites on the same strict comparisons and promise-based waits.
    assert, fs, path, once, delay,
    reportFailure, runChecks, expectFields, expectJson, expectReplies, expectStatus, expectOutcome, expectBody, privateResult,
    parseJson, multipart, materialCheck,
    fixtureRoot, consumeText, writeFixture, primeRequest, afterUnlink, inject, countDescriptors, listenLocal, unusedPort, withFileSync, pollEvery,
    signalExit, startService, stopService, startReply, localReply, previewCertificate
};
