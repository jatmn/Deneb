/**
 * SPDX-License-Identifier: MPL-2.0
 * Deneb Web UI - DOM helpers and page rendering
 */

var Deneb = Deneb || {};

Deneb.ui = {
    lastStatus: null,

    showPage: function(name) {
        var content = document.getElementById('content');
        var navBtns = document.querySelectorAll('nav a');
        var html;

        /* Update nav */
        for (var i = 0; i < navBtns.length; i++) {
            if (navBtns[i].getAttribute('data-page') === name) navBtns[i].setAttribute('aria-current', 'page');
            else navBtns[i].removeAttribute('aria-current');
        }

        /* Render page */
        switch (name) {
        case 'status':
            html = this.pages.status();
            break;
        case 'jobs':
            html = this.pages.jobs();
            break;
        case 'control':
            html = this.pages.control();
            break;
        case 'settings':
            html = this.pages.settings();
            break;
        case 'about':
            html = this.pages.about();
            break;
        case 'setup':
            html = this.pages.setup();
            break;
        case 'login':
            html = this.pages.login();
            break;
        default:
            return;
        }
        this.setTrustedStaticHtml(content, html);
        this.currentPage = name;
        window.scrollTo(0, 0);
        Deneb.i18n.apply();
        if (this.lastStatus) this.updateStatus(this.lastStatus);
        else if (name === 'control') this.updateMotionState();
    },

    /* Parse compile-time page templates. Untrusted data must not reach this. */
    setTrustedStaticHtml: function(el, html) {
        el.textContent = '';
        if (!html) return;
        var parsed = new DOMParser().parseFromString(html, 'text/html');
        var nodes = parsed.body.childNodes;
        var copy = [];
        for (var i = 0; i < nodes.length; i++) {
            copy.push(nodes[i]);
        }
        for (var j = 0; j < copy.length; j++) {
            el.appendChild(document.importNode(copy[j], true));
        }
    },

    createJobsEmpty: function(i18nKey, fallback) {
        var empty = document.createElement('div');
        empty.className = 'jobs-empty';
        empty.setAttribute('data-i18n', i18nKey);
        empty.textContent = Deneb.i18n.t(i18nKey, fallback);
        return empty;
    },

    jobStatusClass: function(state) {
        var token = String(state || '').toLowerCase();
        if (token === 'printing' || token === 'paused' ||
            token === 'completed' || token === 'error' || token === 'interrupted') {
            return token;
        }
        return '';
    },

    /* The saved result of a finished job, in the browser language. An
     * unknown result is shown as saved rather than hidden. */
    historyResult: function(state) {
        var labels = {completed: 'Completed', stopped: 'Stopped', error: 'Error', interrupted: 'Interrupted'};
        var token = String(state || '').toLowerCase();
        if (!Object.prototype.hasOwnProperty.call(labels, token)) return String(state || '');
        return Deneb.i18n.t('web.jobs.result.' + token, labels[token]);
    },

    /* Local date and time of a saved UTC "finished_at", or '' when absent.
     * A year before 2025 means the printer clock was not set: show nothing
     * rather than a wrong date. */
    historyTime: function(text) {
        if (typeof text !== 'string' || !/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/.test(text)) return '';
        var when = new Date(text);
        if (isNaN(when.getTime()) || when.getUTCFullYear() < 2025) return '';
        var style = {dateStyle: 'short', timeStyle: 'short'};
        try {
            return when.toLocaleString(Deneb.i18n.lang, style);
        } catch (err) {
            return when.toLocaleString(undefined, style);
        }
    },

    createJobsItem: function(name, metaText, statusText, statusClass, width) {
        var item = document.createElement('div');
        item.className = 'jobs-item';

        var main = document.createElement('div');
        main.className = 'jobs-item-main';

        var nameEl = document.createElement('div');
        nameEl.className = 'jobs-item-name';
        nameEl.textContent = name || 'Unknown';

        var meta = document.createElement('div');
        meta.className = 'jobs-item-meta';
        meta.textContent = metaText == null ? '' : String(metaText);

        main.appendChild(nameEl);
        main.appendChild(meta);

        var status = document.createElement('div');
        var extra = this.jobStatusClass(statusClass);
        status.className = extra ? 'jobs-item-status ' + extra : 'jobs-item-status';
        status.textContent = statusText == null ? '' : String(statusText);

        item.appendChild(main);
        item.appendChild(status);
        if (width !== undefined) {
            var bar = document.createElement('div');
            bar.className = 'jobs-progress-bar';
            var fill = document.createElement('div');
            fill.className = 'jobs-progress-fill';
            fill.style.width = width;
            bar.appendChild(fill);
            main.appendChild(bar);
            item.readouts = {name: nameEl, meta: meta, badge: status, fill: fill};
        }
        return item;
    },

    updateStatus: function(data) {
        this.lastStatus = data || {};
        var status = this.statusFromData(data);
        var help = document.getElementById('connection-help');
        if (help) {
            help.hidden = !data.serviceUnavailable;
            // Never leave stale print controls or an idle claim on screen.
            document.getElementById('content').hidden = !help.hidden &&
                (this.currentPage === 'control' || this.currentPage === 'jobs' || this.currentPage === 'status');
        }
        var dot = document.getElementById('status-dot');
        var cls = 'status-dot ' + status;
        if (dot.className !== cls) dot.className = cls;
        var key = status === 'heating' ? 'status.heating' : 'web.status.' + status;
        this.readout('status-text', Deneb.i18n.t(key, status));

        if (this.currentPage === 'status') this.updateStatusPage(this.lastStatus);
        else if (this.currentPage === 'control') this.updateMotionState();
        else if (this.currentPage === 'jobs') this.updateJobsPage();
        else if (this.currentPage === 'settings' && Deneb.updateRestart) Deneb.updateRestart();
    },

    /* Avoid replacing unchanged text nodes on each live event. */
    readout: function(id, value) {
        var el = document.getElementById(id);
        if (el && el.textContent !== value) el.textContent = value;
    },

    updateStatusPage: function(data) {
        var head = data.heads && data.heads[0];
        var extruder = head && head.extruders && head.extruders[0];
        this.temperatureReadout(data, 'nozzle', extruder && extruder.hotend);
        this.temperatureReadout(data, 'bed', data.bed);
        this.readout('pos-x', this.formatNumber(this.position(data, 'x'), 1));
        this.readout('pos-y', this.formatNumber(this.position(data, 'y'), 1));
        this.readout('pos-z', this.formatNumber(this.position(data, 'z'), 1));

        var progress = this.printProgress(data);
        var fill = document.getElementById('progress-fill');
        var width = progress + '%';
        if (fill.style.width !== width) fill.style.width = width;
        this.readout('progress-text', progress.toFixed(0) + '%');
        this.readout('filename', data.name || data.filename || Deneb.i18n.t('web.status.no_print', 'No print active'));
        var tl = data.time_left;
        if (tl === undefined || tl === null) tl = data.time_total || 0;
        this.readout('time-left', (tl > 0 ? this.formatTime(tl) : '--:--') + ' ' + Deneb.i18n.t('web.jobs.left', 'left'));
        var abort = document.getElementById('abort-print-btn');
        var disabled = !(data.is_printing || data.is_paused ||
            (data.status === 'heating' && data.native_stop_allowed));
        if (abort && abort.disabled !== disabled) abort.disabled = disabled;
    },

    showConflict: function(pending, job, id) {
        var changes = job.configuration_changes_required;
        if (!Array.isArray(changes) || !changes.length || job.status !== 'wait_user_action' ||
                !/^[0-9a-f]{64}$/.test(id) || window.location.protocol !== 'https:') return;
        var t = function(key) { return Deneb.i18n.t('web.jobs.' + key); };
        var summary = [job.name, t('comparison')];
        changes.forEach(function(change) {
            var label = change.type_of_change === 'material_change' ?
                t('material') : Deneb.i18n.t('web.status.nozzle');
            summary.push(label + '   ' + (change.origin_name || '—') + ' → ' + (change.target_name || '—'));
        });
        var detail = document.createElement('p');
        detail.className = 'job-changes';
        detail.textContent = summary.slice(1).join('\n');
        pending.appendChild(detail);
        var actions = document.createElement('div');
        actions.className = 'control-group';
        var message = document.createElement('p');
        message.setAttribute('role', 'status');
        var sent = false;
        function button(start) {
            var control = document.createElement('button');
            control.textContent = start ? t('continue') : Deneb.i18n.t('web.control.cancel');
            if (start) control.className = 'btn-warn';
            control.onclick = function() {
                if (sent || !Deneb.network.canPrint() || pending !== document.getElementById('jobs-pending') ||
                        pending.updateChoice !== update) return;
                var question = start ? t('continue') + '? ' + Deneb.i18n.t('web.upload.confirm') :
                    Deneb.i18n.t('web.control.confirm_abort');
                if (!confirm(summary.join('\n') + '\n\n' + question)) return;
                sent = true;
                update();
                message.textContent = Deneb.i18n.t('web.files.busy');
                return Deneb.api.put('/deneb/admin/conflict', id + (start ? '\ncontinue' : '\ncancel'))
                    .then(function(reply) {
                        if (!reply || reply.accepted !== true) throw new Error();
                        message.textContent = t('decided');
                        if (pending === document.getElementById('jobs-pending')) Deneb.loadJobs();
                    }).catch(function(error) {
                        message.textContent = error.rejected ? t('refresh_needed') : Deneb.i18n.t('web.files.check');
                    });
            };
            actions.appendChild(control);
            return control;
        }
        var cancel = button(false);
        var proceed = button(true);
        function update() {
            cancel.disabled = proceed.disabled = sent || !Deneb.network.canPrint();
        }
        pending.updateChoice = update;
        pending.appendChild(actions);
        pending.appendChild(message);
    },

    showFileRefusal: function() {
        var box = document.getElementById('jobs-refusal');
        if (!box) return;
        var id = Deneb.displayedRefusal();
        var detail = id && this.lastStatus.diagnostics.error_detail;
        var button = box.firstChild;
        // Replace the action when its identity changes. Keep keyboard
        // focus on an unchanged offer across ordinary telemetry updates.
        if (button && (button.refusal !== id || button.detail !== detail)) {
            box.textContent = '';
            button = null;
        }
        var ack = Deneb.fileAck;
        var matching = id && ack && ack.id === id;
        this.readout('jobs-refusal-result', matching ? Deneb.i18n.t(ack.result) : '');
        if (!id) return;
        if (!button) {
            button = document.createElement('button');
            button.type = 'button';
            button.refusal = id;
            button.detail = detail;
            button.setAttribute('aria-describedby', 'jobs-fault-detail jobs-refusal-result');
            button.onclick = function() { return Deneb.ackFileRefusal(button); };
            box.appendChild(button);
        }
        var label = Deneb.i18n.t('web.jobs.ack_file');
        if (button.textContent !== label) button.textContent = label;
        button.disabled = !!(ack && ack.pending) ||
            !!(matching && (!ack.fresh || ack.result === 'web.jobs.ack_sent'));
    },

    updateJobsPage: function(data) {
        // A newer print transition or decision has already requested a fresh list.
        if (data && Deneb.refreshJobs) return;
        var fault = document.getElementById('jobs-fault');
        if (fault) {
            var liveError = Deneb.jobPhase(this.lastStatus) === 'error';
            var details = liveError && this.lastStatus.diagnostics;
            fault.hidden = !liveError;
            this.readout('jobs-fault-detail', details && typeof details.error_detail === 'string' ?
                details.error_detail : '');
            this.showFileRefusal();
        }
        var hasJobsData = !!data;
        data = data || {};
        var status = this.lastStatus || {};
        var current = data.current;
        if (!current && (status.is_printing || status.is_paused)) {
            current = {
                name: status.name || status.filename,
                state: status.has_error ? 'error' : (status.is_paused ? 'paused' : 'printing'),
                progress: this.printProgress(status),
                time_total: status.time_total || 0,
                time_elapsed: status.time_total > 0 ? status.time_total - (status.time_left || 0) : 0,
                time_left: status.time_left || 0
            };
        }

        var container = document.getElementById('jobs-current');
        if (container && current) {
            var elapsed = this.formatTime(current.time_elapsed || 0);
            var total = current.time_total > 0 ? this.formatTime(current.time_total) : '--:--';
            var left = current.time_left > 0 ? this.formatTime(current.time_left) : '--:--';
            var meta = elapsed + ' / ' + total + ' · ' + Deneb.i18n.t('web.jobs.left', 'left') + ': ' + left;
            var name = current.name || 'Unknown';
            var state = current.state || '';
            var width = this.asNumber(current.progress, 0).toFixed(0) + '%';
            var fields = container.firstChild && container.firstChild.readouts;
            if (!fields) {
                container.textContent = '';
                container.appendChild(this.createJobsItem(name, meta, state, state, width));
            } else {
                if (fields.name.textContent !== name) fields.name.textContent = name;
                if (fields.meta.textContent !== meta) fields.meta.textContent = meta;
                if (fields.badge.textContent !== state) {
                    fields.badge.textContent = state;
                    var extra = this.jobStatusClass(state);
                    fields.badge.className = extra ? 'jobs-item-status ' + extra : 'jobs-item-status';
                }
                if (fields.fill.style.width !== width) fields.fill.style.width = width;
            }
        } else if (container && (!container.firstChild || container.firstChild.className !== 'jobs-empty')) {
            container.textContent = '';
            container.appendChild(this.createJobsEmpty('web.jobs.no_current', 'No active print job'));
        }

        var pending = document.getElementById('jobs-pending');
        if (pending && hasJobsData) {
            var jobs = data.pending || [];
            pending.textContent = '';
            pending.updateChoice = null;
            if (data.readFailed) {
                pending.appendChild(this.createJobsEmpty('web.jobs.refresh_needed', 'Refresh Jobs'));
            } else if (jobs.length > 0) {
                for (var i = 0; i < jobs.length; i++) {
                    var job = jobs[i];
                    pending.appendChild(this.createJobsItem(
                        job.name || 'Unknown',
                        job.source || '',
                        'pending',
                        ''
                    ));
                }
                if (jobs.length === 1 && data.conflict_id)
                    this.showConflict(pending, jobs[0], data.conflict_id);
            } else {
                pending.appendChild(this.createJobsEmpty('web.jobs.no_pending', 'No pending jobs'));
            }
        }
        if (pending && pending.updateChoice) pending.updateChoice();

        var history = document.getElementById('jobs-history');
        if (history && hasJobsData) {
            var hist = data.history || [];
            history.textContent = '';
            if (data.history_blocked) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_blocked',
                    'History could not be saved. Check the microSD card for leftover history files.'));
            }
            if (data.history_unavailable) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_unavailable',
                    'Print history is unavailable. Check the microSD card.'));
            }
            if (data.history_unconfirmed) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_unconfirmed',
                    'Some history saves could not be confirmed. Check the microSD card.'));
            }
            if (data.history_pending) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_pending',
                    'Some completed jobs are waiting to be saved.'));
            }
            if (data.history_overflow_dropped) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_dropped',
                    'The history queue filled up. Some completed jobs could not be saved.'));
            }
            if (data.history_approval_dropped) {
                history.appendChild(this.createJobsEmpty('web.jobs.history_approval_dropped',
                    'Some jobs were omitted from history because Deneb could not verify the original microSD card.'));
            }
            if (hist.length > 0) {
                for (var i = hist.length - 1; i >= 0; i--) {
                    var job = hist[i];
                    var elapsed = this.formatTime(job.time_elapsed || 0);
                    var total = job.time_total > 0 ? this.formatTime(job.time_total) : '--:--';
                    var progress = this.asNumber(job.progress, 0).toFixed(0) + '%';
                    var finished = this.historyTime(job.finished_at);
                    history.appendChild(this.createJobsItem(
                        job.name || 'Unknown',
                        (finished ? finished + ' \u00b7 ' : '') +
                            elapsed + ' / ' + total + ' \u00b7 ' + progress + ' \u00b7 ' + (job.source || ''),
                        this.historyResult(job.state),
                        job.state || ''
                    ));
                }
            } else if (!history.firstChild) {
                history.appendChild(this.createJobsEmpty('web.jobs.no_history', 'No print history yet'));
            }
        }
    },

    updateMotionState: function() {
        var data = this.lastStatus || {};
        if (this.lastStatus) {
            this.readout('motion-pos-x', this.formatNumber(this.position(data, 'x'), 1));
            this.readout('motion-pos-y', this.formatNumber(this.position(data, 'y'), 1));
            this.readout('motion-pos-z', this.formatNumber(this.position(data, 'z'), 1));
        }
        var disabled = !this.motionAllowed(data);
        var buttons = document.querySelectorAll('[data-motion-btn]');
        for (var i = 0; i < buttons.length; i++) {
            if (buttons[i].disabled !== disabled) buttons[i].disabled = disabled;
        }

        this.readout('motion-note', !disabled ?
            Deneb.i18n.t('web.control.motion_ready', 'Motion controls are ready.') :
            Deneb.i18n.t('web.control.motion_unavailable', 'Motion unavailable while disconnected, printing, paused, or in error.'));
        document.getElementById('motion-note').classList.toggle('is-disabled', disabled);

        var stepInput = document.getElementById('motion-step-input');
        if (stepInput && document.activeElement !== stepInput && stepInput.value !== String(Deneb.motion.currentStep())) {
            stepInput.value = String(Deneb.motion.currentStep());
        }

        var presetButtons = document.querySelectorAll('[data-motion-step]');
        for (var j = 0; j < presetButtons.length; j++) {
            var preset = parseInt(presetButtons[j].getAttribute('data-motion-step'), 10);
            presetButtons[j].classList.toggle('is-active', preset === Deneb.motion.currentStep());
        }
    },


    motionAllowed: function(data) {
        if (!data) return false;

        var status = this.statusFromData(data);
        if (status === 'offline' || status === 'printing' || status === 'paused' ||
                status === 'heating' || status === 'error') {
            return false;
        }
        /* The backend owns manual admission, including queued manual work. */
        if (data.manual_action_allowed === false) return false;

        if (typeof data.connected !== 'undefined' || typeof data.is_printing !== 'undefined' ||
            typeof data.is_paused !== 'undefined' || typeof data.has_error !== 'undefined' || data.status) {
            return true;
        }

        return false;
    },

    statusFromData: function(data) {
        if (!data) return 'idle';
        if (data.connected === false) return 'offline';
        if (data.status) return data.status;
        if (data.has_error) return 'error';
        if (data.is_paused) return 'paused';
        if (data.is_printing) return 'printing';
        return 'idle';
    },

    asNumber: function(value, fallback) {
        var n = Number(value);
        return isFinite(n) ? n : fallback;
    },

    formatNumber: function(value, digits) {
        return this.asNumber(value, 0).toFixed(digits);
    },

    temperatureReadout: function(data, sensor, component) {
        // REST nests the measurements. Live status events use flat fields.
        var reading = component && component.temperature;
        var current = reading ? reading.current : data[sensor + '_temp_cur'];
        var target = reading ? reading.target : data[sensor + '_temp_set'];
        var available = data.connected !== false && !data[sensor + '_temp_missing'] &&
            Number.isFinite(current);
        this.readout(sensor + '-temp', available ? current.toFixed(1) : '--');
        this.readout(sensor + '-target', available && Number.isFinite(target) && target > 0
            ? ' → ' + target.toFixed(0) + '°C' : '');
    },

    position: function(data, axis) {
        if (data && data.heads && data.heads[0] && data.heads[0].position) {
            return this.asNumber(data.heads[0].position[axis], 0);
        }
        return this.asNumber(data && data['pos_' + axis], 0);
    },

    printProgress: function(data) {
        var progress = this.asNumber(data && data.progress, 0);
        if (progress > 0 && progress <= 1) progress *= 100;
        if (progress < 0) return 0;
        if (progress > 100) return 100;
        return progress;
    },

    formatTime: function(seconds) {
        var h = Math.floor(seconds / 3600);
        var m = Math.floor((seconds % 3600) / 60);
        if (h > 0) return h + 'h ' + m + 'm';
        return m + 'm';
    },

    showError: function(msg) {
        /* Simple toast */
        var toast = document.createElement('div');
        toast.className = 'toast';
        toast.setAttribute('role', 'alert');
        toast.textContent = msg;
        document.body.appendChild(toast);
        setTimeout(function() { toast.remove(); }, 3000);
    },

    /* Page templates */
    pages: {
        status: function() {
            return '<h1 data-i18n="web.nav.status">Status</h1>' +
                (Deneb.ramPreview ? '<p>RAM preview · Read-only</p>' : '') +
                '<div class="card progress">' +
                '<div class="card-title" data-i18n="web.status.progress">Print Progress</div>' +
                '<div id="progress-text">0%</div>' +
                '<div id="filename">--</div>' +
                '<div class="progress-bar"><div class="progress-fill" id="progress-fill"></div></div>' +
                '<div id="time-left">--:-- left</div>' +
                (Deneb.ramPreview ? '' : '<button class="btn-warn" id="abort-print-btn" disabled onclick="Deneb.cmdAbort()" data-i18n="web.control.cancel">Cancel Print</button>') +
                '</div>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.status.temperatures">Temperatures</div>' +
                '<div class="status-grid">' +
                '<div><span data-i18n="web.status.nozzle">Nozzle</span><div class="value"><span id="nozzle-temp">--</span>°C</div><span id="nozzle-target"></span></div>' +
                '<div><span data-i18n="web.status.bed">Bed</span><div class="value"><span id="bed-temp">--</span>°C</div><span id="bed-target"></span></div>' +
                '</div></div>' +
                '<div class="card">' +
                '<div class="card-title"><span data-i18n="web.status.position">Position</span> (mm)</div>' +
                '<div class="status-grid">' +
                '<div>X<div class="value" id="pos-x">--</div></div>' +
                '<div>Y<div class="value" id="pos-y">--</div></div>' +
                '<div>Z<div class="value" id="pos-z">--</div></div>' +
                '</div></div>';
        },

        jobs: function() {
            return '<h1 data-i18n="web.nav.jobs">Jobs</h1>' +
                (Deneb.network ? Deneb.network.uploadControls() : '') +
                '<div class="card jobs-current-card">' +
                '<div class="card-title" data-i18n="web.jobs.current">Current Print Job</div>' +
                '<div id="jobs-fault" role="alert" hidden>' +
                '<strong data-i18n="web.status.error">Error</strong>' +
                '<p id="jobs-fault-detail" class="job-changes"></p>' +
                '<a href="#/status" data-i18n="web.nav.status">Status</a></div>' +
                '<div id="jobs-refusal"></div><p id="jobs-refusal-result" role="status"></p>' +
                '<div id="jobs-current">' +
                '<div class="jobs-empty" data-i18n="web.jobs.no_current">No active print job</div>' +
                '</div></div>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.jobs.pending">Pending Jobs</div>' +
                '<button type="button" onclick="Deneb.loadJobs()" data-i18n="web.jobs.refresh">Refresh Jobs</button>' +
                '<div id="jobs-pending">' +
                '<div class="jobs-empty" data-i18n="web.jobs.no_pending">No pending jobs</div>' +
                '</div></div>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.jobs.history">Print History</div>' +
                '<div id="jobs-history">' +
                '<div class="jobs-empty" data-i18n="web.jobs.no_history">No print history yet</div>' +
                '</div></div>';
        },

        control: function() {
            return '<h1 data-i18n="web.nav.control">Control</h1>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.control.print">Print Control</div>' +
                '<div class="control-group">' +
                '<button onclick="Deneb.cmd(\'pause\')" data-i18n="web.control.pause">Pause</button>' +
                '<button onclick="Deneb.cmd(\'resume\')" data-i18n="web.control.resume">Resume</button>' +
                '<button class="btn-warn" onclick="Deneb.cmdAbort()" data-i18n="web.control.cancel">Cancel</button>' +
                '</div></div>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.control.temperature">Temperature</div>' +
                '<div class="heat">' +
                '<label for="nozzle-slider" data-i18n="web.control.set_nozzle">Nozzle (\u00b0C)</label>' +
                '<input type="range" class="input" id="nozzle-slider" min="0" max="260" value="0" oninput="document.getElementById(\'nozzle-val\').textContent=this.value">' +
                '<span><span id="nozzle-val">0</span>\u00b0C</span>' +
                '<button class="btn-primary" onclick="Deneb.setNozzle()" data-i18n="web.control.set">Set</button>' +
                '<label for="bed-slider" data-i18n="web.control.set_bed">Bed (\u00b0C)</label>' +
                '<input type="range" class="input" id="bed-slider" min="0" max="110" value="0" oninput="document.getElementById(\'bed-val\').textContent=this.value">' +
                '<span><span id="bed-val">0</span>\u00b0C</span>' +
                '<button class="btn-primary" onclick="Deneb.setBed()" data-i18n="web.control.set">Set</button>' +
                '</div>' +
                '<button class="btn-block" onclick="Deneb.cmdCooldown()" data-i18n="web.control.cooldown">Cooldown</button>' +
                '</div>' +
                '<div class="card motion-card">' +
                '<div class="card-title" data-i18n="web.control.motion">Manual Control</div>' +
                '<div class="motion-layout">' +
                '<div class="motion-jog">' +
                '<button class="motion-up" data-motion-btn aria-label="Y+" onclick="Deneb.jog(\'Y\', 1)">&#9650;</button>' +
                '<button class="motion-left" data-motion-btn aria-label="X−" onclick="Deneb.jog(\'X\', -1)">&#9664;</button>' +
                '<button class="btn-primary motion-home" data-motion-btn onclick="Deneb.home()" data-i18n="web.control.home">Home</button>' +
                '<button class="motion-right" data-motion-btn aria-label="X+" onclick="Deneb.jog(\'X\', 1)">&#9654;</button>' +
                '<button class="motion-down" data-motion-btn aria-label="Y−" onclick="Deneb.jog(\'Y\', -1)">&#9660;</button>' +
                '</div>' +
                '<div class="motion-side">' +
                '<div class="motion-axis-group">' +
                '<div class="motion-axis-label">Z</div>' +
                '<div class="control-group motion-vertical">' +
                '<button data-motion-btn aria-label="Z−" onclick="Deneb.jog(\'Z\', -1)">&#9650;</button>' +
                '<button data-motion-btn aria-label="Z+" onclick="Deneb.jog(\'Z\', 1)">&#9660;</button>' +
                '<button data-motion-btn onclick="Deneb.zHome()" data-i18n="web.control.z_home">Z Home</button>' +
                '</div></div>' +
                '<div class="motion-axis-group">' +
                '<div class="motion-axis-label" data-i18n="web.control.build_plate">Build Plate</div>' +
                '<div class="control-group motion-vertical">' +
                '<button data-motion-btn onclick="Deneb.bedUp()" data-i18n="web.control.bed_up">Up</button>' +
                '<button data-motion-btn onclick="Deneb.bedDown()" data-i18n="web.control.bed_down">Down</button>' +
                '</div></div>' +
                '</div></div>' +
                '<div class="motion-toolbar">' +
                '<div class="motion-step-row">' +
                '<label for="motion-step-input" data-i18n="web.control.step_input">Step (mm)</label>' +
                '<input class="input motion-step-input" id="motion-step-input" type="text" inputmode="numeric" value="10" onblur="Deneb.motion.setStepFromInput()">' +
                '</div>' +
                '<div class="motion-presets">' +
                '<button type="button" data-motion-step="1" onclick="Deneb.setMotionStep(1)">1</button>' +
                '<button type="button" data-motion-step="10" onclick="Deneb.setMotionStep(10)">10</button>' +
                '<button type="button" data-motion-step="50" onclick="Deneb.setMotionStep(50)">50</button>' +
                '</div>' +
                '<div class="motion-position">' +
                '<span>X <strong id="motion-pos-x">--</strong></span>' +
                '<span>Y <strong id="motion-pos-y">--</strong></span>' +
                '<span>Z <strong id="motion-pos-z">--</strong></span>' +
                '</div></div>' +
                (Deneb.network ? Deneb.network.jogControls() : '') +
                '<div class="motion-note" id="motion-note"></div>' +
                '</div>';
        },

        settings: function() {
            return '<h1 data-i18n="web.nav.settings">Settings</h1>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.settings.auth">Authentication</div>' +
                '<div class="toggle">' +
                '<span id="auth-label" data-i18n="web.settings.require_auth">Require password</span>' +
                '<button id="auth-toggle" disabled aria-pressed="false" aria-labelledby="auth-label" onclick="Deneb.toggleAuth()"></button>' +
                '</div>' +
                '<button id="settings-retry" hidden onclick="Deneb.loadSettings()" data-i18n="web.settings.retry">Settings unavailable. Retry</button>' +
                '<label id="pair-label" hidden><span data-i18n="web.setup.pair">Pairing code from deneb-api --pair</span>' +
                '<input type="password" class="input" id="pair-code" autocomplete="off" maxlength="16"></label>' +
                '<label for="new-password" data-i18n="web.settings.new_password">New Password</label>' +
                '<input type="password" class="input" id="new-password" placeholder="">' +
                '<button class="btn-primary btn-block" onclick="Deneb.changePassword()" data-i18n="web.settings.change_password">Change Password</button>' +
                '</div>' +
                (Deneb.network ? Deneb.network.controls() : "") +
                '<section class="card" id="sound-card" hidden>' +
                '<div class="toggle"><span id="sound-label" data-i18n="web.sound.label">Touch sounds</span>' +
                '<button id="sound-toggle" disabled aria-pressed="false" aria-labelledby="sound-label" onclick="Deneb.saveTouchSound()"></button></div>' +
                '<p data-i18n="web.sound.help">Play a short tone for taps, swipes and slider changes on the printer.</p>' +
                '<p id="sound-result" role="status"></p></section>' +
                '<section class="card" id="policy-card" hidden>' +
                '<div class="toggle"><span id="policy-label" data-i18n="web.policy.label">Reject jobs with G-code warnings</span>' +
                '<button id="policy-toggle" disabled aria-pressed="false" aria-labelledby="policy-label" aria-describedby="policy-help" onclick="Deneb.saveJobPolicy()"></button></div>' +
                '<p id="policy-help" data-i18n="web.policy.help">Refuse flagged files before homing or heating. Changes apply to new checks only.</p>' +
                '<p id="policy-result" role="status"></p></section>' +
                '<section class="card" id="ssh-card" hidden>' +
                '<div class="card-title">SSH</div>' +
                '<div class="toggle">' +
                '<span id="ssh-label" data-i18n="web.ssh.allow">Allow SSH logins</span>' +
                '<button id="ssh-toggle" disabled aria-pressed="false" aria-labelledby="ssh-label" onclick="Deneb.saveSSH(false)"></button>' +
                '</div>' +
                '<p data-i18n="web.ssh.warning">Use a trusted network. Change the public root password (deneb) before enabling SSH.</p>' +
                '<label for="ssh-password" data-i18n="web.ssh.password">New root password</label>' +
                '<input type="password" class="input" id="ssh-password" autocomplete="new-password" maxlength="63">' +
                '<label for="ssh-confirm" data-i18n="web.setup.confirm">Confirm password</label>' +
                '<input type="password" class="input" id="ssh-confirm" autocomplete="new-password" maxlength="63">' +
                '<label id="ssh-pair-label" hidden><span data-i18n="web.setup.pair">Pairing code from deneb-api --pair</span>' +
                '<input type="password" class="input" id="ssh-pair" autocomplete="off" maxlength="16"></label>' +
                '<button id="ssh-save" class="btn-primary btn-block" disabled onclick="Deneb.saveSSH(true)" data-i18n="web.ssh.change">Change root password</button>' +
                '<p id="ssh-result" role="status"></p></section>' +
                '<section class="card" id="sd-card" hidden><div class="card-title">microSD</div>' +
                '<p class="error" data-i18n="web.sd.warning">Reformatting erases the whole card: print files, print history, material catalog, logs and all your other files on it.</p>' +
                '<p data-i18n="web.sd.preview">Preview only (data / logs)</p>' +
                '<output id="sd-preview"></output>' +
                '<button id="sd-format" class="btn-warn btn-block" disabled onclick="Deneb.formatCard()" data-i18n="web.sd.format">Reformat microSD</button>' +
                '<p id="sd-result" role="status"></p></section>' +
                '<section class="card" id="restart-card" hidden>' +
                '<p data-i18n="web.restart.ready">Finish all work and wait for the nozzle and bed to cool below 50 °C.</p>' +
                '<button class="btn-warn btn-block" id="restart-button" disabled onclick="Deneb.restartPrinter()" data-i18n="web.restart.button">Restart printer</button>' +
                '<p id="restart-result" role="status"></p></section>' +
                (Deneb.releaseCard ? Deneb.releaseCard() : '') +
                '<div class="card">' +
                '<label class="card-title" for="lang-select" data-i18n="web.settings.language">Language</label>' +
                '<select class="input" id="lang-select" onchange="Deneb.i18n.load(this.value)">' +
                '<option value="en">English</option>' +
                '<option value="nl">Nederlands</option>' +
                '<option value="de">Deutsch</option>' +
                '<option value="fr">Fran\u00e7ais</option>' +
                '<option value="zh-Hans">\u4e2d\u6587</option>' +
                '</select>' +
                '</div>';
        },

        about: function() {
            return '<h1 data-i18n="web.nav.about">About</h1>' +
                '<div class="card">' +
                '<div class="card-title" data-i18n="web.about.title">About Deneb</div>' +
                '<dl class="about-info">' +
                '<dt>Version</dt><dd><span id="about-version">--</span><div id="about-platform"></div></dd>' +
                '<dt>Printer</dt><dd>Ultimaker 2+ Connect</dd>' +
                '<dt>API</dt><dd>UltiMaker REST API v1</dd>' +
                '<dt>License</dt><dd>MPL-2.0</dd>' +
                '</dl></div>';
        },

        login: function() {
            return '<form class="card setup-page" onsubmit="event.preventDefault(); Deneb.signIn()">' +
                '<h1>Deneb</h1>' +
                '<label for="login-password" data-i18n="web.login.password">Web password</label>' +
                '<input type="password" class="input" id="login-password" required autocomplete="current-password">' +
                '<button type="submit" id="login-submit" class="btn-primary btn-block" data-i18n="web.login.submit">Sign in</button>' +
                '</form>';
        },

        setup: function() {
            return '<div class="card setup-page">' +
                '<h1>Deneb</h1>' +
                '<p data-i18n="web.setup.subtitle">Set up access to your printer\'s web interface</p>' +
                '<label id="pair-label" hidden><span data-i18n="web.setup.pair">Pairing code from deneb-api --pair</span>' +
                '<input type="password" class="input" id="pair-code" autocomplete="off" maxlength="16"></label>' +
                '<label for="setup-password" data-i18n="web.setup.password">Choose a password</label>' +
                '<input type="password" class="input" id="setup-password" placeholder="">' +
                '<label for="setup-confirm" data-i18n="web.setup.confirm">Confirm password</label>' +
                '<input type="password" class="input" id="setup-confirm" placeholder="">' +
                '<button class="btn-primary btn-block" onclick="Deneb.setup(true)" data-i18n="web.setup.save">Save &amp; Continue</button>' +
                '<button class="btn-block" onclick="Deneb.setup(false)" data-i18n="web.setup.skip">Skip (Open Access)</button>' +
                '</div>';
        }
    }
};
