// SPDX-License-Identifier: MPL-2.0
// Supervised Ethernet RAM preview only. Supply this boot's public certificate.
'use strict';
const fs = require('node:fs');
const https = require('node:https');
const { isIPv4 } = require('node:net');
const { setTimeout: delay } = require('node:timers/promises');

class PreviewError extends Error {}

function checkStatus(body, stream) {
    const data = JSON.parse(body);
    const nozzle = stream ? data.nozzle_temp_cur : data.heads[0].extruders[0].hotend.temperature.current;
    const bed = stream ? data.bed_temp_cur : data.bed.temperature.current;
    if (data.status !== 'idle' || data.connected !== true || data.has_error !== false ||
        !Number.isFinite(nozzle) || !Number.isFinite(bed)) throw new Error('Expected live idle telemetry');
}

async function run(origin, ca, {hold = 30000, silence = 5000, timeout = 2500, log = console.log} = {}) {
    const url = new URL(origin);
    if (url.protocol !== 'https:' || !isIPv4(url.hostname) || url.origin !== origin ||
        !/^-----BEGIN CERTIFICATE-----[^-]+-----END CERTIFICATE-----$/.test(ca.trim()))
        throw new Error('Expected HTTPS IPv4 origin and one public certificate');

    const stop = new AbortController();
    const {signal} = stop;
    // Connect to the supplied IP, verifying the name on the preview certificate.
    const get = path => new Promise((resolve, reject) => {
        https.get(new URL(path, url), {
            ca, servername: 'deneb.local', rejectUnauthorized: true, agent: false, signal
        }, resolve).on('error', reject);
    });

    async function status() {
        const timer = setTimeout(() => stop.abort(), timeout);
        try {
            const res = await get('/api/v1/printer');
            if (res.statusCode !== 200) throw new Error('Status request failed');
            let body = '';
            for await (const chunk of res.setEncoding('utf8')) {
                body += chunk;
                if (body.length > 4096) throw new Error('Oversized status');
            }
            checkStatus(body, false);
        } finally {
            clearTimeout(timer);
        }
    }

    let ready = 0;
    async function stream() {
        // Only complete events feed the watchdog. Require a snapshot and at
        // least one subsequent update or heartbeat on each connection.
        const timer = setTimeout(() => stop.abort(), silence);
        try {
            const res = await get('/api/v1/deneb/events');
            if (res.statusCode !== 200 || !/^text\/event-stream\b/.test(res.headers['content-type']))
                throw new Error('Stream request failed');
            let pending = '';
            let events = 0;
            for await (const chunk of res.setEncoding('utf8')) {
                const frames = (pending + chunk).split('\n\n');
                pending = frames.pop();
                if (pending.length > 4096) throw new Error('Oversized pending event');
                for (const frame of frames) {
                    if (frame.length > 4096) throw new Error('Oversized event');
                    if (frame.startsWith('data: ')) checkStatus(frame.slice(6), true);
                    else if (!events || frame !== 'event: ping\ndata: 1') throw new Error('Invalid event');
                    timer.refresh();
                    if (++events === 2) ready++;
                }
            }
            throw new Error('Stream ended');
        } finally {
            clearTimeout(timer);
        }
    }

    const clients = [];
    let phase;
    try {
        for (const count of [1, 4]) {
            phase = 'sse' + count;
            while (clients.length < count)
                clients.push(stream().catch(error => stop.abort(error)));
            while (ready < count) await delay(20, null, {signal});
            await status();
            signal.throwIfAborted();
            log(`Collect ${phase} now (${hold / 1000} seconds)`);
            await delay(hold, null, {signal});
            await status();
            signal.throwIfAborted();
        }
    } catch (cause) {
        throw new PreviewError(`Preview failed during ${phase}`, {cause});
    } finally {
        stop.abort();
        await Promise.all(clients);
    }
    log('PASS: live streams and concurrent status reads complete. Collect drain after connections settle.');
}

module.exports = run;
if (require.main === module) {
    if (process.argv.length !== 4) {
        console.error('Collect idle first. Usage: node preview_clients.cjs https://PRINTER_IP public-cert.pem');
        process.exitCode = 2;
    } else {
        // Never emit addresses, filenames, status payloads or TLS errors.
        fs.promises.readFile(process.argv[3], 'utf8')
            .then(ca => run(process.argv[2], ca))
            .catch(error => {
                const reason = error instanceof PreviewError
                    ? error.message : 'Check preview address and public certificate';
                console.error('FAIL: ' + reason);
                process.exitCode = 1;
            });
    }
}
