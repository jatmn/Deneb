// SPDX-License-Identifier: MPL-2.0
const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { socketAddress } = require('./socket_address.cjs');
const { setTimeout: delay } = require('node:timers/promises');

const apiBinary = process.argv[2];
const guid = '11111111-2222-4333-8aaa-bbbbbbbbbbbb';
const fallbackGuid = '22222222-2222-4333-8aaa-bbbbbbbbbbbb';
const defaultGuid = '00000000-0000-0000-0000-000000000000';
const pla = '506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9';
const petg = '1cbfaeb3-1906-4b26-b2e7-6f777a8c197a';
const abs = '60636bb4-518f-42e7-8237-fe77b194ebe0';

function requestJson(socketPath, reqPath, timeout, body, expectedStatus, method = body ? 'PUT' : 'GET',
                     contentType = 'application/json') {
    return new Promise((resolve, reject) => {
        const options = {socketPath, path: reqPath, agent: false, method};
        if (body) {
            options.headers = {'Content-Type': contentType, 'Content-Length': Buffer.byteLength(body)};
        }
        const req = http.request(options, (res) => {
            let response = '';
            res.setEncoding('utf8');
            res.on('data', (chunk) => { response += chunk; });
            res.once('error', reject);
            res.on('end', () => {
                try {
                    assert.equal(res.statusCode, expectedStatus, response);
                    if (expectedStatus === 204)
                        assert.equal(res.headers['content-length'], undefined);
                    resolve(expectedStatus === 204 ? response : JSON.parse(response));
                } catch (error) {
                    reject(error);
                }
            });
        });
        req.once('error', reject);
        req.setTimeout(timeout, () => req.destroy(new Error(`Request timeout: ${reqPath}`)));
        req.end(body);
    });
}

function getJson(socketPath, reqPath, timeout = 2000) {
    return requestJson(socketPath, reqPath, timeout, null, 200);
}

