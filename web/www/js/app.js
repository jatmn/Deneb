/**
 * SPDX-License-Identifier: MPL-2.0
 * Deneb Web UI - Main application
 */

var Deneb = Deneb || {};

Deneb.motion = {
    stepValue: 10,

    currentStep: function() {
        return this.stepValue;
    },

    normalizeStep: function(value) {
        var text = String(value == null ? '' : value).trim();
        if (!/^[0-9]+$/.test(text)) return null;
        var parsed = parseInt(text, 10);
        if (parsed < 1 || parsed > 50) return null;
        return parsed;
    },

    setStep: function(value, silent) {
        var normalized = this.normalizeStep(value);
        if (normalized === null) {
            if (!silent) {
                this.alert = Deneb.ui.showError(Deneb.i18n.t('web.control.step_invalid') || 'Enter a whole number from 1 to 50 mm.');
            }
            Deneb.ui.updateMotionState();
            return false;
        }
        this.stepValue = normalized;
        Deneb.ui.updateMotionState();
        return true;
    },

    /* Pressing a jog button leaves the field first, so both refuse the same
     * step. The error of the first is enough and stays for the press. */
    setStepFromInput: function(pressed) {
        var input = document.getElementById('motion-step-input');
        if (!input) return true;
        var shown = !!pressed && !!this.alert && this.alert === Deneb.ui.error;
        var accepted = this.setStep(input.value, shown);
        if (shown && !accepted) Deneb.ui.newError = true;
        if (pressed) this.alert = null;
        return accepted;
    }
};

// Reconcile queued jobs on a change of phase or reconnect. Temperature
// and progress events must not cause a stream of history reads.
Deneb.jobPhase = function(data) {
    if (!data || !data.connected || data.serviceUnavailable || !data.status || data.status === 'offline')
        return 'offline';
    if (data.has_error || data.status === 'error') return 'error';
    return data.native_active || data.is_printing || data.is_paused ? 'active' : 'idle';
};

Deneb.liveStatus = function(data) {
    // A detached card writer may finish after the first terminal snapshot.
    var historyChanged = data && Deneb.ui.lastStatus &&
        typeof data.history_revision === 'number' &&
        data.history_revision !== Deneb.ui.lastStatus.history_revision;
    var previous = Deneb.jobPhase(Deneb.ui.lastStatus);
    var ack = Deneb.fileAck;
    if (ack && !ack.pending && Deneb.jobPhase(data) !== 'offline') {
        if (data.file_refusal_id === ack.id) ack.fresh = true;
        else Deneb.fileAck = null;
    }
    Deneb.ui.updateStatus(data);
    if (Deneb.ui.currentPage !== 'jobs') return;
    var phase = Deneb.jobPhase(data);
    if (phase !== 'offline' && (phase !== previous || historyChanged)) Deneb.readJobs(Deneb.ui.lastStatus);
};

Deneb.init = function() {
    /* Load locale */
    Deneb.i18n.load();

    document.addEventListener('click', function() { Deneb.ui.newError = false; }, true);
    document.addEventListener('click', function(event) {
        var control = event.target.closest('a, button');
        if (control) Deneb.ui.clearError(control);
    });

    // Translated links and live status can wrap the sticky header. Leave
    // room for the focus outline even when rotating with a control focused.
    if (window.ResizeObserver && CSS.supports('selector(:focus-visible)')) {
        var header = document.querySelector('header');
        var notice = document.getElementById('error-notice');
        var revealControl = function() {
            var el = document.activeElement;
            if (el && el.matches('main :focus-visible, #connection-help :focus-visible'))
                el.scrollIntoView({block: 'nearest', inline: 'nearest'});
        };
        var resized = new ResizeObserver(function() {
            var style = document.documentElement.style;
            style.scrollPaddingTop = (header.offsetHeight + 5) + 'px';
            style.scrollPaddingBottom = (notice.offsetHeight + 5) + 'px';
            revealControl();
        });
        resized.observe(header);
        resized.observe(notice);
        document.addEventListener('focusin', revealControl);
    }

    Deneb.ramPreview = document.body.hasAttribute('data-ram-preview');
    if (Deneb.ramPreview) {
        document.querySelectorAll('nav a').forEach(function(link) {
            if (link.dataset.page !== 'status' && link.dataset.page !== 'about') link.remove();
        });
    }
    /* Check if setup is needed */
    Deneb.api.get('/deneb/version').then(function(data) {
        if (!Deneb.ramPreview && !data.setup_complete) {
            window.location.hash = '#/setup';
        }
    }).catch(function() {});

    Deneb.api.onStatus(function(data) {
        Deneb.liveStatus(data);
    });

    /* Router */
    window.addEventListener('hashchange', Deneb.route);
    Deneb.route();

    // A browser can freeze timers or restore a cached page. Release the
    // stream before suspension and wait for a fresh reading on return.
    function watchStatus(event) {
        var hidden = !!document.hidden || !!(event && event.type === 'pagehide');
        if (Deneb.api.statusHidden === hidden) return;
        Deneb.api.statusHidden = hidden;
        if (hidden) {
            Deneb.api.retireStatus();
        } else {
            Deneb.api.connectSSE();
            Deneb.api.pollStatus();
        }
    }
    document.addEventListener('visibilitychange', watchStatus);
    window.addEventListener('pagehide', watchStatus);
    window.addEventListener('pageshow', watchStatus);
    watchStatus();
};

