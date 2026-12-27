/**
 * SPDX-License-Identifier: MPL-2.0
 * Deneb Web UI - DOM helpers and page rendering
 */

var Deneb = Deneb || {};

Deneb.ui = {
    lastStatus: null,

    focusPage: function(stay) {
        var content = document.getElementById('content');
        if (!stay) window.scrollTo(0, 0);
        (content.hidden ? document.getElementById('connection-link') : content).focus({preventScroll: true});
    },

    showPage: function(name) {
        this.cancelProfile();
        if (Deneb.network && this.currentPage === 'settings') Deneb.network.show(false);
        var content = document.getElementById('content');
        var navigating = !!this.currentPage;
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
        var notice = document.getElementById('error-notice');
        if (notice && !this.error) notice.hidden = true;
        content.querySelector('h1').id = 'page-heading';
        this.currentPage = name;
        Deneb.i18n.apply();
        if (this.lastStatus) this.updateStatus(this.lastStatus);
        else if (name === 'control') this.updateMotionState();
        if (navigating) this.focusPage();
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

    /* A printer or running job state in the browser language */
    stateLabel: function(state) {
        var key = state === 'heating' ? 'status.heating' :
            state === 'pre_print' ? 'status.preparing' : 'web.status.' + state;
        return Deneb.i18n.t(key, state);
    },

    /* Where a job came from. Names such as Cura and USB are shown as saved. */
    jobSource: function(source) {
        return source === 'WEB_API' ? 'LAN' : source === 'SD' ? 'microSD' : source || '';
    },

    /* The saved result of a finished job, in the browser language. An
     * unknown result is shown as saved rather than hidden. */
    showResult: function(badge, state) {
        var labels = {completed: 'Completed', stopped: 'Stopped', error: 'Error', interrupted: 'Interrupted',
            bed_timeout: 'Stopped: plate too cold', nozzle_timeout: 'Stopped: nozzle too cold',
            job_unreadable: 'Stopped: file not readable'};
        var token = String(state || '').toLowerCase();
        if (!Object.prototype.hasOwnProperty.call(labels, token)) {
            badge.textContent = String(state || '');
            return;
        }
        badge.setAttribute('data-i18n', 'web.jobs.result.' + token);
        badge.textContent = Deneb.i18n.t('web.jobs.result.' + token, labels[token]);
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

    /* The details of a finished job, with the date as the page language has it */
    historyDetails: function(job) {
        var elapsed = this.formatTime(job.time_elapsed || 0);
        var total = job.time_total > 0 ? this.formatTime(job.time_total) : '--:--';
        var progress = this.asNumber(job.progress, 0).toFixed(0) + '%';
        var finished = this.historyTime(job.finished_at);
        return (finished ? finished + ' \u00b7 ' : '') +
            elapsed + ' / ' + total + ' \u00b7 ' + progress + ' \u00b7 ' + this.jobSource(job.source);
    },

    /* A list for rows that share a container with messages */
    createJobsList: function(container) {
        var list = document.createElement('div');
        list.setAttribute('role', 'list');
        container.appendChild(list);
        return list;
    },

    /* A row of a list, or with a width the running job on its own */
    createJobsItem: function(name, metaText, statusText, statusClass, width) {
        var item = document.createElement('div');
        item.className = 'jobs-item';
        if (width === undefined) item.setAttribute('role', 'listitem');

        var main = document.createElement('div');
        main.className = 'jobs-item-main';

        var nameEl = document.createElement('div');
        nameEl.className = 'jobs-item-name';
        if (!name) nameEl.setAttribute('data-i18n', 'web.about.unknown');
        nameEl.textContent = name || Deneb.i18n.t('web.about.unknown', 'Unknown');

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
        data = data || {};
        this.lastStatus = data;
        this.dropPrintCommand(data);
        var live = this.hasTelemetry(data);
        var status = live ? data.status : 'offline';
        var help = document.getElementById('connection-help');
        if (help) {
            var content = document.getElementById('content');
            var servicePage = this.currentPage === 'control' || this.currentPage === 'jobs' ||
                this.currentPage === 'status';
            // Hiding or disabling a focused element can reset activeElement to the body.
            var focused = document.activeElement;
            var offlineFocus = !live && servicePage && focused && !content.hidden && content.contains(focused);
            var hideFocusedLink = live && !help.hidden && focused && focused.id === 'connection-link';
            help.hidden = live;
            // A reachable API still serves history, Stop and cooldown.
            content.hidden = !!data.serviceUnavailable && servicePage;
        }
        var plate = document.getElementById('plate-waiting');
        if (this.currentPage === 'status') this.updateProfileButton(data || {});
        if (plate) {
            plate.hidden = !(data.connected && data.plate_waiting);
            if (this.currentPage === 'jobs' && Deneb.network)
                Deneb.network.updatePrintButtons();
        }
        var dot = document.getElementById('status-dot');
        var cls = 'status-dot ' + status;
        if (dot.className !== cls) dot.className = cls;
        this.readout('status-text', this.stateLabel(status));

        if (this.currentPage === 'status') {
            this.updateStatusPage(this.lastStatus);
            this.updateJobWarning(this.lastStatus);
        }
        else if (this.currentPage === 'control') this.updateMotionState();
        else if (this.currentPage === 'about') this.updateController(live ? data : null);
        else if (this.currentPage === 'jobs') this.updateJobsPage();
        else if (this.currentPage === 'settings' && Deneb.updateRestart) Deneb.updateRestart();

        // The first offline update can disable a control or remove a Jobs action
        // before the fallback request times out.
        if (hideFocusedLink || (offlineFocus &&
            (content.hidden || focused.disabled || !content.contains(focused)))) this.focusPage();
    },

    updateJobWarning: function(data) {
        var card = document.getElementById('job-warning');
        if (!card) return;
        var visible = data.connected === true && data.native_active === true &&
            !data.has_error && !data.serviceUnavailable && data.status !== 'error' && data.status !== 'offline' &&
            typeof data.job_warning === 'string' && data.job_warning.length > 0;
        this.readout('job-warning-text', visible ? data.job_warning : '');
        if (card.hidden !== !visible) card.hidden = !visible;
    },

    /* The text for what is wrong with the card and what to do. A newer printer
     * may name a state this page has no text for. */
    cardAdviceKey: function(problem) {
        var texts = Deneb.i18n.strings;
        var key = 'web.card.' + problem;
        return texts['web.card.unavailable'] && !texts[key] ? 'web.card.unavailable' : key;
    },

    /* Avoid replacing unchanged text nodes on each live event. */
    readout: function(id, value) {
        var el = document.getElementById(id);
        if (el && el.textContent !== value) el.textContent = value;
    },

    setDisabled: function(el, disabled) {
        if (el && el.disabled !== disabled) el.disabled = disabled;
    },

    updateController: function(data) {
        // The RAM monitor can stay online while it reconnects to the board.
        if (data && data.diagnostics && data.diagnostics.error_key === 'controller_unavailable')
            data = null;
        var identity = data && data.controller_identity;
        var report = identity === 'complete' || identity === 'partial' ? data : {};
        var label = !data ? Deneb.i18n.t('web.status.offline', 'Offline') :
            identity === 'complete' ? Deneb.i18n.t('web.about.complete', 'Complete') :
            identity === 'partial' ? Deneb.i18n.t('web.about.partial', 'Partial') :
            Deneb.i18n.t('web.about.unknown', 'Unknown');
        function field(value) {
            return typeof value === 'string' && value.trim() ? value : '--';
        }
        this.readout('about-identity', label);
        this.readout('about-firmware', field(report.firmware));
        this.readout('about-machine', field(report.machine_type));
        this.readout('about-pcb', report.pcb_id_valid === true && Number.isInteger(report.pcb_id) &&
            report.pcb_id >= 0 && report.pcb_id <= 2147483647 ? String(report.pcb_id) : '--');
    },

    updateTemperatures: function(data) {
        var head = data.heads && data.heads[0];
        var extruder = head && head.extruders && head.extruders[0];
        this.temperatureReadout(data, 'nozzle', extruder && extruder.hotend);
        this.temperatureReadout(data, 'bed', data.bed);
    },

    printDuration: function(seconds) {
        if (!Number.isSafeInteger(seconds) || seconds <= 0) return '--:--';
        return Math.floor(seconds / 3600) + ':' +
            String(Math.floor(seconds / 60) % 60).padStart(2, '0') + ':' +
            String(seconds % 60).padStart(2, '0');
    },

    updatePrintDetails: function(data) {
        var active = this.controlsAvailable(data) &&
            ['pre_print', 'printing', 'pausing', 'paused'].includes(data.status) &&
            (data.native_active === true || (data.native_active === undefined &&
                (data.is_printing === true || data.is_paused === true)));
        var details = document.getElementById('print-details');
        if (details && details.hidden === active) details.hidden = !active;
        // These describe the running file, independently of the saved spool setting.
        var material = active && typeof data.job_material === 'string' && data.job_material.trim();
        this.readout('job-material', material || '--');
        this.readout('time-total', this.printDuration(active && data.time_total));
        this.readout('time-left', this.printDuration(active && data.time_left));
    },

    updateStatusPage: function(data) {
        this.updateFault(data);
        this.updateTemperatures(data);
        this.readout('pos-x', this.position(data, 'x'));
        this.readout('pos-y', this.position(data, 'y'));
        this.readout('pos-z', this.position(data, 'z'));

        var live = this.hasTelemetry(data);
        var progress = live ? this.printProgress(data) : 0;
        var fill = document.getElementById('progress-fill');
        var width = progress + '%';
        if (fill.style.width !== width) fill.style.width = width;
        this.readout('progress-text', live ? width : '--');
        var name = data.name || data.filename;
        if (!name && data.status === 'idle') name = Deneb.i18n.t('web.status.no_print', 'No print active');
        this.readout('filename', live && name ? name : '--');
        this.updatePrintDetails(data);
        var abort = document.getElementById('abort-print-btn');
        var disabled = !(data.is_printing || data.is_paused ||
            ((!live || data.status === 'heating' || data.status === 'pre_print') &&
                data.native_stop_allowed));
        this.setDisabled(abort, disabled || !!Deneb.cancelling);
    },

    conflictChoices: {},

    showConflict: function(pending, job, id) {
        var changes = job.configuration_changes_required;
        if (!Array.isArray(changes) || !changes.length || job.status !== 'wait_user_action' ||
                !/^[0-9a-f]{64}$/.test(id) || window.location.protocol !== 'https:') return;
        var t = function(key) { return Deneb.i18n.t('web.jobs.' + key); };
        function summary() {
            var lines = [t('comparison')];
            changes.forEach(function(change) {
                var label = change.type_of_change === 'material_change' ?
                    t('material') : Deneb.i18n.t('web.status.nozzle');
                lines.push(label + '   ' + (change.origin_name || '—') + ' → ' + (change.target_name || '—'));
                /* Selected, but nobody has confirmed that it is loaded */
                if (change.origin_id === '') lines.push(t('check_loaded'));
            });
            return lines.join('\n');
        }
        var detail = document.createElement('p');
        detail.className = 'job-changes';
        pending.appendChild(detail);
        var actions = document.createElement('div');
        actions.className = 'control-group';
        var message = document.createElement('p');
        message.setAttribute('role', 'status');
        var choices = this.conflictChoices;
        var choice = choices[id];
        function finish(key) {
            choice.key = key;
            choice.done = true;
            var current = document.getElementById('jobs-pending');
            if (current && current.updateChoice) current.updateChoice();
        }
        function button(start) {
            var control = document.createElement('button');
            if (start) control.className = 'btn-warn';
            control.onclick = function() {
                if (choice || !Deneb.network.canPrint() || pending !== document.getElementById('jobs-pending') ||
                        pending.updateChoice !== update) return;
                var question = start ? t('continue') + '? ' + Deneb.i18n.t('web.upload.confirm') :
                    Deneb.i18n.t('web.control.confirm_abort');
                if (!confirm(job.name + '\n' + summary() + '\n\n' + question)) return;
                choice = choices[id] = {key: 'web.files.busy'};
                update();
                return Deneb.api.put('/deneb/admin/conflict', id + (start ? '\ncontinue' : '\ncancel'))
                    .then(function(reply) {
                        if (!reply || reply.accepted !== true) throw new Error();
                        finish('web.jobs.decided');
                        if (pending === document.getElementById('jobs-pending')) Deneb.loadJobs();
                    }).catch(function(error) {
                        finish(error.rejected ? 'web.jobs.refresh_needed' : 'web.files.check');
                    });
            };
            actions.appendChild(control);
            return control;
        }
        var cancel = button(false);
        var proceed = button(true);
        function write(el, text) {
            if (el.textContent !== text) el.textContent = text;
        }
        function update() {
            // The catalog can arrive after the list.
            write(detail, summary());
            write(cancel, Deneb.i18n.t('web.control.cancel'));
            write(proceed, t('continue'));
            cancel.disabled = proceed.disabled = !!choice || !Deneb.network.canPrint();
            if (choice) write(message, Deneb.i18n.t(choice.key));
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
        // Even a fresh history response can retain a disconnected job.
        var live = this.hasTelemetry(status);
        var current = live && status.status !== 'idle' && data.current;
        if (live && !current && (status.is_printing || status.is_paused || status.native_active)) {
            current = {
                name: status.name || status.filename,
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
            var progress = this.printProgress(current);
            var width = progress + '%';
            var meta = elapsed + ' / ' + total + ' · ' + Math.floor(progress) + '% · ' +
                Deneb.i18n.t('web.jobs.left', 'left') + ': ' + left;
            var name = current.name || Deneb.i18n.t('web.about.unknown', 'Unknown');
            // The list knows no pausing or stopping. Say what the header says.
            var state = status.status;
            var label = this.stateLabel(state);
            var fields = container.firstChild && container.firstChild.readouts;
            if (!fields) {
                container.textContent = '';
                container.appendChild(this.createJobsItem(name, meta, label, state, width));
            } else {
                if (fields.name.textContent !== name) fields.name.textContent = name;
                if (fields.meta.textContent !== meta) fields.meta.textContent = meta;
                if (fields.badge.textContent !== label) {
                    fields.badge.textContent = label;
                    var extra = this.jobStatusClass(state);
                    fields.badge.className = extra ? 'jobs-item-status ' + extra : 'jobs-item-status';
                }
                if (fields.fill.style.width !== width) fields.fill.style.width = width;
            }
        } else if (container && this.lastStatus) {
            var key = live ? 'web.jobs.no_current' : 'web.error.offline';
            if (!container.firstChild || container.firstChild.getAttribute('data-i18n') !== key) {
                container.textContent = '';
                container.appendChild(this.createJobsEmpty(key, live ? 'No active print job' : 'Printer offline'));
            }
        }

        var pending = document.getElementById('jobs-pending');
        if (pending && hasJobsData) {
            var jobs = data.pending || [];
            pending.textContent = '';
            pending.updateChoice = null;
            if (data.readFailed) {
                pending.appendChild(this.createJobsEmpty('web.jobs.refresh_needed', 'Refresh Jobs'));
            } else if (jobs.length > 0) {
                var waiting = this.createJobsList(pending);
                for (var i = 0; i < jobs.length; i++) {
                    var job = jobs[i];
                    // The heading already says that these jobs wait.
                    waiting.appendChild(this.createJobsItem(job.name, this.jobSource(job.source), ''));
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
            history.datedIn = Deneb.i18n.lang;
            history.dated = [];
            if (data.readFailed) {
                history.appendChild(this.createJobsEmpty('web.jobs.refresh_needed', 'Refresh Jobs'));
            }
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
                var finishedJobs = this.createJobsList(history);
                for (var i = hist.length - 1; i >= 0; i--) {
                    var job = hist[i];
                    var row = this.createJobsItem(job.name, this.historyDetails(job), '', job.state || '');
                    this.showResult(row.childNodes[1], job.state);
                    history.dated.push({job: job, el: row.firstChild.childNodes[1]});
                    finishedJobs.appendChild(row);
                }
            } else if (!history.firstChild) {
                history.appendChild(this.createJobsEmpty('web.jobs.no_history', 'No print history yet'));
            }
        }
        // The catalog can arrive after the list. Its dates have no key.
        if (history && history.dated && history.datedIn !== Deneb.i18n.lang) {
            history.datedIn = Deneb.i18n.lang;
            history.dated.forEach(function(row) { row.el.textContent = this.historyDetails(row.job); }, this);
        }
    },

    /* Precautions by kind of fault while no catalog is loaded. */
    faultGuidance: {
        thermal: 'Temperature fault. Keep clear of hot parts. Have the heater and sensor checked before use.',
        motion: 'Position may be unknown. Keep clear of the axes and check the motion system before use.',
        serial: 'Controller link fault. Printer state is uncertain. Check communication before sending another command.',
        storage: 'Storage fault. Check the card or USB drive and the job file when the printer is idle.',
        other: 'Record the fault and check the printer before reuse.'
    },

    updateFault: function(data) {
        var panel = document.getElementById('printer-fault');
        if (!panel) return;
        var active = this.hasTelemetry(data) && (data.has_error === true || data.status === 'error');
        var fault = active && data.diagnostics || {};
        var category = fault.error_category;
        if (typeof category !== 'string' || !Object.prototype.hasOwnProperty.call(this.faultGuidance, category))
            category = 'other';
        var key = typeof fault.error_key === 'string' && fault.error_key !== 'none' ? fault.error_key : '';
        panel.hidden = !active;
        this.readout('fault-key', key && typeof fault.error_code === 'string' ? fault.error_code + ' · ' + key : key);
        this.readout('fault-detail', typeof fault.error_detail === 'string' ? fault.error_detail : '');
        /* The printer picks the advice, as for its touchscreen. A newer one
         * may name advice this page has no text for. */
        this.readout('fault-help', active ? Deneb.i18n.t('web.fault.' + fault.error_advice,
            Deneb.i18n.t('web.fault.other', this.faultGuidance[category])) : '');
    },

    // Settled Pause, Resume or accepted Cancel feedback belongs to the print
    // state it was sent from, even while it waits on a Pause or Resume reply.
    // Live status for another state, file or run ends it on any page. A full
    // status frame can omit the run ID, which then proves nothing.
    dropPrintCommand: function(data) {
        var live = this.hasTelemetry(data);
        function ended(record) {
            return !!record && live && (data.status !== record.state || data.filename !== record.filename ||
                (data.job_run && record.run && data.job_run !== record.run));
        }
        var command = Deneb.printCommand;
        if (command && command.pending && ended(command.cancel)) command.cancel = null;
        if (command && !command.pending && ended(command)) Deneb.printCommand = null;
        return Deneb.printCommand;
    },

    updateMotionState: function() {
        var data = this.lastStatus || {};
        var command = this.dropPrintCommand(data);
        // Only a Pause or Resume of its own hides the guidance; one that Cancel
        // superseded still carries any accepted Cancel.
        var cancel = command && (command.pending ? command.cancel : command.action === 'abort');
        var feedback = '';
        if (this.controlsAvailable(data) && data.status === 'paused' && data.resume_needs_stop === true &&
            !Deneb.cancelling && !(command && command.pending && !command.superseded)) {
            feedback = Deneb.i18n.t(cancel ?
                'web.control.resume_blocked_reason' : 'web.control.resume_blocked');
        } else if (command && !command.superseded) {
            if (command.pending) feedback = Deneb.i18n.t('web.heat.sending');
            else feedback = Deneb.i18n.t(command.action === 'pause' ?
                'web.control.pause_unknown' : 'web.control.resume_unknown');
        }
        this.readout('print-command-result', feedback);
        this.updateTemperatures(data);
        this.readout('motion-pos-x', this.position(data, 'x'));
        this.readout('motion-pos-y', this.position(data, 'y'));
        this.readout('motion-pos-z', this.position(data, 'z'));
        this.setDisabled(document.getElementById('pause-print-btn'), !this.printActionAllowed('pause'));
        this.setDisabled(document.getElementById('resume-print-btn'), !this.printActionAllowed('resume'));
        this.setDisabled(document.getElementById('abort-print-btn'), !!Deneb.cancelling);
        var heatDisabled = !this.controlsAvailable(data);
        var heat = document.querySelectorAll('.heat input, .heat button');
        for (var h = 0; h < heat.length; h++) this.setDisabled(heat[h], heatDisabled);
        this.updateFrameLight(data);
        if (Deneb.network) Deneb.network.updateJogControls();
        var disabled = !this.motionAllowed(data);
        var buttons = document.querySelectorAll('[data-motion-btn]');
        for (var i = 0; i < buttons.length; i++) this.setDisabled(buttons[i], disabled);

        var note;
        if (!disabled) {
            note = Deneb.i18n.t('web.control.motion_ready', 'Motion controls are ready.');
        } else if (data.plate_waiting && this.controlsAvailable(data) && data.status === 'idle') {
            note = Deneb.i18n.t('web.control.motion_plate',
                'Before moving the head or bed, clear the build plate and confirm on the touchscreen.');
        } else {
            note = Deneb.i18n.t('web.control.motion_unavailable',
                'Motion unavailable while disconnected, printing, paused, or in error.');
        }
        this.readout('motion-note', note);
        var moved = Deneb.motion && Deneb.motion.result;
        this.readout('motion-result', moved ? moved.axis + ': ' + Deneb.i18n.t(moved.note) : '');
        document.getElementById('motion-note').classList.toggle('is-disabled', disabled);

        var stepInput = document.getElementById('motion-step-input');
        if (!stepInput) return;
        // Describe the accepted distance, even while editing a new step. A
        // refused step stays in the field, so that a jog is refused as well.
        var step = String(Deneb.motion.currentStep());
        var refused = stepInput.getAttribute('aria-invalid') === 'true';
        if (document.activeElement !== stepInput) {
            var invalid = Deneb.motion.normalizeStep(stepInput.value) === null;
            if (invalid !== refused) stepInput.setAttribute('aria-invalid', String(invalid));
            refused = invalid;
            if (!refused && stepInput.value !== step) stepInput.value = step;
        }
        this.readout('motion-distance', refused ?
            Deneb.i18n.t('web.control.step_invalid', 'Enter a whole number from 1 to 50 mm.') : step);

        var presetButtons = document.querySelectorAll('[data-motion-step]');
        for (var j = 0; j < presetButtons.length; j++) {
            var pressed = String(presetButtons[j].getAttribute('data-motion-step') === step);
            if (presetButtons[j].getAttribute('aria-pressed') !== pressed)
                presetButtons[j].setAttribute('aria-pressed', pressed);
        }
    },


    lightSupported: function(data) {
        return !!data && Number.isInteger(data.frame_light_pct) &&
            data.frame_light_pct >= -1 && data.frame_light_pct <= 100;
    },

    showLightValue: function(slider) {
        var percent = slider.value + '%';
        this.readout('light-value', percent);
        if (slider.getAttribute('aria-valuetext') !== percent)
            slider.setAttribute('aria-valuetext', percent);
    },

    updateFrameLight: function(data) {
        var card = document.getElementById('light-card');
        if (!card) return;
        card.hidden = !this.lightSupported(data);
        var available = !card.hidden && this.controlsAvailable(data);
        var known = !card.hidden && this.hasTelemetry(data) && data.frame_light_pct >= 0;
        this.readout('light-target', known ? data.frame_light_pct + '%' : '—');
        var slider = document.getElementById('light-slider');
        if (known && !slider.dataset.edited) {
            slider.value = String(data.frame_light_pct);
            this.showLightValue(slider);
        }
        var result = Deneb.lightResult;
        if (result) this.readout('light-result', result.value + '% · ' + Deneb.i18n.t(result.key, result.fallback));
        var disabled = !available || !!Deneb.lightPending;
        this.setDisabled(slider, disabled);
        this.setDisabled(document.getElementById('light-set'), disabled);
        this.setDisabled(document.getElementById('light-off'), disabled);
    },

    // A disconnected controller can retain measurements and print flags.
    hasTelemetry: function(data) {
        return !!data && data.connected === true && !data.serviceUnavailable &&
            typeof data.status === 'string' && data.status !== '' && data.status !== 'offline';
    },

    controlsAvailable: function(data) {
        return this.hasTelemetry(data) && !data.has_error && data.status !== 'error';
    },

    printActionAllowed: function(action) {
        var data = this.lastStatus;
        if (Deneb.cancelling || (Deneb.printCommand && Deneb.printCommand.pending)) return false;
        return this.controlsAvailable(data) &&
            ((action === 'pause' && data.status === 'printing' && !data.is_paused &&
              data.pause_unavailable !== true) ||
             (action === 'resume' && data.status === 'paused' && data.resume_needs_stop !== true));
    },

    motionAllowed: function(data) {
        /* The backend owns manual admission, including queued manual work. */
        return this.controlsAvailable(data) && data.status === 'idle' && !data.plate_waiting &&
            !data.is_printing && !data.is_paused && data.manual_action_allowed !== false;
    },

    asNumber: function(value, fallback) {
        var n = Number(value);
        return isFinite(n) ? n : fallback;
    },

    temperatureReadout: function(data, sensor, component) {
        // REST nests the measurements. Live status events use flat fields.
        var reading = component && component.temperature;
        var current = reading ? reading.current : data[sensor + '_temp_cur'];
        var target = reading ? reading.target : data[sensor + '_temp_set'];
        var available = this.hasTelemetry(data) && !data[sensor + '_temp_missing'] &&
            Number.isFinite(current);
        this.readout(sensor + '-temp', available ? current.toFixed(1) : '--');
        this.readout(sensor + '-target', available && Number.isFinite(target) && target > 0
            ? ' → ' + target.toFixed(0) + '°C' : '');
    },

    position: function(data, axis) {
        if (!this.hasTelemetry(data)) return '--';
        var position = data.heads && data.heads[0] && data.heads[0].position;
        var value = position ? position[axis] : data['pos_' + axis];
        return Number.isFinite(value) ? value.toFixed(1) : '--';
    },

    printProgress: function(data) {
        var progress = this.asNumber(data && data.progress, 0);
        // Both /printer and live status events report a percentage.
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

    /* An error at the bottom of the window, or below a short page. It stays
     * until the next button or link is used. With its catalog key it follows
     * a language switch. */
    showError: function(msg, key) {
        var text = document.getElementById('error-text');
        this.newError = true;
        if (key) text.setAttribute('data-i18n', key);
        else text.removeAttribute('data-i18n');
        var notice = document.getElementById('error-notice');
        notice.hidden = false;
        notice.style.visibility = '';
        text.textContent = msg;
        return (this.error = {});
    },

    /* Runs after every button and link. Using one removes the error that was
     * there before, but not an error of its own. */
    clearError: function(control) {
        var dismiss = control.id === 'error-dismiss';
        if (!dismiss) this.lastControl = control;
        if (this.newError) return;
        this.error = null;
        // Keep its space until the page changes. At the end of the page,
        // everything would move down while someone presses a button again.
        document.getElementById('error-notice').style.visibility = 'hidden';
        if (!dismiss) return;
        // Dismiss is gone now. Return to what was used before it.
        var last = this.lastControl;
        if (last) last.focus({preventScroll: true});
        if (!last || document.activeElement !== last) this.focusPage(true);
    },

    cancelProfile: function() {
        if (this.profileRequest) {
            this.profileRequest.abort();
            this.profileRequest = null;
        }
    },

    updateProfileButton: function(data) {
        var button = document.getElementById('profile-read');
        if (!button) return;
        var live = data.connected === true && !data.serviceUnavailable &&
            typeof data.status === 'string' && data.status && data.status !== 'offline' &&
            window.location.protocol === 'https:';
        if (!live) {
            this.cancelProfile();
            this.readout('profile-result', '');
        }
        button.disabled = !live || !!this.profileRequest;
    },

    readProfile: function() {
        var button = document.getElementById('profile-read');
        if (!button || button.disabled || this.profileRequest || Deneb.ramPreview ||
                window.location.protocol !== 'https:') return;
        var controller = this.profileRequest = new window.AbortController();
        button.disabled = true;
        var t = function(key) { return Deneb.i18n.t('web.profile.' + key); };
        this.readout('profile-result', t('reading'));
        var timer = setTimeout(function() { controller.abort(); }, 10000);
        var current = function() {
            return Deneb.ui.profileRequest === controller &&
                document.getElementById('profile-read') === button;
        };
        return Deneb.api.get('/deneb/admin/profile', controller.signal).then(function(data) {
            if (!current()) return;
            if (controller.signal.aborted || !data ||
                    ['0.25', '0.4', '0.6', '0.8'].indexOf(data.nozzle_mm) < 0 ||
                    ![data.brand, data.material, data.color].every(function(label) {
                        return typeof label === 'string' && label.trim() && label.length <= 39;
                    })) throw new Error('profile');
            Deneb.ui.readout('profile-result', [
                Deneb.i18n.t('web.status.nozzle') + ' · ' + data.nozzle_mm + ' mm',
                t('brand') + ' · ' + data.brand,
                t('material') + ' · ' + data.material,
                t('color') + ' · ' + data.color,
                t('read_at') + ' · ' + new Date().toLocaleTimeString()
            ].join('\n'));
        }).catch(function() {
            if (current()) Deneb.ui.readout('profile-result', t('failed'));
        }).finally(function() {
            clearTimeout(timer);
            if (current()) {
                Deneb.ui.profileRequest = null;
                Deneb.ui.updateProfileButton(Deneb.ui.lastStatus || {});
            }
        });
    },

    profileCard: function() {
        if (Deneb.ramPreview) return '';
        return '<section class="card" aria-labelledby="profile-title">' +
            '<h2 class="card-title" id="profile-title" data-i18n="web.profile.title">Saved print settings</h2>' +
            '<p data-i18n="web.profile.hint">Check the fitted nozzle and spool at the printer.</p>' +
            '<div role="status" id="profile-result"></div>' +
            '<button class="btn-block" id="profile-read" disabled onclick="Deneb.ui.readProfile()" ' +
            'data-i18n="web.profile.read">Read settings</button></section>';
    },

    plateNotice: function() {
        return '<p class="card" role="status" id="plate-waiting" hidden data-i18n="web.jobs.plate_waiting">' +
            'Check the build plate. Confirm removal on the touchscreen before printing again.</p>';
    },

    /* Page templates */
    pages: {
        status: function() {
            return '<h1 data-i18n="web.nav.status">Status</h1>' +
                Deneb.ui.plateNotice() +
                (Deneb.ramPreview ? '<p>RAM preview · Read-only</p>' : '') +
                '<section class="card" id="printer-fault" role="alert" hidden>' +
                '<h2 class="card-title" data-i18n="web.status.error">Error</h2>' +
                '<strong id="fault-key"></strong><div id="fault-detail"></div>' +
                '<div id="fault-help"></div></section>' +
                '<div class="card progress">' +
                '<h2 class="card-title" data-i18n="web.status.progress">Print Progress</h2>' +
                '<div id="progress-text">--</div>' +
                '<div id="filename">--</div>' +
                '<div class="progress-bar"><div class="progress-fill" id="progress-fill"></div></div>' +
                '<dl id="print-details" hidden>' +
                '<div><dt data-i18n="web.status.remaining">Remaining</dt><dd id="time-left">--:--</dd></div>' +
                '<div><dt data-i18n="web.jobs.time_total">Total</dt><dd id="time-total">--:--</dd></div>' +
                '<div><dt data-i18n="web.status.material">Material</dt><dd id="job-material" dir="auto">--</dd></div>' +
                '</dl>' +
                (Deneb.ramPreview ? '' : '<button class="btn-warn" id="abort-print-btn" disabled onclick="Deneb.cmdAbort()" data-i18n="web.control.cancel">Cancel Print</button>') +
                '</div>' +
                '<section class="card" id="job-warning" role="status" hidden>' +
                '<h2 class="card-title" data-i18n="web.status.job_warning">G-code warning</h2>' +
                '<div id="job-warning-text"></div>' +
                '<div data-i18n="web.status.job_advice">Job accepted. Check the slicer settings before printing this file again.</div></section>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.status.temperatures">Temperatures</h2>' +
                '<div class="status-grid">' +
                '<div><span data-i18n="web.status.nozzle">Nozzle</span><div class="value"><span id="nozzle-temp">--</span>°C</div><span id="nozzle-target"></span></div>' +
                '<div><span data-i18n="web.status.bed">Bed</span><div class="value"><span id="bed-temp">--</span>°C</div><span id="bed-target"></span></div>' +
                '</div></div>' +
                '<div class="card">' +
                '<h2 class="card-title"><span data-i18n="web.status.position">Position</span> (mm)</h2>' +
                '<div class="status-grid">' +
                '<div>X<div class="value" id="pos-x">--</div></div>' +
                '<div>Y<div class="value" id="pos-y">--</div></div>' +
                '<div>Z<div class="value" id="pos-z">--</div></div>' +
                '</div></div>' + Deneb.ui.profileCard();
        },

        jobs: function() {
            return '<h1 data-i18n="web.nav.jobs">Jobs</h1>' +
                Deneb.ui.plateNotice() +
                (Deneb.network ? Deneb.network.uploadControls() : '') +
                '<div class="card jobs-current-card">' +
                '<h2 class="card-title" data-i18n="web.jobs.current">Current Print Job</h2>' +
                '<div id="jobs-fault" role="alert" hidden>' +
                '<strong data-i18n="web.status.error">Error</strong>' +
                '<p id="jobs-fault-detail" class="job-changes"></p>' +
                '<a href="#/status" data-i18n="web.nav.status">Status</a></div>' +
                '<div id="jobs-refusal"></div><p id="jobs-refusal-result" role="status"></p>' +
                '<div id="jobs-current">' +
                '<div class="jobs-empty">--</div>' +
                '</div></div>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.jobs.pending">Pending Jobs</h2>' +
                '<button type="button" onclick="Deneb.loadJobs()" data-i18n="web.jobs.refresh">Refresh Jobs</button>' +
                '<div id="jobs-pending">' +
                '<div class="jobs-empty" data-i18n="web.files.busy">Working…</div>' +
                '</div></div>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.jobs.history">Print History</h2>' +
                '<div id="jobs-history">' +
                '<div class="jobs-empty" data-i18n="web.files.busy">Working…</div>' +
                '</div></div>';
        },

        control: function() {
            return '<h1 data-i18n="web.nav.control">Control</h1>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.control.print">Print Control</h2>' +
                '<div class="control-group">' +
                '<button id="pause-print-btn" disabled onclick="Deneb.cmd(\'pause\')" data-i18n="web.control.pause">Pause</button>' +
                '<button id="resume-print-btn" disabled onclick="Deneb.cmd(\'resume\')" data-i18n="web.control.resume">Resume</button>' +
                '<button class="btn-warn" id="abort-print-btn" onclick="Deneb.cmdAbort()" data-i18n="web.control.cancel">Cancel</button>' +
                '</div><span id="print-command-result" role="status"></span></div>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.control.temperature">Temperature</h2>' +
                '<div class="heat">' +
                '<label for="nozzle-val"><span id="nozzle-label" data-i18n="web.control.set_nozzle">Nozzle (°C)</span> ' +
                '<strong id="nozzle-reading"><span id="nozzle-temp">--</span>°C<span id="nozzle-target"></span></strong></label>' +
                '<input type="range" class="input" id="nozzle-slider" min="0" max="260" value="0" ' +
                'aria-labelledby="nozzle-label" aria-describedby="nozzle-reading" oninput="document.getElementById(\'nozzle-val\').value=this.value">' +
                '<input type="number" inputmode="numeric" class="input" id="nozzle-val" min="0" max="260" value="0" required ' +
                'aria-labelledby="nozzle-label" aria-describedby="nozzle-reading" oninput="if(this.validity.valid)document.getElementById(\'nozzle-slider\').value=this.value">' +
                '<button class="btn-primary" id="nozzle-set" aria-labelledby="nozzle-set nozzle-label" onclick="Deneb.setNozzle()" data-i18n="web.control.set">Set</button>' +
                '<span id="nozzle-result" role="status"></span>' +
                '<label for="bed-val"><span id="bed-label" data-i18n="web.control.set_bed">Bed (°C)</span> ' +
                '<strong id="bed-reading"><span id="bed-temp">--</span>°C<span id="bed-target"></span></strong></label>' +
                '<input type="range" class="input" id="bed-slider" min="0" max="110" value="0" ' +
                'aria-labelledby="bed-label" aria-describedby="bed-reading" oninput="document.getElementById(\'bed-val\').value=this.value">' +
                '<input type="number" inputmode="numeric" class="input" id="bed-val" min="0" max="110" value="0" required ' +
                'aria-labelledby="bed-label" aria-describedby="bed-reading" oninput="if(this.validity.valid)document.getElementById(\'bed-slider\').value=this.value">' +
                '<button class="btn-primary" id="bed-set" aria-labelledby="bed-set bed-label" onclick="Deneb.setBed()" data-i18n="web.control.set">Set</button>' +
                '<span id="bed-result" role="status"></span>' +
                '</div>' +
                '<button class="btn-block" onclick="Deneb.cmdCooldown()" data-i18n="web.control.cooldown">Cooldown</button>' +
                '<p data-i18n="web.control.auto_off">The heaters turn off after 30 minutes without a new target or a material move.</p>' +
                '</div>' +
                '<div class="card" id="light-card" hidden>' +
                '<h2 class="card-title" id="light-title" data-i18n="web.light.title">Frame light</h2>' +
                '<span id="light-target-label" data-i18n="web.light.target">Last target</span> <strong id="light-target">—</strong>' +
                '<label for="light-slider"><span id="light-label" data-i18n="web.light.level">Temporary brightness</span> ' +
                '<strong id="light-value">50%</strong></label>' +
                '<input type="range" class="input" id="light-slider" min="0" max="100" value="50" disabled ' +
                'aria-labelledby="light-label" aria-describedby="light-target-label light-target" aria-valuetext="50%" ' +
                'oninput="this.dataset.edited=1;Deneb.ui.showLightValue(this)">' +
                '<div class="control-group">' +
                '<button id="light-off" aria-labelledby="light-off light-title" disabled onclick="Deneb.setLight(true)" data-i18n="web.light.off">Off</button>' +
                '<button id="light-set" class="btn-primary" aria-labelledby="light-set light-title" disabled onclick="Deneb.setLight(false)" data-i18n="web.control.set">Set</button>' +
                '</div><div id="light-result" role="status"></div></div>' +
                '<div class="card motion-card">' +
                '<h2 class="card-title" data-i18n="web.control.motion">Manual Control</h2>' +
                '<div class="motion-layout">' +
                '<div class="motion-jog">' +
                '<button class="motion-up" data-motion-btn aria-describedby="step-label motion-distance" aria-label="Y+" onclick="Deneb.jog(\'Y\', 1)">&#9650;</button>' +
                '<button class="motion-left" data-motion-btn aria-describedby="step-label motion-distance" aria-label="X−" onclick="Deneb.jog(\'X\', -1)">&#9664;</button>' +
                '<button class="btn-primary motion-home" data-motion-btn onclick="Deneb.home()" data-i18n="web.control.home">Home</button>' +
                '<button class="motion-right" data-motion-btn aria-describedby="step-label motion-distance" aria-label="X+" onclick="Deneb.jog(\'X\', 1)">&#9654;</button>' +
                '<button class="motion-down" data-motion-btn aria-describedby="step-label motion-distance" aria-label="Y−" onclick="Deneb.jog(\'Y\', -1)">&#9660;</button>' +
                '</div>' +
                '<div class="motion-side">' +
                '<div class="motion-axis-group">' +
                '<div class="motion-axis-label">Z</div>' +
                '<div class="control-group motion-vertical">' +
                '<button data-motion-btn aria-describedby="step-label motion-distance" aria-label="Z−" onclick="Deneb.jog(\'Z\', -1)">&#9650;</button>' +
                '<button data-motion-btn aria-describedby="step-label motion-distance" aria-label="Z+" onclick="Deneb.jog(\'Z\', 1)">&#9660;</button>' +
                '<button data-motion-btn onclick="Deneb.zHome()" data-i18n="web.control.z_home">Z Home</button>' +
                '</div></div>' +
                '<div class="motion-axis-group">' +
                '<div class="motion-axis-label" id="plate-label" data-i18n="web.control.build_plate">Build Plate</div>' +
                '<div class="control-group motion-vertical">' +
                '<button data-motion-btn id="plate-up" aria-labelledby="plate-label plate-up" onclick="Deneb.bedUp()" data-i18n="web.control.bed_up">Up</button>' +
                '<button data-motion-btn id="plate-down" aria-labelledby="plate-label plate-down" onclick="Deneb.bedDown()" data-i18n="web.control.bed_down">Down</button>' +
                '</div></div>' +
                '</div></div>' +
                '<div class="motion-toolbar">' +
                '<div class="motion-step-row">' +
                '<label id="step-label" for="motion-step-input" data-i18n="web.control.step_input">Step (mm)</label>' +
                '<span id="motion-distance" hidden></span>' +
                '<input class="input motion-step-input" id="motion-step-input" type="text" inputmode="numeric" value="10" aria-describedby="motion-distance" onblur="Deneb.motion.setStepFromInput()">' +
                '</div>' +
                '<div class="motion-presets">' +
                '<button type="button" data-motion-step="1" id="step-1" aria-labelledby="step-label step-1" onclick="Deneb.setMotionStep(1)">1</button>' +
                '<button type="button" data-motion-step="10" id="step-10" aria-labelledby="step-label step-10" onclick="Deneb.setMotionStep(10)">10</button>' +
                '<button type="button" data-motion-step="50" id="step-50" aria-labelledby="step-label step-50" onclick="Deneb.setMotionStep(50)">50</button>' +
                '</div>' +
                '<div class="motion-position">' +
                '<span>X <strong id="motion-pos-x">--</strong></span>' +
                '<span>Y <strong id="motion-pos-y">--</strong></span>' +
                '<span>Z <strong id="motion-pos-z">--</strong></span>' +
                '</div></div>' +
                (Deneb.network ? Deneb.network.jogControls() : '') +
                '<div class="motion-note" id="motion-note" role="status"></div>' +
                '<div id="motion-result" role="status"></div>' +
                '</div>';
        },

        settings: function() {
            return '<h1 data-i18n="web.nav.settings">Settings</h1>' +
                '<div class="card">' +
                '<h2 class="card-title" data-i18n="web.settings.auth">Authentication</h2>' +
                '<div class="toggle">' +
                '<span id="auth-label" data-i18n="web.settings.require_auth">Require password</span>' +
                '<button id="auth-toggle" disabled aria-pressed="false" aria-labelledby="auth-label" onclick="Deneb.toggleAuth()"></button>' +
                '</div>' +
                '<button id="settings-retry" hidden onclick="Deneb.loadSettings()" data-i18n="web.settings.retry">Settings unavailable. Retry</button>' +
                '<label id="pair-label" hidden><span data-i18n="web.setup.pair">Pairing code (on the printer: Settings \u2192 Access and storage \u2192 Web UI pairing code)</span>' +
                '<input type="password" class="input" id="pair-code" autocomplete="off" maxlength="24"></label>' +
                '<label for="new-password" data-i18n="web.settings.new_password">New Password</label>' +
                '<input type="password" class="input" id="new-password" autocomplete="new-password">' +
                '<button class="btn-primary btn-block" onclick="Deneb.changePassword()" data-i18n="web.settings.change_password">Change Password</button>' +
                '<p id="auth-result" role="status"></p>' +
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
                '<h2 class="card-title">SSH</h2>' +
                '<div class="toggle">' +
                '<span id="ssh-label" data-i18n="web.ssh.allow">Allow SSH logins</span>' +
                '<button id="ssh-toggle" disabled aria-pressed="false" aria-labelledby="ssh-label" onclick="Deneb.saveSSH(false)"></button>' +
                '</div>' +
                '<p data-i18n="web.ssh.warning">Use a trusted network. Change the public root password (deneb) before enabling SSH.</p>' +
                '<label for="ssh-password" data-i18n="web.ssh.password">New root password</label>' +
                '<input type="password" class="input" id="ssh-password" autocomplete="new-password" maxlength="63">' +
                '<label for="ssh-confirm" data-i18n="web.setup.confirm">Confirm password</label>' +
                '<input type="password" class="input" id="ssh-confirm" autocomplete="new-password" maxlength="63">' +
                '<label id="ssh-pair-label" hidden><span data-i18n="web.setup.pair">Pairing code (on the printer: Settings \u2192 Access and storage \u2192 Web UI pairing code)</span>' +
                '<input type="password" class="input" id="ssh-pair" autocomplete="off" maxlength="24"></label>' +
                '<button id="ssh-save" class="btn-primary btn-block" disabled onclick="Deneb.saveSSH(true)" data-i18n="web.ssh.change">Change root password</button>' +
                '<p id="ssh-result" role="status"></p></section>' +
                '<section class="card" id="sd-card" hidden><h2 class="card-title">microSD</h2>' +
                '<p id="sd-problem" hidden></p>' +
                '<p class="error" data-i18n="web.sd.warning">Reformatting erases the whole card: print files, print history, material catalog, logs and all your other files on it.</p>' +
                '<p data-i18n="web.sd.preview">Preview only (data / logs)</p>' +
                '<output id="sd-preview"></output>' +
                '<button id="sd-format" class="btn-warn btn-block" disabled onclick="Deneb.formatCard()" data-i18n="web.sd.format">Reformat microSD</button>' +
                '<p id="sd-result" role="status"></p></section>' +
                '<section class="card" id="restart-card" hidden>' +
                '<p data-i18n="web.restart.ready">Finish all work and wait for the nozzle and bed to cool below 50 °C.</p>' +
                '<button class="btn-warn btn-block" id="restart-button" disabled onclick="Deneb.restartPrinter()" data-i18n="web.restart.button">Restart printer</button>' +
                '<p id="restart-result" role="status"></p></section>' +
                '<section class="card" id="firmware-card" hidden>' +
                '<h2 class="card-title" data-i18n="web.firmware.title">USB firmware check</h2>' +
                '<strong id="firmware-build"></strong>' +
                '<p data-i18n="web.firmware.info">Place files at the top of a FAT USB drive. This check installs nothing.</p>' +
                '<button id="firmware-scan" class="btn-primary btn-block" onclick="Deneb.scanFirmware()" data-i18n="web.firmware.scan">Scan USB</button>' +
                '<div id="firmware-result" role="status" aria-atomic="true"></div>' +
                '<a href="#/jobs" data-i18n="web.notice.title">Printer notices</a></section>' +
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
                '<h2 class="card-title" data-i18n="web.about.title">About Deneb</h2>' +
                '<dl class="about-info">' +
                '<dt data-i18n="web.about.version">Version</dt><dd><span id="about-version">--</span><div id="about-platform"></div></dd>' +
                '<dt data-i18n="web.about.printer">Target printer</dt><dd>Ultimaker 2+ Connect</dd>' +
                '<dt data-i18n="web.about.api">API</dt><dd>UltiMaker REST API v1</dd>' +
                '<dt data-i18n="web.about.license">License</dt><dd>MPL-2.0' +
                '<div><a id="about-legal" href="legal/" data-i18n="web.about.notices" hidden>License files and source offer</a></div></dd>' +
                '</dl></div>' +
                '<section class="card">' +
                '<h2 class="card-title" data-i18n="web.about.controller">Motion controller</h2>' +
                '<dl class="about-info">' +
                '<dt data-i18n="web.about.identity">M115 reply</dt><dd id="about-identity">--</dd>' +
                '<dt data-i18n="web.about.firmware">Firmware</dt><dd id="about-firmware">--</dd>' +
                '<dt data-i18n="web.about.machine">Machine type</dt><dd id="about-machine">--</dd>' +
                '<dt data-i18n="web.about.pcb">PCB ID</dt><dd id="about-pcb">--</dd>' +
                '</dl></section>';
        },

        login: function() {
            return '<form class="card setup-page" onsubmit="event.preventDefault(); Deneb.signIn()">' +
                '<h1 data-i18n="web.login.submit">Sign in</h1>' +
                '<label for="login-password" data-i18n="web.login.password">Web password</label>' +
                '<input type="password" class="input" id="login-password" required autocomplete="current-password" aria-describedby="login-wait">' +
                '<div role="status" id="login-status"></div>' +
                '<div role="timer" id="login-wait"></div>' +
                '<button type="submit" id="login-submit" class="btn-primary btn-block" data-i18n="web.login.submit">Sign in</button>' +
                '</form>';
        },

        setup: function() {
            return '<div class="card setup-page">' +
                '<h1 data-i18n="web.setup.subtitle">Set up access to your printer\'s web interface</h1>' +
                '<label id="pair-label" hidden><span data-i18n="web.setup.pair">Pairing code (on the printer: Settings \u2192 Access and storage \u2192 Web UI pairing code)</span>' +
                '<input type="password" class="input" id="pair-code" autocomplete="off" maxlength="24"></label>' +
                '<label for="setup-password" data-i18n="web.setup.password">Choose a password</label>' +
                '<input type="password" class="input" id="setup-password" autocomplete="new-password">' +
                '<label for="setup-confirm" data-i18n="web.setup.confirm">Confirm password</label>' +
                '<input type="password" class="input" id="setup-confirm" autocomplete="new-password">' +
                '<button class="btn-primary btn-block" onclick="Deneb.setup(true)" data-i18n="web.setup.save">Save &amp; Continue</button>' +
                '<button class="btn-block" onclick="Deneb.setup(false)" data-i18n="web.setup.skip">Skip (Open Access)</button>' +
                '</div>';
        }
    }
};