async function checkPendingActions(socketPath, tmp) {
    const action = (name, status = 200, id = guid) => requestJson(socketPath,
        '/cluster-api/v1/print_jobs/' + id + '/action', 2000, JSON.stringify({action: name}), status);
    // What Cura's Override button sends on the local network. The cloud sends an action.
    const override = (status = 200, id = guid, body = '{"force": true}') => requestJson(socketPath,
        '/cluster-api/v1/print_jobs/' + id, 2000, body, status);
    const remove = (id, status) => requestJson(socketPath,
        '/cluster-api/v1/print_jobs/' + id, 2000, null, status, 'DELETE');
    const accepted = () => fs.readFileSync(path.join(tmp, 'accepted-commands'), 'utf8').trim().split('\n');
    const marker = path.join(tmp, 'block-pending-cleanup');
    const file = path.join(tmp, 'tmp', 'deneb-cluster-print-job.json');
    fs.mkdirSync(path.dirname(file));
    // The stub consumes each flag once. Fail if a previous flag survived.
    const mark = (flag) => fs.writeFileSync(flag, '', {flag: 'wx'});
    const assertAbsent = (name) => assert.throws(() => fs.readFileSync(name), {code: 'ENOENT'});
    const replaceQueue = (contents) => {
        const next = file + '.new';
        fs.writeFileSync(next, contents, {flag: 'wx'});
        fs.renameSync(next, file);
    };
    const queue = (tracker, changes, uuid = guid) => replaceQueue(JSON.stringify([{
        deneb_tracker: tracker, uuid, path: 'spool/test.gcode', status: 'wait_user_action',
        configuration_changes_required: changes
    }]));
    const material = [{type_of_change: 'material_change', origin_name: 'PLA', target_name: 'PETG'}];
    queue(undefined, material);
    assert.equal((await action('continue', 503)).message, 'Missing queue tracker');
    assert.equal((await action('cancel', 503)).message, 'Missing queue tracker');
    assert.equal((await override(503)).message, 'Missing queue tracker');
    replaceQueue('[{"deneb_tracker":');
    assert.equal((await action('cancel', 503)).message, 'Missing queue tracker');
    assert.ok(!fs.existsSync(path.join(tmp, 'accepted-commands')));
    queue(1, []);
    assert.equal((await action('continue', 503)).message, 'Failed to continue print');

    queue(1, material);
    const original = fs.readFileSync(file, 'utf8');
    const occupied = path.join(tmp, 'occupied-plate');
    mark(occupied);
    const printer = await getPrinter(socketPath);
    assert.equal(printer.status, 'printing');
    assert.ok(!JSON.stringify(printer).includes('123456789'));
    assert.equal(await getJson(socketPath, '/api/v1/printer/status'), 'printing');
    assert.deepEqual(await getJson(socketPath, '/cluster-api/v1/print_jobs'), []);
    await requestJson(socketPath, '/cluster-api/v1/print_jobs', 2000, '{}', 409, 'POST');
    for (const verb of ['continue', 'cancel', 'resume', 'stop'])
        assert.match((await action(verb, 409)).message, /touchscreen/);
    assert.match((await override(409)).message, /touchscreen/);
    await remove(guid, 409);
    assert.equal(fs.readFileSync(file, 'utf8'), original);
    assertAbsent(path.join(tmp, 'accepted-commands'));
    fs.unlinkSync(occupied);
    assert.equal(await getJson(socketPath, '/api/v1/printer/status'), 'idle');
    assert.equal((await getPrinter(socketPath)).status, 'idle');
    assert.equal((await getJson(socketPath, '/cluster-api/v1/print_jobs'))[0].uuid, guid);
    for (const id of [fallbackGuid, '0', defaultGuid, guid + '/extra']) {
        await action('continue', 409, id);
        await action('cancel', 409, id);
        await override(409, id);
        await remove(id, 409);
    }
    for (const body of ['{"force": false}', '{"force": "true"}', '{"force": 1}', '{"job": {"force": true}}',
        '{"force": true', '{"force": trueish}', '{"force": true} {}', '{"force": true}\0', '{}',
        'force', '{"action": "force"}'])
        assert.match((await override(400, guid, body)).message, /force/, body);
    await action('continue', 409, guid + '/preview_image');
    await action('cancel', 409, guid + '/preview_image');
    await remove(guid + '/preview_image', 409);
    assert.equal(fs.readFileSync(file, 'utf8'), original);
    assert.ok(!fs.existsSync(path.join(tmp, 'accepted-commands')));
    mark(marker);
    const warning = {message: 'Command accepted. Check job status. Do not retry.'};
    const unknown = {message: 'Command unconfirmed. Check job status. Do not retry.'};
    assert.deepEqual(await action('continue'), warning);
    assertAbsent(marker);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');
    // Status in the stub remains idle. Repeating Continue must not send another start.
    assert.deepEqual(await action('continue'), unknown);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');

    assert.deepEqual(accepted(), ['JOB']);
    queue(2, material);
    assert.deepEqual(await override(), {message: 'OK'});
    assert.ok(JSON.parse(fs.readFileSync(file))[0].configuration_changes_handled);
    // Cancel an independent job that has never received Continue.
    queue(3, material);
    const refused = path.join(tmp, 'refuse-idle-abort');
    mark(refused);
    mark(marker);
    assert.deepEqual(await action('cancel'), warning);
    fs.unlinkSync(refused); // An idle ABORT would have consumed this flag.
    assertAbsent(marker);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');
    assert.deepEqual(await action('continue'), unknown);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');
    assert.deepEqual(await action('cancel'), unknown);
    assert.deepEqual(accepted(), ['JOB', 'JOB']);
    queue(4, material);
    assert.deepEqual(await action('continue'), {message: 'OK'});
    assert.deepEqual(await action('continue'), unknown);
    assert.deepEqual(accepted(), ['JOB', 'JOB', 'JOB']);

    queue(5, material);
    mark(path.join(tmp, 'block-stop-cleanup'));
    const cancel = await requestJson(socketPath, '/api/v1/print_job/state', 2000, '"abort"', 200);
    assert.match(cancel.message, /Cancel accepted. Queue not cleared/);
    assert.equal(cancel.accepted, true);
    assert.equal(cancel.queue_cleared, false);
    assert.deepEqual(await action('continue'), unknown);
    assert.deepEqual(accepted(), ['JOB', 'JOB', 'JOB', 'ABORT']);

    queue(6, material);
    mark(path.join(tmp, 'block-stop-cleanup'));
    const stop = await requestJson(socketPath, '/api/v1/print_job/state', 2000, '"stop"', 200);
    assert.match(stop.message, /Stop accepted. Queue not cleared/);
    assert.deepEqual(await action('continue'), unknown);

    queue(7, material);
    const lost = path.join(tmp, 'lose-pending-reply');
    mark(lost);
    assert.deepEqual(await action('continue'), unknown);
    assert.deepEqual(await action('continue'), unknown);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');
    // An unanswered idle check is safe to repeat. The earlier start is not.
    const idleLost = path.join(tmp, 'idle-reply-lost');
    mark(idleLost);
    assert.equal((await action('cancel', 503)).message, 'Failed to cancel print');
    assertAbsent(idleLost);
    assert.equal(JSON.parse(fs.readFileSync(file))[0].status, 'wait_user_action');
    assert.deepEqual(await action('continue'), unknown);
    assert.deepEqual(await action('cancel'), {message: 'OK'});
    assertAbsent(file);
    assert.equal(fs.statSync(file + '.lock').size, 0);
    assert.deepEqual(accepted(), ['JOB', 'JOB', 'JOB', 'ABORT', 'ABORT', 'JOB']);

    // The service can be busy even while Cura's snapshot still says idle.
    queue(8, material);
    mark(lost);
    assert.deepEqual(await action('continue'), unknown);
    const queued = fs.readFileSync(file);
    const claims = fs.readFileSync(file + '.lock');
    const busy = path.join(tmp, 'service-busy');
    mark(busy);
    await action('cancel', 409);
    assertAbsent(busy);
    assert.deepEqual(fs.readFileSync(file), queued);
    assert.deepEqual(fs.readFileSync(file + '.lock'), claims);
    assert.deepEqual(await action('continue'), unknown);
    const beforeClear = accepted();
    assert.equal(beforeClear.length, 7);
    assert.equal(beforeClear.at(-1), 'JOB');
    // The Web snapshot is idle, but the service may already be preparing
    // the job. A busy service or lost confirmation must preserve the claim.
    for (const [flag, status] of [['service-busy', 409], ['idle-reply-lost', 503]]) {
        const check = path.join(tmp, flag);
        mark(check);
        await remove(guid, status);
        assertAbsent(check);
        assert.deepEqual(fs.readFileSync(file), queued);
        assert.deepEqual(fs.readFileSync(file + '.lock'), claims);
        assert.deepEqual(accepted(), beforeClear);
    }
    assert.equal(await requestJson(socketPath, '/cluster-api/v1/print_jobs/' + guid,
        2000, null, 204, 'DELETE'), '');
    assertAbsent(file);
    assert.equal(fs.statSync(file + '.lock').size, 0);
    assert.deepEqual(accepted(), beforeClear);

    // A damaged queue must not turn a queue choice into an active Resume.
    const paused = path.join(tmp, 'paused-job');
    fs.writeFileSync(paused, '');
    try {
        assert.equal(await getJson(socketPath, '/api/v1/print_job/state'), 'paused');
        queue(9, material, fallbackGuid);
        const other = fs.readFileSync(file, 'utf8');
        for (const verb of ['pause', 'resume', 'continue', 'abort', 'cancel', 'stop'])
            await action(verb, 409, fallbackGuid);
        await remove(fallbackGuid, 409);
        // Nor may Override resume the paused print.
        for (const id of [guid, fallbackGuid])
            assert.deepEqual(await override(409, id), {message: 'Print job changed'});
        assert.equal(fs.readFileSync(file, 'utf8'), other);
        assert.deepEqual(accepted(), beforeClear);
        queue(undefined, material);
        const untracked = fs.readFileSync(file, 'utf8');
        for (const contents of ['', '[{"deneb_tracker":', untracked]) {
            replaceQueue(contents);
            for (const verb of ['continue', 'resume', 'print', 'force', 'start'])
                assert.equal((await action(verb, 503)).message, 'Missing queue tracker');
            assert.equal(fs.readFileSync(file, 'utf8'), contents);
        }
        assert.deepEqual(accepted(), beforeClear);
        const resume = await requestJson(socketPath, '/api/v1/print_job/state', 2000, '"resume"', 200);
        assert.deepEqual(resume, {message: 'OK'});
        assert.deepEqual(accepted(), [...beforeClear, 'RESUME']);
        assert.equal(fs.readFileSync(file, 'utf8'), untracked);

        // With no queue, cluster Resume still targets the paused job.
        fs.unlinkSync(file);
        assert.deepEqual(await action('resume'), {message: 'OK'});

        // A Pause that comes too early says so on both routes, and works later.
        const state = (status, verb = 'pause') =>
            requestJson(socketPath, '/api/v1/print_job/state', 2000, JSON.stringify(verb), status);
        const preparing = path.join(tmp, 'still-preparing');
        const early = {message: 'Pause is not possible yet. The print has to heat the nozzle first.'};
        const sent = accepted();
        mark(preparing);
        assert.deepEqual(await action('pause', 409), early);
        assert.deepEqual(await state(409), early);
        assert.deepEqual(accepted(), sent);
        fs.unlinkSync(preparing);
        assert.deepEqual(await action('pause'), {message: 'OK'});
        assert.deepEqual(await state(200), {message: 'OK'});
        assert.deepEqual(accepted(), [...sent, 'PAUSE', 'PAUSE']);
        // So does a Resume that waits for a material change, or for the answer after it.
        const open = {message: 'Resume is not possible yet. Finish the material change on the touchscreen first.'};
        for (const reason of ['material-changing', 'material-asked']) {
            const waiting = path.join(tmp, reason);
            mark(waiting);
            assert.deepEqual(await action('resume', 409), open);
            assert.deepEqual(await state(409, 'resume'), open);
            fs.unlinkSync(waiting);
        }
        assert.deepEqual(accepted(), [...sent, 'PAUSE', 'PAUSE']);
        fs.writeFileSync(path.join(tmp, 'accepted-commands'), sent.join('\n') + '\n');
        assert.deepEqual(accepted(), [...beforeClear, 'RESUME', 'RESUME']);
        queue(10, material, fallbackGuid);
        assert.deepEqual(await action('cancel'), {message: 'OK'});
        assert.equal(JSON.parse(fs.readFileSync(file))[0].uuid, fallbackGuid);
        assert.equal(await remove(guid, 204), '');
        assert.deepEqual(accepted(), [...beforeClear, 'RESUME', 'RESUME', 'ABORT', 'ABORT']);

        // An explicit refusal permits a retry. Immediate repeats for
        // this job must send just one scoped ABORT, even across callers.
        const beforeStop = accepted();
        mark(refused);
        await action('stop', 503);
        assertAbsent(refused);
        assert.deepEqual(await action('stop'), {message: 'OK'});
        assert.deepEqual(await action('stop'), {message: 'OK'});
        assert.deepEqual(accepted(), [...beforeStop, 'ABORT']);
        // Active DELETE is a separate scoped abort, even during Stop cooldown.
        assert.equal(await remove(guid, 204), '');
        assert.deepEqual(accepted(), [...beforeStop, 'ABORT', 'ABORT']);
        assert.equal(JSON.parse(fs.readFileSync(file))[0].uuid, fallbackGuid);
        fs.writeFileSync(path.join(tmp, 'replacement-job'), '');
        assert.deepEqual(await action('stop', 200, fallbackGuid), {message: 'OK'});
        assertAbsent(file);
        await requestJson(socketPath, '/api/v1/print_job/state', 2000, '"stop"', 200);
        assert.deepEqual(accepted(), [...beforeStop, 'ABORT', 'ABORT', 'ABORT']);

        fs.unlinkSync(path.join(tmp, 'replacement-job'));
        queue(11, material);
        mark(lost);
        assert.deepEqual(await action('stop'), unknown);
        assert.equal(JSON.parse(fs.readFileSync(file))[0].uuid, guid);
        assert.deepEqual(accepted(), [...beforeStop, 'ABORT', 'ABORT', 'ABORT', 'ABORT']);
    } finally {
        fs.unlinkSync(paused);
    }

    // A print service that has just started has nothing to stop. The job that waits
    // stays, also if the client still shows the last print. Nobody sees a failure.
    const starting = path.join(tmp, 'service-starting');
    const state = verb => requestJson(socketPath, '/api/v1/print_job/state', 2000, JSON.stringify(verb), 200);
    const sent = accepted();
    queue(12, material);
    const waiting = fs.readFileSync(file, 'utf8');
    const stops = [() => state('abort'), () => state('stop'), () => state('stop')];
    for (const active of [false, true]) {
        if (active) {
            fs.writeFileSync(paused, '');
            stops.push(() => action('abort'), () => action('stop'), () => remove(guid, 204));
        }
        for (const stop of stops) {
            mark(starting);
            const reply = await stop();
            assert.ok(reply === '' || reply.message === 'OK');
            assertAbsent(starting); // each one asked the service
            assert.equal(fs.readFileSync(file, 'utf8'), waiting);
        }
    }
    fs.unlinkSync(paused);
    assert.deepEqual(accepted(), sent);
    // After the start Stop also removes the job that waits, as before.
    assert.deepEqual(await state('stop'), {message: 'OK'});
    assertAbsent(file);
    assert.deepEqual(accepted(), [...sent, 'ABORT']);
}