Deneb.route = function() {
    var hash = window.location.hash || '#/status';
    var page = hash.replace('#/', '') || 'status';
    if (!Object.prototype.hasOwnProperty.call(Deneb.ui.pages, page) ||
        (Deneb.ramPreview && page !== 'about')) page = 'status';
    if (Deneb.ui.pages[page]) {
        Deneb.ui.showPage(page);
        /* Load page-specific data */
        if (page === 'setup') {
            Deneb.api.get('/deneb/version').then(function(data) {
                if (Deneb.ui.currentPage === 'setup') Deneb.showPairing(data);
            });
        }
        if (page === 'about') Deneb.loadAbout();
        if (page === 'settings') Deneb.loadSettings();
        if (page === 'control' && Deneb.network) Deneb.network.showJog();
        if (page === 'jobs') Deneb.loadJobs();
    }
};

Deneb.loadAbout = function() {
    Deneb.api.get('/deneb/version').then(function(data) {
        var el = document.getElementById('about-version');
        if (el) el.textContent = (Deneb.ramPreview ? 'Deneb RAM  ' : '') + (data.deneb_version || '--');
        var platform = document.getElementById('about-platform');
        if (platform) platform.textContent = data.image_platform || '';
    });
    // Only an image build carries the notices. Without them, show no link.
    fetch('legal/', {credentials: 'omit'}).then(function(reply) {
        var link = document.getElementById('about-legal');
        if (link) link.hidden = !reply.ok;
    }).catch(function() {});
};

Deneb.showPairing = function(data) {
    var label = document.getElementById('pair-label');
    if (label) label.hidden = !data.pairing_required;
};

Deneb.showStorageSettings = function(state) {
    var card = document.getElementById('sd-card');
    card.refreshPending = false;
    card.hidden = false;
    var problem = document.getElementById('sd-problem');
    problem.hidden = !state.card_problem || Deneb.formattingCard === true;
    var advice = state.card_problem ? Deneb.ui.cardAdviceKey(state.card_problem) : '';
    // The attribute translates it again after a language switch on this page.
    if (advice) problem.setAttribute('data-i18n', advice);
    problem.textContent = advice && Deneb.i18n.t(advice);
    document.getElementById('sd-preview').textContent = state.data_mib > 0 ?
        state.data_mib + ' MiB / ' + state.logs_mib + ' MiB' : Deneb.i18n.t('web.sd.unavailable');
    var format = document.getElementById('sd-format');
    format.disabled = state.format !== true || Deneb.formattingCard === true;
    if (state.format !== true)
        document.getElementById('sd-result').textContent =
            Deneb.i18n.t('web.sd.disabled', 'Formatting is not available in this build.');
};

Deneb.settingsRead = 0;
Deneb.loadSettings = function() {
    var toggle = document.getElementById('auth-toggle');
    if (!toggle || Deneb.savingAccess) return;
    var read = ++Deneb.settingsRead;
    var retry = document.getElementById('settings-retry');
    toggle.disabled = true;
    retry.hidden = true;
    var ssh = document.getElementById('ssh-card');
    var sound = document.getElementById('sound-card');
    if (sound) sound.hidden = true;
    var policy = document.getElementById('policy-card');
    if (policy) policy.hidden = true;
    var restart = document.getElementById('restart-card');
    if (restart) restart.hidden = true;
    var release = document.getElementById('release-card');
    if (release) release.hidden = true;
    var firmware = document.getElementById('firmware-card');
    if (firmware) {
        if (firmware.scan) firmware.scan.abort();
        firmware.hidden = true;
        document.getElementById('firmware-result').textContent = '';
    }
    if (Deneb.network) Deneb.network.show(false);
    if (ssh) {
        ssh.hidden = true;
        document.getElementById('sd-card').hidden = true;
    }
    function current() {
        return read === Deneb.settingsRead && toggle === document.getElementById('auth-toggle');
    }
    return Deneb.api.get('/deneb/config').then(function(data) {
        if (!current()) return;
        if (!data || typeof data.auth_enabled !== 'boolean') {
            retry.hidden = false;
            return;
        }
        Deneb.showPairing(data);
        toggle.setAttribute('aria-pressed', String(data.auth_enabled));
        toggle.disabled = false;
        if (!ssh || !data.image_admin || window.location.protocol !== 'https:') return;
        if (Deneb.network) Deneb.network.show(true);
        if (release) release.hidden = data.release_check !== true;
        if (firmware && data.image_admin === true && (data.usb_updates === true || data.usb_versions === true)) {
            firmware.versions = data.usb_versions === true;
            firmware.hidden = false;
            var build = document.getElementById('firmware-build');
            build.textContent = '';
            var controller = new window.AbortController();
            var timer = window.setTimeout(function() { controller.abort(); }, 8000);
            Deneb.api.get('/deneb/version', controller.signal).then(function(version) {
                if (!current() || typeof version.deneb_version !== 'string') return;
                build.textContent = 'Deneb ' + version.deneb_version +
                    (typeof version.image_platform === 'string' ? ' · ' + version.image_platform : '');
            }).catch(function() {}).finally(function() { window.clearTimeout(timer); });
        }
        return Deneb.api.get('/deneb/admin').then(function(state) {
            if (!current()) return;
            if (sound && typeof state.touch_sound === 'boolean') {
                var buttonSound = document.getElementById('sound-toggle');
                buttonSound.setAttribute('aria-pressed', String(state.touch_sound));
                buttonSound.setAttribute('aria-disabled', 'false');
                buttonSound.disabled = false;
                sound.hidden = false;
            } else if (state.touch_sound === null) {
                retry.hidden = false;
            }
            if (policy && typeof state.reject_job_warnings === 'boolean') {
                var policyButton = document.getElementById('policy-toggle');
                policyButton.setAttribute('aria-pressed', String(state.reject_job_warnings));
                policyButton.setAttribute('aria-disabled', 'false');
                policyButton.disabled = false;
                policy.hidden = false;
            } else if (state.reject_job_warnings === null) {
                retry.hidden = false;
            }
            if (restart && state.restart === true) {
                restart.hidden = false;
                Deneb.updateRestart();
            }
            Deneb.showStorageSettings(state);
            if (typeof state.ssh !== 'boolean') {
                retry.hidden = false;
                return;
            }
            var button = document.getElementById('ssh-toggle');
            button.setAttribute('aria-pressed', String(state.ssh));
            button.disabled = Deneb.savingAccess;
            document.getElementById('ssh-save').disabled = Deneb.savingAccess;
            document.getElementById('ssh-pair-label').hidden = !data.pairing_required;
            ssh.hidden = false;
        });
    }).catch(function() {
        if (current()) retry.hidden = false;
    });
};

/* One explicit read of the drive in the printer. A new Settings view or
 * capability refresh must never inherit a previous drive's verdicts. */
Deneb.scanFirmware = function() {
    var card = document.getElementById('firmware-card');
    var button = document.getElementById('firmware-scan');
    var result = document.getElementById('firmware-result');
    var read = Deneb.settingsRead;
    function current() {
        return card && !card.hidden && read === Deneb.settingsRead &&
            card === document.getElementById('firmware-card');
    }
    if (!current() || card.scan || window.location.protocol !== 'https:') return;
    function line(key, count) {
        var row = document.createElement('p');
        if (key === 'web.firmware.stock' || key === 'web.firmware.older') row.className = 'error';
        if (count) row.textContent = count + ' × ';
        var label = document.createElement('span');
        label.setAttribute('data-i18n', key);
        label.textContent = Deneb.i18n.t(key);
        row.appendChild(label);
        result.appendChild(row);
    }
    button.setAttribute('aria-disabled', 'true');
    result.textContent = '';
    line('web.firmware.scanning');
    var controller = new window.AbortController();
    card.scan = controller;
    var timer = window.setTimeout(function() { controller.abort(); }, 28000);
    var versions = card.versions;
    return Deneb.api.post('/deneb/admin/usb', versions ? 'versions' : 'updates', controller.signal).then(function(report) {
        if (!current()) return;
        var keys = ['stock', 'signed', 'bad_signature', 'wrong_board', 'raw', 'legacy'];
        var groups = versions ? ['older', 'same', 'newer', 'unordered'] : [];
        if (!report || Object.keys(report).length !== keys.length + groups.length) throw Error();
        function sum(count, key) {
            if (!Number.isInteger(report[key]) || report[key] < 0 || report[key] > 128) throw Error();
            return count + report[key];
        }
        var total = keys.reduce(sum, 0);
        if (versions && groups.reduce(sum, 0) !== report.signed) throw Error();
        if (total > 128 || controller.signal.aborted) throw Error();
        result.textContent = '';
        keys.forEach(function(key) {
            if (!report[key]) return;
            if (versions && key === 'signed') {
                groups.forEach(function(group) {
                    if (report[group]) line('web.firmware.' + group, report[group]);
                });
            } else line('web.firmware.' + key, report[key]);
        });
        line(total ? 'web.firmware.review' : 'web.firmware.empty');
    }).catch(function(error) {
        if (!current()) return;
        result.textContent = '';
        if (error && error.rejected && error.reason === 'absent') line('web.usb.absent');
        else if (error && error.rejected && error.reason === 'busy') line('web.firmware.busy');
        else line('web.firmware.failed');
    }).finally(function() {
        window.clearTimeout(timer);
        card.scan = null;
        button.setAttribute('aria-disabled', 'false');
    });
};

Deneb.restartReady = function() {
    var data = Deneb.ui.lastStatus;
    if (!data || data.connected !== true || data.status !== 'idle' ||
            data.manual_action_allowed !== true || data.native_active || data.has_error ||
            data.is_printing || data.is_paused || data.serviceUnavailable) return false;
    // Readings are rounded for display. The print service checks cold at both steps.
    function heaterOff(sensor, component) {
        var reading = component && component.temperature;
        var current = reading ? reading.current : data[sensor + '_temp_cur'];
        var target = reading ? reading.target : data[sensor + '_temp_set'];
        return !data[sensor + '_temp_missing'] && Number.isFinite(current) && target === 0;
    }
    var head = data.heads && data.heads[0];
    var extruder = head && head.extruders && head.extruders[0];
    return heaterOff('nozzle', extruder && extruder.hotend) && heaterOff('bed', data.bed);
};

Deneb.updateRestart = function() {
    var button = document.getElementById('restart-button');
    if (!button) return;
    button.disabled = !!Deneb.restartBusy || !!Deneb.restartSent || !Deneb.restartReady();
    if (Deneb.restartMessage)
        Deneb.ui.readout('restart-result', Deneb.i18n.t(Deneb.restartMessage));
};

Deneb.restartPrinter = function() {
    var card = document.getElementById('restart-card');
    var route = '/deneb/admin/restart';
    var read = Deneb.settingsRead;
    function ready() {
        return card && !card.hidden && card === document.getElementById('restart-card') &&
            window.location.protocol === 'https:' && Deneb.ui.currentPage === 'settings' &&
            window.location.hash === '#/settings' && read === Deneb.settingsRead &&
            !Deneb.savingAccess && Deneb.restartReady();
    }
    if (Deneb.restartBusy || Deneb.restartSent || !ready()) return;
    function send(method, body) {
        var controller = new window.AbortController();
        var timer = window.setTimeout(function() { controller.abort(); }, 10000);
        return Deneb.api.request(method, route, body, controller.signal)
            .finally(function() { window.clearTimeout(timer); });
    }
    Deneb.restartBusy = true;
    Deneb.restartMessage = 'web.restart.check';
    Deneb.updateRestart();
    return send('POST', 'prepare').then(function(offer) {
        var start = performance.now();
        function valid() {
            var elapsed = performance.now() - start;
            return ready() && offer && typeof offer.confirm === 'string' &&
                /^[0-9a-f]{32}$/.test(offer.confirm) && Number.isFinite(offer.expires) &&
                elapsed >= 0 && elapsed < offer.expires * 1000;
        }
        if (!valid()) throw new Error();
        if (!confirm(Deneb.i18n.t('web.restart.confirm', 'Restart the printer now? All connections will close.'))) {
            Deneb.restartMessage = 'web.restart.cancelled';
            return;
        }
        if (!valid()) throw new Error();
        Deneb.restartSent = true;
        return send('PUT', offer.confirm).then(function(result) {
            if (!result || result.accepted !== true) throw new Error();
            Deneb.restartMessage = 'web.restart.accepted';
        });
    }).catch(function(error) {
        if (error && (error.rejected || error.outcome === 'expired')) Deneb.restartSent = false;
        Deneb.restartMessage = Deneb.restartSent ? 'web.restart.unknown' : 'web.restart.refused';
    }).finally(function() {
        Deneb.restartBusy = false;
        Deneb.updateRestart();
    });
};