// PLA is selected for the next load, but nothing was loaded since the ABS.
async function checkUnconfirmedMaterial(socketPath, tmp, store) {
    const file = path.join(tmp, 'tmp', 'deneb-cluster-print-job.json');
    const settings = path.join(tmp, 'config/ultimaker');
    const accepted = () => fs.readFileSync(path.join(tmp, 'accepted-commands'), 'utf8').trim().split('\n').length;
    const pending = () => JSON.parse(fs.readFileSync(file))[0];
    const clear = () => { for (const name of [file, file + '.lock']) fs.rmSync(name, {force: true}); };
    const upload = (name = 'part', status = 201) => requestJson(socketPath, '/cluster-api/v1/print_jobs', 2000,
        '--test\r\nContent-Disposition: form-data; name="file"; filename="' + name + '.gcode"\r\n\r\n' +
        '; material_guid: ' + pla + '\n; nozzle_size: 0.4\nG28\n\r\n--test--\r\n', status, 'POST',
        'multipart/form-data; boundary=test');
    const older = 'ultimaker.option.nozzle_material_guid=' + abs + '\n';
    const selected = fs.readFileSync(settings, 'utf8');
    fs.mkdirSync(path.join(tmp, 'spool'), {recursive: true});
    clear();
    store('config/ultimaker', selected + older);
    const before = accepted();
    await upload();
    assert.equal(accepted(), before, 'a selection must not start a print');
    assert.equal(pending().status, 'wait_user_action');
    const [change, ...others] = pending().configuration_changes_required;
    assert.deepEqual(others, []);
    assert.deepEqual(change, {type_of_change: 'material_change', index: 0, origin_id: '', origin_name: 'Unknown',
        target_id: pla, target_name: 'Generic PLA'});
    assert.equal((await upload('other', 409)).message, 'Another print job is already pending');
    // Cura keeps matching jobs with the selected material. The printer asks.
    await checkMaterial(socketPath, pla, '0.4 mm');
    // Override through the cloud. One answer is enough for later jobs too.
    await requestJson(socketPath, '/cluster-api/v1/print_jobs/' + pending().uuid + '/action', 2000,
        JSON.stringify({action: 'force'}), 200);
    assert.equal(accepted(), before + 1);
    assert.equal(fs.readFileSync(settings, 'utf8'), selected);
    clear();
    await upload();
    assert.equal(accepted(), before + 2);
    assert.equal(pending().configuration_changes_required, undefined);
    clear();
}