Deneb.saveTouchSound = function() {
    return Deneb.savePreference('sound', 'touch-sound', 'touch_sound');
};

Deneb.saveJobPolicy = function() {
    return Deneb.savePreference('policy', 'reject-job-warnings', 'reject_job_warnings');
};

Deneb.savePreference = function(id, route, field) {
    var card = document.getElementById(id + '-card');
    var toggle = document.getElementById(id + '-toggle');
    if (!card || card.hidden || !toggle || toggle.disabled || Deneb.savingAccess ||
            toggle.getAttribute('aria-disabled') === 'true' ||
            window.location.protocol !== 'https:') return;
    var result = document.getElementById(id + '-result');
    var enabled = toggle.getAttribute('aria-pressed') !== 'true';
    if (!enabled && id === 'policy' && !confirm(Deneb.i18n.t('web.policy.confirm'))) return;
    var controller = new window.AbortController();
    var timer = window.setTimeout(function() { controller.abort(); }, 10000);
    // Keep the switch focusable and leave unrelated Settings reads in flight.
    Deneb.savingAccess = true;
    toggle.setAttribute('aria-disabled', 'true');
    result.textContent = Deneb.i18n.t('web.files.busy');
    result.scrollIntoView({block: 'nearest'});
    var outcome;
    return Deneb.api.put('/deneb/admin/' + route, enabled ? 'on' : 'off', controller.signal).then(function(data) {
        if (!data || data.saved !== true || data[field] !== enabled) throw Error();
        outcome = 'web.ssh.saved';
    }).catch(function(error) {
        outcome = error && error.rejected ? 'web.settings.retry' : 'web.ssh.unknown';
    }).finally(function() {
        window.clearTimeout(timer);
        if (card !== document.getElementById(id + '-card')) return;
        // Refresh only this switch. Hiding adjacent cards during a full
        // reload can scroll the focused switch and its result off screen.
        return readSettings().then(function(state) {
            if (!state || typeof state[field] !== 'boolean') throw Error();
            toggle.setAttribute('aria-pressed', String(state[field]));
            toggle.setAttribute('aria-disabled', 'false');
            // The touchscreen or another browser may change it before the read.
            if (outcome === 'web.ssh.saved' && state[field] !== enabled) outcome = 'web.settings.changed';
            result.textContent = Deneb.i18n.t(outcome);
        }).catch(function() {
            // Nothing is confirmed. Retry shows the switch with no stale result.
            result.textContent = '';
            if (card !== document.getElementById(id + '-card')) return;
            card.hidden = true;
            document.getElementById('settings-retry').hidden = false;
        });
    }).finally(function() {
        Deneb.savingAccess = false;
        if (card !== document.getElementById(id + '-card')) return Deneb.loadSettings();
        // A format may have finished after the preference read began.
        // Only a new snapshot can confirm the capacity and format action.
        var sd = document.getElementById('sd-card');
        if (!sd || !sd.refreshPending) return;
        sd.refreshPending = false;
        var generation = Deneb.settingsRead;
        function current() {
            return generation === Deneb.settingsRead && sd === document.getElementById('sd-card');
        }
        return readSettings().then(function(state) {
            if (!state || typeof state.format !== 'boolean') throw Error();
            if (current()) Deneb.showStorageSettings(state);
        }).catch(function() {
            if (current()) document.getElementById('settings-retry').hidden = false;
        });
    });

    function readSettings() {
        var read = new window.AbortController();
        var deadline = window.setTimeout(function() { read.abort(); }, 10000);
        return Deneb.api.get('/deneb/admin', read.signal)
            .finally(function() { window.clearTimeout(deadline); });
    }
};

/* The touchscreen shows the code in groups of four. */
Deneb.pairingCode = function(input) {
    return input.value.replace(/\s/g, '');
};

Deneb.saveSSH = function(changePassword) {
    var card = document.getElementById('ssh-card');
    if (!card || card.hidden || Deneb.savingAccess || window.location.protocol !== 'https:') return;
    var toggle = document.getElementById('ssh-toggle');
    var save = document.getElementById('ssh-save');
    if (toggle.disabled || save.disabled) return;
    var result = document.getElementById('ssh-result');
    var value = toggle.getAttribute('aria-pressed') === 'true' ? 'off' : 'on';
    if (changePassword) {
        var password = document.getElementById('ssh-password');
        var check = document.getElementById('ssh-confirm');
        var code = document.getElementById('ssh-pair');
        if (!/^[ -~]{8,63}$/.test(password.value) || !password.value.trim() ||
                check.value !== password.value) {
            result.textContent = Deneb.i18n.t('web.ssh.invalid');
            return;
        }
        value = (document.getElementById('ssh-pair-label').hidden ? '' : Deneb.pairingCode(code)) + '\n' + password.value;
        password.value = check.value = code.value = '';
    }
    result.textContent = '';
    Deneb.savingAccess = true;
    Deneb.settingsRead++;
    toggle.disabled = save.disabled = document.getElementById('auth-toggle').disabled = true;
    return Deneb.api.put('/deneb/admin/' + (changePassword ? 'password' : 'ssh'), value).then(function(data) {
        if (!data || data.saved !== true) throw Error();
        result.textContent = Deneb.i18n.t('web.ssh.saved');
    }).catch(function(error) {
        var message = error && error.rejected ? 'web.settings.retry' : 'web.ssh.unknown';
        if (changePassword && error && error.pairingConsumed) message = 'web.ssh.new_pair';
        result.textContent = Deneb.i18n.t(message);
        Deneb.ui.showError(result.textContent);
    }).finally(function() {
        Deneb.savingAccess = false;
        return Deneb.loadSettings();
    });
};

/* Two requests: the printer returns a single-use confirmation for the
 * card it found, and only that confirmation, sent after the user agrees,
 * formats it. The printer refuses during a print, upload or Stop. */
Deneb.formatCard = function() {
    var card = document.getElementById('sd-card');
    var button = document.getElementById('sd-format');
    var result = document.getElementById('sd-result');
    if (!card || card.hidden || !button || button.disabled || Deneb.formattingCard ||
            window.location.protocol !== 'https:') return;
    var t = function(key, text) { return Deneb.i18n.t(key, text); };
    Deneb.formattingCard = true;
    /* It may say to switch the printer off. A new reading follows the format. */
    document.getElementById('sd-problem').hidden = true;
    button.disabled = true;
    result.textContent = '';
    return Deneb.api.post('/deneb/admin/format', 'prepare').then(function(offer) {
        if (!offer || typeof offer.confirm !== 'string' || !/^[0-9a-f]{32}$/.test(offer.confirm))
            throw Object.assign(new Error(), {rejected: true});
        var question = t('web.sd.confirm', 'Erase the whole microSD card? Print files, print history, ' +
            'material catalog, logs and all your other files on it are lost.') + '\n' +
            Number(offer.data_mib) + ' MiB / ' + Number(offer.logs_mib) + ' MiB';
        if (!confirm(question)) {
            result.textContent = t('web.sd.cancelled', 'Nothing was erased.');
            return;
        }
        result.textContent = t('web.sd.running', 'Formatting. Do not switch off the printer.');
        return Deneb.api.put('/deneb/admin/format', offer.confirm).then(function(data) {
            if (!data || data.formatted !== true) throw new Error();
            result.textContent = t('web.sd.done', 'Card formatted and ready.');
        });
    }).catch(function(error) {
        result.textContent = error && error.outcome === 'expired' ?
            t('web.sd.expired', 'The confirmation expired. Nothing was erased. Start again.') :
            error && error.rejected ?
            t('web.sd.busy', 'Cannot format now. Check the card and finish any print, upload or Stop.') :
            t('web.sd.failed', 'Formatting failed. Format again or use another card.');
        Deneb.ui.showError(result.textContent);
    }).finally(function() {
        Deneb.formattingCard = false;
        var storage = document.getElementById('sd-card');
        if (Deneb.savingAccess && storage) storage.refreshPending = true;
        return Deneb.loadSettings();
    });
};

// The identifier is opaque. A JavaScript number cannot represent every uint64.
Deneb.displayedRefusal = function() {
    var s = Deneb.ui.lastStatus;
    var fault = document.getElementById('jobs-fault');
    var detail = document.getElementById('jobs-fault-detail');
    if (Deneb.ramPreview || Deneb.ui.currentPage !== 'jobs' || window.location.hash !== '#/jobs' ||
            window.location.protocol !== 'https:' || !window.AbortController ||
            !fault || fault.hidden || !detail || !detail.textContent.trim() ||
            !s || s.connected !== true || s.serviceUnavailable || s.status !== 'error' ||
            s.has_error !== true || s.native_active !== false || s.is_printing !== false ||
            s.is_paused !== false || s.native_stop_allowed || !s.diagnostics ||
            s.diagnostics.error_detail !== detail.textContent ||
            (s.diagnostics.error_key && s.diagnostics.error_key !== 'command_fault') ||
            (s.diagnostics.error_category && s.diagnostics.error_category !== 'command')) return '';
    var id = s.file_refusal_id;
    return typeof id === 'string' && /^[1-9][0-9]{0,19}$/.test(id) &&
        (id.length < 20 || id <= '18446744073709551615') ? id : '';
};

Deneb.ackFileRefusal = function(button) {
    var box = document.getElementById('jobs-refusal');
    var id = Deneb.displayedRefusal();
    if (!id || document.hidden || !box || box.firstChild !== button || button.disabled ||
            button.refusal !== id || button.detail !== Deneb.ui.lastStatus.diagnostics.error_detail ||
            (Deneb.fileAck && Deneb.fileAck.pending)) return;
    var ack = Deneb.fileAck = {id: id, pending: true, result: 'web.files.busy'};
    Deneb.ui.showFileRefusal();
    var controller = new window.AbortController();
    var timer = window.setTimeout(function() { controller.abort(); }, 10000);
    return Deneb.api.post('/deneb/admin/ack-file-refusal', id, controller.signal).then(function(reply) {
        if (controller.signal.aborted || !reply || reply.acknowledged !== true ||
                Object.keys(reply).length !== 1) throw new Error();
        ack.result = 'web.jobs.ack_sent';
    }).catch(function(error) {
        ack.result = error && (error.rejected || error.outcome === 'stale') ?
            'web.jobs.ack_rejected' : 'web.jobs.ack_unknown';
    }).finally(function() {
        window.clearTimeout(timer);
        ack.pending = false;
        Deneb.ui.showFileRefusal();
        if (Deneb.displayedRefusal() === id) Deneb.api.pollStatus();
    });
};