async function checkHeader(socketPath, tmp, store) {
    const header = [
        ';START_OF_HEADER', ';FLAVOR:Griffin', ';HEADER_VERSION:0.1', ';TARGET_MACHINE.NAME:Deneb',
        ';GENERATOR.NAME:Cura + A&B', ';GENERATOR.VERSION:5.13', ';GENERATOR.BUILD_DATE:2025-12-01',
        ';EXTRUDER_TRAIN.0.INITIAL_TEMPERATURE:210', ';EXTRUDER_TRAIN.0.MATERIAL.VOLUME_USED:22',
        ';EXTRUDER_TRAIN.0.MATERIAL.GUID:' + pla, ';EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.40',
        ';BUILD_PLATE.INITIAL_TEMPERATURE:60', ';PRINT.TIME:300',
        ';PRINT.SIZE.MIN.X:1', ';PRINT.SIZE.MIN.Y:2', ';PRINT.SIZE.MIN.Z:0',
        ';PRINT.SIZE.MAX.X:35', ';PRINT.SIZE.MAX.Y:40', ';PRINT.SIZE.MAX.Z:100',
        ';END_OF_HEADER', 'G28', ';PRINT.SIZE.MAX.X:999'
    ].join('\r\n');
    const validate = async (file) => {
        const faults = await requestJson(socketPath, '/api/v1/printer/validate_header', 2000,
            new URLSearchParams({file}).toString(), 200, 'POST', 'application/x-www-form-urlencoded');
        for (const fault of faults) {
            assert.ok(fault.message.length);
            assert.equal(typeof fault.data, 'string');
        }
        return faults.map(fault => [fault.fault_code, fault.fault_level]);
    };
    assert.deepEqual(await validate(header), []);
    assert.deepEqual(await validate(header.replace('PRINT.TIME', 'TIME').replaceAll('PRINT.SIZE.', 'PRINT.')), []);
    assert.deepEqual(await validate('G28\n' + header), [['HEADER_NOT_PRESENT', 'ERROR']]);
    for (const [from, to] of [['Griffin', 'Marlin'], ['VERSION:0.1', 'VERSION:1.0'],
        ['PRINT.TIME:300', 'PRINT.TIME:3.5'], ['TEMPERATURE:60', 'TEMPERATURE:-1'],
        ['VOLUME_USED:22', 'VOLUME_USED:'], ['NOZZLE.DIAMETER:0.40', 'NOZZLE.DIAMETER:0'], [pla, 'bad'],
        ['GENERATOR.NAME:', 'OTHER:'], ['MIN.X:1', 'MIN.X:1\n;MINX:0'], [';PRINT.SIZE.MAX.Z', 'G28\n;MAXZ'],
        [';PRINT.SIZE.MAX.Z', ';END_OF_HEADER\n;MAXZ'], [';PRINT.SIZE.MAX.Z', ';LAYER:0\n;MAXZ'],
        ...['', 'nan', 'Inf', '1e500', '20x', '0x12'].map(n => ['MIN.Y:2', 'MIN.Y:' + n])])
        assert.deepEqual(await validate(header.replace(from, to)), [['HEADER_MISSING_ITEM', 'ERROR']], to);
    assert.deepEqual(await validate(header.replace('TRAIN.0', 'TRAIN.1')), [['NOZZLE_AMOUNT_MISMATCH', 'ERROR']]);
    for (const [from, to] of [['MIN.X:1', 'MIN.X:-1'], ['MIN.Y:2', 'MIN.Y:42'], ['MAX.Z:100', 'MAX.Z:205.1']])
        assert.deepEqual(await validate(header.replace(from, to)), [['MACHINE_TOO_SMALL_FOR_GCODE', 'ERROR']], to);

    // Change the loaded profile without restarting the API.
    store('config/ultimaker', 'ultimaker.option.material_guid=' + petg + '\nultimaker.option.nozzle_size=0.6\n');
    assert.deepEqual(await validate(header), [['GUID_MISMATCH', 'WARNING'], ['NOZZLE_MISMATCH', 'WARNING']]);
    assert.deepEqual(await validate(header.replace(pla, petg).replace('0.40', '0.6')), []);
    store('config/ultimaker', 'ultimaker.option.material_guid=unknown\n');
    assert.deepEqual(await validate(header), [['MATERIAL_NOT_LOADED', 'WARNING']]);
    // Selected for the next load, but ABS can still be in the nozzle.
    store('config/ultimaker', 'ultimaker.option.material_guid=' + pla +
        '\nultimaker.option.nozzle_material_guid=' + abs + '\n');
    assert.deepEqual(await validate(header), [['MATERIAL_NOT_LOADED', 'WARNING']]);
    // No selection yet means Generic PLA. Settings that cannot be read do not.
    store('config/ultimaker', '');
    assert.deepEqual(await validate(header), []);
    store('fail-show', '');
    assert.deepEqual(await validate(header), [['MATERIAL_NOT_LOADED', 'WARNING']]);
    fs.unlinkSync(path.join(tmp, 'fail-show'));
}