Deneb.loadJobs = function() {
    var snapshot = Deneb.ui.lastStatus;
    // An unchanged stream may only send pings. Refresh Jobs can request
    // another snapshot after a lost reply, never another acknowledgment.
    var ack = Deneb.fileAck;
    if (ack && !ack.pending && !ack.fresh && Deneb.displayedRefusal() === ack.id) {
        if (Deneb.api.sseHasSnapshot) Deneb.api.connectSSE();
        Deneb.api.pollStatus();
    }
    if (Deneb.network) Deneb.network.loadUpload();
    Deneb.readJobs(snapshot);
};

Deneb.readJobs = function(snapshot) {
    // A refresh during a read needs a later snapshot. Never let replies
    // arrive out of order and restore an old pending decision.
    if (Deneb.readingJobs) {
        Deneb.refreshJobs = true;
        return;
    }
    Deneb.readingJobs = true;
    // Replace just the retry prompt. Keep usable lists and choices on screen.
    ['jobs-pending', 'jobs-history'].forEach(function(id) {
        var list = document.getElementById(id);
        var prompt = list && list.firstChild;
        if (prompt && prompt.getAttribute('data-i18n') === 'web.jobs.refresh_needed') {
            prompt.setAttribute('data-i18n', 'web.files.busy');
            prompt.textContent = Deneb.i18n.t('web.files.busy', 'Working…');
        }
    });
    // Only a read begun after the reply can offer the same choice again.
    var choices = Deneb.ui.conflictChoices;
    Object.keys(choices).forEach(function(id) {
        if (choices[id].done) delete choices[id];
    });
    var controller = new window.AbortController();
    var timer = setTimeout(function() { controller.abort(); }, 10000);
    Deneb.api.get('/deneb/print_jobs', controller.signal).then(function(data) {
        // The API client returns {} if it cannot finish reading the JSON.
        if (controller.signal.aborted || !data || !Array.isArray(data.pending) ||
                !Array.isArray(data.history)) throw new Error();
        // History is still useful if a new status superseded the current job.
        if (Deneb.ui.lastStatus !== snapshot) data.current = null;
        Deneb.ui.updateJobsPage(data);
    }).catch(function() {
        Deneb.ui.updateJobsPage({readFailed: true});
    }).finally(function() {
        clearTimeout(timer);
        Deneb.readingJobs = false;
        if (Deneb.refreshJobs) {
            Deneb.refreshJobs = false;
            if (Deneb.ui.currentPage === 'jobs') Deneb.readJobs(Deneb.ui.lastStatus);
        }
    });
};

/* Commands */
Deneb.cmd = function(action) {
    if (!Deneb.ui.printActionAllowed(action)) return;
    var status = Deneb.ui.lastStatus;
    var command = Deneb.printCommand = {action: action, pending: true, state: status.status,
        filename: status.filename, run: status.job_run};
    var request = new window.AbortController();
    var timer = setTimeout(function() { request.abort(); }, 10000);
    Deneb.ui.updateMotionState();
    return Deneb.api.request('PUT', '/print_job/state', action, request.signal).then(function(reply) {
        command.accepted = reply && reply.message === 'OK';
    }).catch(function() {
        // A refusal and a lost reply can both leave the action unconfirmed.
        command.accepted = false;
    }).finally(function() {
        clearTimeout(timer);
        command.pending = false;
        // A Cancel accepted meanwhile outlives the superseded command.
        if (command.accepted || command.superseded) Deneb.printCommand = command.cancel || null;
        if (Deneb.ui.currentPage === 'control') Deneb.ui.updateMotionState();
        Deneb.api.pollStatus();
    });
};

Deneb.cmdAbort = function() {
    if (Deneb.cancelling || !confirm(Deneb.i18n.t('web.control.confirm_abort', 'Cancel the print?'))) return;
    // Never wait for Pause or Resume before sending Cancel. A new Cancel
    // replaces any earlier accepted one, waiting command or not.
    if (Deneb.printCommand && Deneb.printCommand.pending) {
        Deneb.printCommand.superseded = true;
        Deneb.printCommand.cancel = null;
    } else Deneb.printCommand = null;
    function report(key, fallback) {
        // Connection loss can hide both Status and Control.
        var result = document.getElementById('cancel-result');
        document.getElementById('cancel-notice').hidden = false;
        document.getElementById('cancel-dismiss').hidden = Deneb.cancelling;
        result.setAttribute('data-i18n', key);
        result.textContent = Deneb.i18n.t(key, fallback);
        if (Deneb.ui.currentPage === 'control') Deneb.ui.updateMotionState();
        if (Deneb.ui.currentPage === 'status' && Deneb.ui.lastStatus)
            Deneb.ui.updateStatusPage(Deneb.ui.lastStatus);
    }
    var status = Deneb.ui.lastStatus || {};
    var request = new window.AbortController();
    var timer = setTimeout(function() { request.abort(); }, 10000);
    Deneb.cancelling = true;
    report('web.control.cancel_sending', 'Sending Cancel…');
    return Deneb.api.request('PUT', '/print_job/state', 'abort', request.signal)
        .catch(function() { return null; })
        .then(function(reply) {
            clearTimeout(timer);
            Deneb.cancelling = false;
            var queue = !!reply && reply.accepted === true && reply.queue_cleared === false;
            var accepted = queue || (!!reply && reply.message === 'OK');
            // An accepted Cancel stays with the print run it was sent from,
            // so Control stops asking for another one. It has no message.
            // A Pause or Resume still waiting keeps blocking until it settles.
            var cancel = accepted && {action: 'abort', superseded: true, state: status.status,
                filename: status.filename, run: status.job_run};
            if (cancel && Deneb.printCommand && Deneb.printCommand.pending) Deneb.printCommand.cancel = cancel;
            else if (cancel) Deneb.printCommand = cancel;
            if (queue)
                report('web.control.cancel_queue', 'Cancel accepted. Queue not cleared. Check Jobs. Do not retry.');
            else if (accepted)
                report('web.control.cancel_accepted', 'Cancel accepted. Check that the printer stops.');
            else
                report('web.control.cancel_unknown', 'Cancel unconfirmed. Check the printer now.');
            Deneb.api.pollStatus();
        });
};

Deneb.setLight = function(off) {
    var slider = document.getElementById('light-slider');
    var status = Deneb.ui.lastStatus;
    if (!slider || Deneb.lightPending || !Deneb.ui.lightSupported(status) ||
        !Deneb.ui.controlsAvailable(status)) return;
    var value = off ? 0 : Number(slider.value);
    if (!Number.isInteger(value) || value < 0 || value > 100) return;
    var request = new window.AbortController();
    var timer = setTimeout(function() { request.abort(); }, 10000);
    Deneb.lightPending = true;
    function report(key, fallback) {
        // Control may be closed or rebuilt before the reply arrives.
        Deneb.lightResult = {value: value, key: key, fallback: fallback};
    }
    report('web.heat.sending', 'Sending…');
    Deneb.ui.updateFrameLight(status);
    return Deneb.api.put('/printer/led/brightness', value, request.signal).then(function() {
        report('web.light.accepted', 'Request accepted.');
    }).catch(function(error) {
        if (error && error.rejected) report('web.light.rejected', 'Request refused.');
        else report('web.heat.unknown', 'Unconfirmed. Check the printer.');
    }).finally(function() {
        clearTimeout(timer);
        Deneb.lightPending = false;
        Deneb.ui.updateFrameLight(Deneb.ui.lastStatus);
    });
};

Deneb.heaters = {};
Deneb.sendHeat = function(sensor, cooldown) {
    var prior = Deneb.heaters[sensor];
    var input = document.getElementById(sensor + '-val');
    var output = document.getElementById(sensor + '-result');
    var bed = sensor === 'bed';
    var value = 0;
    if (!cooldown) {
        if (prior || !input || !Deneb.ui.controlsAvailable(Deneb.ui.lastStatus)) return;
        var max = bed ? 110 : 260;
        if (!/^[0-9]{1,3}$/.test(input.value) || Number(input.value) > max) {
            output.textContent = Deneb.i18n.t('web.heat.range', 'Enter a whole number') + ' (0–' + max + ' °C)';
            return;
        }
        value = Number(input.value);
    }
    // Always send both cooldown requests, even when a previous Set has no
    // reply. An older response must never replace the cooldown outcome.
    var request = Deneb.heaters[sensor] = new window.AbortController();
    var timer = setTimeout(function() { request.abort(); }, 10000);
    function report(key, fallback) {
        if (Deneb.heaters[sensor] === request && output)
            output.textContent = value + ' °C · ' + Deneb.i18n.t('web.heat.' + key, fallback);
    }
    report('sending', 'Sending…');
    var path = bed ? '/printer/bed/temperature' : '/printer/heads/0/extruders/0/hotend/temperature';
    return Deneb.api.put(path, {temperature: value}, request.signal).then(function(reply) {
        if (prior || !reply || reply.message !== 'OK') throw new Error();
        report('accepted', 'Request accepted. Check the live target.');
    }).catch(function() {
        report('unknown', 'Unconfirmed. Check the printer.');
    }).finally(function() {
        clearTimeout(timer);
        if (Deneb.heaters[sensor] === request) delete Deneb.heaters[sensor];
    });
};

Deneb.cmdCooldown = function() {
    return window.Promise.all([Deneb.sendHeat('bed', true), Deneb.sendHeat('nozzle', true)]);
};

Deneb.setNozzle = function() { return Deneb.sendHeat('nozzle', false); };
Deneb.setBed = function() { return Deneb.sendHeat('bed', false); };

Deneb.runMotion = function(axis, fn) {
    if (!Deneb.ui.motionAllowed(Deneb.ui.lastStatus)) return;
    Deneb.motion.result = null;
    fn().then(function(reply) {
        var note = reply.homes_first && reply.shortened ? 'web.control.motion_homes_end' :
            reply.homes_first ? 'web.control.motion_homes' :
            reply.shortened ? 'web.control.motion_end' : null;
        Deneb.motion.result = note && {axis: axis, note: note};
        Deneb.api.pollStatus();
    }).catch(function(err) {
        Deneb.ui.showError(err.message || Deneb.i18n.t('web.control.motion_failed'));
    });
};

Deneb.jog = function(axis, direction) {
    if (!Deneb.motion.setStepFromInput(true)) return;
    var step = Deneb.motion.currentStep() * direction;
    Deneb.runMotion(axis, function() {
        return Deneb.api.jog(axis, step);
    });
};

Deneb.setMotionStep = function(value) {
    var input = document.getElementById('motion-step-input');
    if (input) input.value = value;
    Deneb.motion.setStep(value, false);
};

Deneb.home = function() {
    Deneb.runMotion('X', function() {
        return Deneb.api.home();
    });
};

Deneb.zHome = function() {
    Deneb.runMotion('Z', function() {
        return Deneb.api.zHome();
    });
};

Deneb.bedUp = function() {
    Deneb.runMotion('Z', function() {
        return Deneb.api.bedUp();
    });
};

Deneb.bedDown = function() {
    Deneb.runMotion('Z', function() {
        return Deneb.api.bedDown();
    });
};

/* The printer may boot offline with a build-date clock. Its absolute
 * expiry is in that clock's seconds. Bound local storage to the same
 * 30-day lifetime from receipt. The API still decides on every request. */