function getPrinter(socketPath, timeout = 2000) {
    return getJson(socketPath, '/cluster-api/v1/printers', timeout).then((records) => {
        assert.equal(records.length, 1);
        return records[0];
    });
}

const extruders = '/api/v1/printer/heads/0/extruders';
const activeMaterial = extruders + '/0/active_material';

async function checkMaterial(socketPath, expected, nozzle) {
    const material = {GUID: expected, guid: expected, length_remaining: -1};
    const root = await getJson(socketPath, '/api/v1/printer');
    const list = await getJson(socketPath, extruders);
    const single = await getJson(socketPath, extruders + '/0');
    for (const extruder of [root.heads[0].extruders[0], list[0], single]) {
        assert.deepEqual(extruder.active_material, material);
        assert.equal(extruder.hotend.id, nozzle);
    }
    assert.deepEqual(await getJson(socketPath, activeMaterial), material);
    assert.equal((await getJson(socketPath, extruders + '/0/hotend')).id, nozzle);
    assert.equal(root.heads[0].extruders[0].hotend.statistics.last_material_guid, '');
}

// UltiMaker's network object, from the kernel's interfaces and the saved
// Wi-Fi switch.
async function checkNetwork(socketPath, tmp, store) {
    const route = '/api/v1/printer/network';
    const UP = 0x1, RUNNING = 0x40, NO_CARRIER = UP, LINKED = UP | RUNNING;
    const interfaces = (...list) => store('interfaces', [['lo', LINKED, '127.0.0.1'], ...list]
        .map(([name, flags, address = '-']) => name + ' ' + flags.toString(16) + ' ' + address + '\n').join(''));
    const flag = async (name, check) => {
        store(name, '');
        await check();
        fs.rmSync(path.join(tmp, name), {force: true});
    };
    const network = () => getJson(socketPath, route);
    const unavailable = async () => assert.deepEqual(
        await requestJson(socketPath, route, 2000, null, 503), {message: 'Network state unavailable'});
    const station = path.join(tmp, 'net/phy0-sta0');

    // netifd names the station. The radio behind it makes it Wi-Fi.
    fs.mkdirSync(path.join(station, 'phy80211'), {recursive: true});
    for (const name of ['lo', 'usb0'])
        fs.mkdirSync(path.join(tmp, 'net', name));
    const wired = ['eth0', LINKED, '192.0.2.5'], wireless = ['phy0-sta0', LINKED, '198.51.100.7'];
    const other = ['usb0', LINKED, '203.0.113.9'];
    const on = true, off = false, yes = true, no = false;
    for (const [list, wifiSwitch, ethernet, ethernetOn, wifi, mode] of [
        [[['eth0', LINKED], wired], off, yes, on, no, 'CABLE'],
        [[['eth0', LINKED], ['phy0-sta0', LINKED], wired, wireless], on, yes, on, yes, 'AUTO'],
        [[['eth0', NO_CARRIER], wireless], on, no, on, yes, 'AUTO'],
        // Without a cable or an access point a fixed address does not connect.
        [[['eth0', NO_CARRIER, '192.0.2.5'], ['phy0-sta0', NO_CARRIER, '198.51.100.7']],
            on, no, on, no, 'AUTO'],
        // The link is up, but DHCP has not answered.
        [[['eth0', LINKED], ['phy0-sta0', LINKED]], on, no, on, no, 'AUTO'],
        [[['eth0', 0], wireless], on, no, off, yes, 'WIRELESS'],
        [[['eth0', 0], other], off, no, off, no, 'OFFLINE'],
        // Saved as on, but its station was never set up.
        [[['eth0', LINKED], wired], on, yes, on, no, 'AUTO'],
        // Switched off, but the station is still there.
        [[wired, wireless], off, yes, on, yes, 'CABLE'],
        // An extra address on a labelled interface counts for its device.
        [[['eth0', LINKED], ['eth0:1', LINKED, '192.0.2.6']], off, yes, on, no, 'CABLE']
    ]) {
        interfaces(...list);
        store('committed-mode', wifiSwitch ? 'sae' : 'removed');
        assert.deepEqual(await network(), {
            ethernet: {connected: ethernet, enabled: ethernetOn},
            wifi: {connected: wifi, enabled: wifiSwitch, mode, ssid: ''}
        }, JSON.stringify([list, wifiSwitch]));
    }

    // As on the touchscreen, Wi-Fi is on only with a saved name and both
    // the radio and the station switched on.
    store('committed-mode', 'sae');
    assert.equal((await network()).wifi.enabled, true);
    for (const name of ['no-ssid', 'radio-off', 'station-off'])
        await flag(name, async () => assert.equal((await network()).wifi.enabled, false, name));

    // An unreadable state is an error, never "not connected": no settings, no
    // interface list, a radio that cannot be checked, or a station or all of
    // sysfs hidden.
    interfaces(wired, wireless);
    await flag('wireless-failed', unavailable);
    await flag('fail-interfaces', unavailable);
    fs.rmdirSync(path.join(station, 'phy80211'));
    assert.equal((await network()).wifi.connected, false);
    fs.symlinkSync('phy80211', path.join(station, 'phy80211'));
    await unavailable();
    fs.rmSync(station, {recursive: true});
    await unavailable();
    fs.rmSync(path.join(tmp, 'net'), {recursive: true});
    await unavailable();
    for (const name of ['interfaces', 'committed-mode'])
        fs.unlinkSync(path.join(tmp, name));
}