Deneb.acceptSession = function(data) {
    if (!data || typeof data.token !== 'string' || !data.token ||
            !Number.isFinite(data.expires) || data.expires <= 0) return false;
    Deneb.api.setToken(data.token, Math.floor(Date.now() / 1000) + 30 * 86400);
    Deneb.api.connectSSE();
    return true;
};

/* Sign in without changing credentials or replaying a denied action. */
Deneb.signIn = function() {
    var password = document.getElementById('login-password');
    var submit = document.getElementById('login-submit');
    if (!password || !submit || submit.disabled || !password.value) return;
    var notice = document.getElementById('login-status');
    if (notice && notice.textContent) notice.textContent = '';
    if (window.location.protocol !== 'https:') {
        Deneb.ui.showError(Deneb.i18n.t('web.login.https', 'Use HTTPS to sign in.'));
        return;
    }
    submit.disabled = true;
    var body = {password: password.value};
    password.value = '';
    var waiting = false;
    return Deneb.api.post('/deneb/auth', body).then(function(data) {
        if (submit !== document.getElementById('login-submit')) return;
        if (!Deneb.acceptSession(data)) throw Error();
        window.location.hash = Deneb.api.afterLogin || '#/status';
        Deneb.api.afterLogin = null;
    }).catch(function(error) {
        if (submit !== document.getElementById('login-submit')) return;
        var wait = document.getElementById('login-wait');
        if (!wait || !error.retryAfter) {
            Deneb.ui.showError(Deneb.i18n.t('web.login.failed', 'Sign-in failed. Check your password and connection.'));
            return;
        }
        waiting = true;
        var deadline = performance.now() + error.retryAfter * 1000;
        if (notice) notice.textContent = Deneb.i18n.t('web.login.paused', 'Too many attempts. Sign-in is paused.');
        function update() {
            if (submit !== document.getElementById('login-submit')) return;
            var remaining = deadline - performance.now();
            if (remaining <= 0) {
                wait.textContent = '';
                submit.disabled = false;
                if (notice) notice.textContent = Deneb.i18n.t('web.login.ready', 'You can sign in again.');
                return;
            }
            wait.textContent = Deneb.i18n.t('web.login.wait', 'Try again in {seconds} s.')
                .replace('{seconds}', Math.ceil(remaining / 1000));
            setTimeout(update, Math.min(1000, remaining));
        }
        update();
    }).finally(function() {
        if (!waiting) submit.disabled = false;
    });
};

Deneb.saveAccess = function(body, done) {
    if (Deneb.savingAccess) return;
    Deneb.savingAccess = true;
    Deneb.settingsRead++;
    var toggle = document.getElementById('auth-toggle');
    if (toggle) toggle.disabled = true;
    var result = document.getElementById('auth-result');
    if (result) {
        result.removeAttribute('data-i18n');
        result.textContent = '';
    }
    var code = document.getElementById('pair-code');
    if (code && code.value) body.pairing_code = Deneb.pairingCode(code);
    return Deneb.api.post('/deneb/setup', body).then(function(data) {
        if (!Deneb.acceptSession(data))
            throw new Error(Deneb.i18n.t('web.ssh.unknown', 'Outcome unknown. Check the settings before retrying.'));
        if (done) done();
    }).catch(function(error) {
        Deneb.ui.showError(error.message);
        // An unconfirmed first save applied access without issuing a session.
        function onSetup() {
            return window.location.hash === '#/setup' && code && code === document.getElementById('pair-code');
        }
        if (error.outcome === 'unknown' && onSetup()) {
            return Deneb.api.get('/deneb/config').then(function(data) {
                if (onSetup() && typeof data.auth_enabled === 'boolean')
                    window.location.hash = data.auth_enabled ? '#/login' : '#/status';
            }).catch(function() {}); // Keep the original warning if the read fails.
        }
    }).finally(function() {
        // A one-use invitation may already be spent when the save fails.
        if (code && Deneb.pairingCode(code) === body.pairing_code) code.value = '';
        Deneb.savingAccess = false;
        return Deneb.loadSettings();
    });
};

Deneb.toggleAuth = function() {
    var toggle = document.getElementById('auth-toggle');
    if (!toggle || toggle.disabled) return;
    var currentlyOn = toggle.getAttribute('aria-pressed') === 'true';
    var body = {auth_required: !currentlyOn};
    if (currentlyOn) {
        body.password = '';
    } else {
        var pw = document.getElementById('new-password').value;
        if (!pw) {
            Deneb.ui.showError(Deneb.i18n.t('web.settings.password_required', 'Enter a password first'),
                'web.settings.password_required');
            return;
        }
        body.password = pw;
    }
    return Deneb.saveAccess(body);
};

Deneb.changePassword = function() {
    var pw = document.getElementById('new-password').value;
    if (!pw) return;
    // A Settings page opened before the reply arrives has its own, empty line.
    var result = document.getElementById('auth-result');
    return Deneb.saveAccess({password: pw, auth_required: true}, function() {
        result.setAttribute('data-i18n', 'web.settings.password_changed');
        result.textContent = Deneb.i18n.t('web.settings.password_changed', 'Password changed');
    });
};

Deneb.setup = function(withAuth) {
    var pw = document.getElementById('setup-password').value;
    var confirm = document.getElementById('setup-confirm').value;
    if (withAuth && pw !== confirm) {
        Deneb.ui.showError(Deneb.i18n.t('web.setup.mismatch', 'Passwords do not match'), 'web.setup.mismatch');
        return;
    }
    return Deneb.saveAccess({
        password: withAuth ? pw : '',
        auth_required: withAuth
    }, function() {
        window.location.hash = '#/status';
    });
};

/* Start */
document.addEventListener('DOMContentLoaded', Deneb.init);