async function main() {
    const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'c80-'));
    const store = (name, value) => fs.writeFileSync(path.join(tmp, name), value);
    for (const name of ['bin', 'config', 'delta', 'override'])
        fs.mkdirSync(path.join(tmp, name));
    store('bin/uci', `#!/bin/sh
# uci -q -P DELTA set OPTION=VALUE, then uci -q -p DELTA commit PACKAGE
case "$4" in
set) echo "$5" >> "$3/\${5%%.*}"; exit ;;
commit)
    while IFS='=' read -r key value; do
        grep -v "^$key=" "config/$5" > config/next
        [ -z "$value" ] || echo "$key=$value" >> config/next
        mv config/next "config/$5"
    done < "$3/$5"
    exit ;;
esac
if [ "$2" = show ]; then
    [ ! -f fail-show ] || exit 1
    echo "$3=section"
    exec sed -n "s/^\\($3\\.[a-z_]*\\)=\\(.*\\)/\\1='\\2'/p" "config/\${3%%.*}"
fi
option=\${3:-$2}
printf '%s\\n' "$option" >> uci-calls
if [ -f fail-always ] && IFS= read -r failing < fail-always && [ "$option" = "$failing" ]; then
    if [ -f fail-slow ]; then
        rm fail-slow
        sleep 5.1
    fi
    printf 'uci: I/O error\\n' >&2
    exit 1
fi
if [ -f fail-once ]; then
    IFS=' ' read -r failing mode < fail-once
    if [ "$option" = "$failing" ]; then
        rm fail-once
        case "$mode" in
            no-output) exit 0 ;;
            signal) kill -TERM "$$" ;;
            io) [ "$1" = -q ] || printf 'uci: I/O error\\n' >&2 ;;
        esac
        exit 1
    fi
fi
package=\${option%%.*}
base="config/$package"
[ ! -f "override/$package" ] || base="override/$package"
if [ -r "$base" ]; then
    for file in "delta/$package" "$base"; do
        [ -r "$file" ] || continue
        while IFS='=' read -r key value; do
            if [ "$key" = "$option" ]; then
                printf '%s\\n' "$value"
                if [ "$key" = ultimaker.option.material_guid ] && [ -f multiline-material ]; then
                    echo extra
                fi
                exit 0
            fi
        done < "$file"
    done
fi
[ "$1" = -q ] || printf 'uci: Entry not found\\n' >&2
exit 1
`);
    fs.chmodSync(path.join(tmp, 'bin/uci'), 0o755);
    store('uci-calls', '');
    const calls = () => fs.readFileSync(path.join(tmp, 'uci-calls'), 'utf8').trim().split('\n').filter(Boolean);
    const firmware = 'ultimaker.version.nr=1.0\nultimaker.version.latest=1.1\n';
    const config = 'ultimaker.option.printer_name=Original Name\n' +
        'ultimaker.option.host_guid=' + guid + '\n' +
        'ultimaker.option.material_guid=' + pla + '\n' +
        'ultimaker.option.nozzle_size=0.4\n' + firmware;
    store('config/ultimaker', config);
    store('config/deneb', 'deneb.system.guid=' + fallbackGuid + '\n');
    // The paused-job check also sends a REST Resume, which needs Web setup.
    store('web-auth.conf', 'setup_complete=1\nauth_disabled=1\n');
    const socketPath = socketAddress(tmp, 'api.sock');
    const api = spawn(apiBinary, [], {
        cwd: tmp,
        env: {...process.env, PATH: path.join(tmp, 'bin') + ':' + process.env.PATH},
        stdio: ['ignore', 'ignore', 'pipe']
    });
    let stderr = '';
    api.stderr.setEncoding('utf8').on('data', (chunk) => { stderr += chunk; });
    const stopped = new Promise((resolve) => {
        api.once('close', resolve);
        api.on('error', (error) => { stderr += error.message + '\n'; });
    });
    try {
        for (let i = 0; i < 80 && api.exitCode === null && !fs.existsSync(socketPath); i++)
            await delay(25);
        assert.ok(fs.existsSync(socketPath), stderr);
        await checkHeader(socketPath, tmp, store);
        store('config/ultimaker', config);
        store('fail-once', 'ultimaker.option.host_guid io\n');
        const cold = await getPrinter(socketPath);
        assert.equal(cold.uuid, defaultGuid, 'cold failure used the alternate GUID');
        assert.equal(cold.friendly_name, 'Original Name');
        store('fail-once', 'ultimaker.option.material_guid io\n');
        assert.deepEqual(await getJson(socketPath, activeMaterial), {GUID: '', guid: '', length_remaining: -1});
        store('config/ultimaker', config + '# restored\n');
        store('uci-calls', '');
        const first = await getPrinter(socketPath);
        assert.equal(first.friendly_name, 'Original Name');
        assert.equal(first.uuid, guid);
        assert.equal(first.configuration[0].print_core_id, '0.4 mm');
        assert.equal(first.configuration[0].material.guid, pla);
        assert.equal(first.firmware_update_status, 'update_available');
        assert.equal(calls().length, 6);

        await checkMaterial(socketPath, pla, '0.4 mm');
        for (let i = 0; i < 3; i++)
            assert.deepEqual(await getPrinter(socketPath), first);
        assert.equal(calls().length, 6, 'unchanged status reran UCI commands');

        for (const mode of ['io', 'no-output', 'signal']) {
            const before = calls().length;
            store('fail-once', 'ultimaker.option.host_guid ' + mode + '\n');
            // Change the file stamp without changing the effective options.
            store('config/ultimaker', config + '# ' + mode + '\n');
            assert.deepEqual(await getPrinter(socketPath), first,
                'transient UCI failure replaced a published snapshot');
            assert.ok(calls().length > before, 'test must trigger a full refresh');
            const failed = calls().length;
            assert.deepEqual(await getPrinter(socketPath), first);
            assert.ok(calls().length > failed, 'refresh must retry before cache expiry');
        }

        store('fail-always', 'ultimaker.option.host_guid\n');
        store('config/ultimaker', config + '# repeated failure\n');
        const beforePersistent = calls().length;
        assert.deepEqual(await getPrinter(socketPath), first);
        assert.equal(calls().length, beforePersistent + 6);
        // A refresh taking longer than the interval must still get a cooldown.
        store('fail-slow', '');
        assert.deepEqual(await getPrinter(socketPath, 8000), first);
        assert.equal(calls().length, beforePersistent + 12, 'one retry must be immediate');
        for (let i = 0; i < 3; i++)
            assert.deepEqual(await getPrinter(socketPath), first);
        assert.equal(calls().length, beforePersistent + 12, 'persistent failure reran UCI on every poll');
        await delay(5100);
        assert.deepEqual(await getPrinter(socketPath), first);
        assert.equal(calls().length, beforePersistent + 18, 'failed refresh was never retried');
        fs.unlinkSync(path.join(tmp, 'fail-always'));

        // The new delta must trigger an immediate refresh despite the recent failure.
        store('delta/ultimaker', 'ultimaker.option.printer_name=Staged Name\n');
        assert.equal((await getPrinter(socketPath)).friendly_name, 'Staged Name');
        fs.unlinkSync(path.join(tmp, 'delta/ultimaker'));
        store('config/replacement', 'ultimaker.option.material_guid=' + petg + '\n' +
              'ultimaker.option.nozzle_size=0.6\n' + firmware);
        fs.renameSync(path.join(tmp, 'config/replacement'), path.join(tmp, 'config/ultimaker'));
        // The standalone resource must see a replacement before Cura polls the cluster.
        assert.equal((await getJson(socketPath, activeMaterial)).GUID, petg);
        const afterReplacement = calls().length;
        await checkMaterial(socketPath, petg, '0.6 mm');
        const replaced = await getPrinter(socketPath);
        assert.equal(calls().length, afterReplacement, 'printer and cluster must share one refresh');
        assert.equal(replaced.friendly_name, replaced.unique_name);
        assert.equal(replaced.uuid, fallbackGuid);
        assert.equal(replaced.configuration[0].print_core_id, '0.6 mm');
        assert.equal(replaced.configuration[0].material.guid, petg);
        assert.equal(replaced.configuration[0].material.material, 'PETG');

        store('override/ultimaker', 'ultimaker.version.latest=1.0\n');
        store('delta/ultimaker', 'ultimaker.option.printer_name=Delta on Override\n');
        const overridden = await getPrinter(socketPath);
        assert.equal(overridden.latest_available_firmware, '1.0');
        assert.notEqual(overridden.firmware_version, '1.0');
        assert.equal(overridden.firmware_update_status, 'update_available');
        assert.equal(overridden.configuration[0].print_core_id, '0.4 mm');
        assert.equal(overridden.configuration[0].material.guid, pla);
        assert.equal(overridden.friendly_name, 'Delta on Override');
        assert.equal(overridden.uuid, fallbackGuid);
        await checkMaterial(socketPath, pla, '0.4 mm');

        const imported = 'AABBCCDD-0123-4567-89AB-0123456789AB';
        store('delta/ultimaker', 'ultimaker.option.material_guid=' + imported + '\n');
        await checkMaterial(socketPath, imported, '0.4 mm');
        store('fail-once', 'ultimaker.option.material_guid io\n');
        store('delta/ultimaker', 'ultimaker.option.material_guid=' + petg + '\n');
        assert.equal((await getJson(socketPath, activeMaterial)).guid, imported, 'preserve last good profile');
        assert.equal((await getJson(socketPath, activeMaterial)).guid, petg, 'retry a failed refresh');
        for (const invalid of [pla + 'x', 'bad","extra":true,"guid":"bad']) {
            store('delta/ultimaker', 'ultimaker.option.material_guid=' + invalid + '\n');
            await checkMaterial(socketPath, '', '0.4 mm');
            assert.equal((await getPrinter(socketPath)).configuration[0].material.guid, undefined);
        }
        store('multiline-material', '');
        store('delta/ultimaker', 'ultimaker.option.material_guid=' + pla + '\n');
        await checkMaterial(socketPath, '', '0.4 mm');
        fs.unlinkSync(path.join(tmp, 'multiline-material'));

        // Verify narrow GUID cache (used by active print_jobs and /api/v1/system/guid)
        // never caches transient UCI failures, preserves last good GUID on warm failure,
        // and still caches successful or confirmed-missing lookups.
        fs.unlinkSync(path.join(tmp, 'override/ultimaker'));
        fs.unlinkSync(path.join(tmp, 'delta/ultimaker'));
        store('config/ultimaker', config);
        store('uci-calls', '');
        store('fail-once', 'ultimaker.option.host_guid io\n');
        assert.equal(await getJson(socketPath, '/api/v1/system/guid'), defaultGuid,
            'cold GUID UCI error must not fall through to alternate GUID');
        const afterColdGuidFail = calls().length;
        assert.equal(await getJson(socketPath, '/api/v1/system/guid'), guid,
            'cold GUID UCI failure must retry immediately without caching default');
        const afterGuidWarm = calls().length;
        assert.ok(afterGuidWarm > afterColdGuidFail);
        for (let i = 0; i < 3; i++)
            assert.equal(await getJson(socketPath, '/api/v1/system/guid'), guid);
        assert.equal(calls().length, afterGuidWarm, 'unchanged GUID reran UCI');

        for (const mode of ['io', 'no-output', 'signal']) {
            store('fail-once', 'ultimaker.option.host_guid ' + mode + '\n');
            store('config/ultimaker', config + '# guid-' + mode + '\n');
            assert.equal(await getJson(socketPath, '/api/v1/system/guid'), guid,
                'warm GUID transient failure must preserve last valid GUID');
            const afterTransient = calls().length;
            assert.equal(await getJson(socketPath, '/api/v1/system/guid'), guid);
            assert.ok(calls().length > afterTransient,
                'warm GUID transient failure must retry on next request');
        }

        // Confirmed missing host_guid falls back to deneb.system.guid and caches.
        store('config/ultimaker', firmware);
        assert.equal(await getJson(socketPath, '/api/v1/system/guid'), fallbackGuid);
        const afterFallbackGuid = calls().length;
        for (let i = 0; i < 3; i++)
            assert.equal(await getJson(socketPath, '/api/v1/system/guid'), fallbackGuid);
        assert.equal(calls().length, afterFallbackGuid, 'confirmed fallback GUID reran UCI');

        // Verify system language cache has the same transient-failure protection.
        store('config/deneb', 'deneb.system.guid=' + fallbackGuid + '\ndeneb.system.language=de\n');
        store('uci-calls', '');
        store('fail-once', 'deneb.system.language io\n');
        assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'en');
        const afterColdLangFail = calls().length;
        assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'de',
            'cold language UCI failure must retry immediately without caching default');
        const afterLangWarm = calls().length;
        assert.ok(afterLangWarm > afterColdLangFail);
        for (let i = 0; i < 3; i++)
            assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'de');
        assert.equal(calls().length, afterLangWarm, 'unchanged language reran UCI');

        store('fail-once', 'deneb.system.language io\n');
        store('config/deneb', 'deneb.system.guid=' + fallbackGuid + '\ndeneb.system.language=de\n# touch\n');
        assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'de',
            'warm language transient failure must preserve last valid language');
        const afterLangTransient = calls().length;
        assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'de');
        assert.ok(calls().length > afterLangTransient,
            'warm language transient failure must retry on next request');

        // Confirmed missing language caches default "en".
        store('config/deneb', 'deneb.system.guid=' + fallbackGuid + '\n');
        assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'en');
        const afterMissingLang = calls().length;
        for (let i = 0; i < 3; i++)
            assert.equal((await getJson(socketPath, '/api/v1/deneb/config')).language, 'en');
        assert.equal(calls().length, afterMissingLang, 'confirmed missing language reran UCI');
        await checkNetwork(socketPath, tmp, store);
        await checkPendingActions(socketPath, tmp);
        store('config/ultimaker', config);
        await checkUnconfirmedMaterial(socketPath, tmp, store);
    } finally {
        if (api.exitCode === null && api.signalCode === null) api.kill('SIGTERM');
        const force = setTimeout(() => api.kill('SIGKILL'), 1000);
        await stopped;
        clearTimeout(force);
        fs.rmSync(tmp, {recursive: true, force: true});
    }
    assert.match(stderr, /deneb-api: stop print command failed/);
    assert.match(stderr, /deneb-api: stop print command unconfirmed/);
    // Cura does not show why the printer refused an upload.
    assert.match(stderr, /deneb-api: upload answered with HTTP 409: .*Another print job is already pending/);
}

main().catch((error) => {
    console.error(error);
    process.exitCode = 1;
});
