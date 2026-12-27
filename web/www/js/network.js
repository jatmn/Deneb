/* SPDX-License-Identifier: MPL-2.0 */
var Deneb = Deneb || {};

Deneb.network = {
    transfer: null,
    lastResult: '',
    space: undefined, /* Not read yet. Null when the printer cannot measure it. */
    cardProblem: '', /* The printer's name for what is wrong with the card. */
    spaceRead: 0,

    jogControls: function() {
        return '<section class="card" id="jog-card" hidden>' +
            '<button id="jog-feed" data-i18n="web.jog.feed" onclick="Deneb.network.jog(true)">Feed 1 mm</button>' +
            '<button id="jog-retract" data-i18n="web.jog.retract" onclick="Deneb.network.jog(false)">Retract 1 mm</button>' +
            '<p role="status" data-i18n="web.jog.ready" id="jog-result"></p></section>';
    },

    showJog: function() {
        var card = document.getElementById('jog-card');
        if (!card || window.location.protocol !== 'https:') return;
        return Deneb.api.get('/deneb/config').then(function(data) {
            card.hidden = !data.image_admin;
        }).catch(function() { card.hidden = true; });
    },

    jogAllowed: function() {
        var data = Deneb.ui.lastStatus;
        return Deneb.ui.controlsAvailable(data) && !data.is_printing && !data.is_paused &&
            !data.plate_waiting && !data.nozzle_temp_missing && !data.bed_temp_missing;
    },

    updateJogControls: function() {
        var allowed = this.jogAllowed();
        if (!allowed && this.pendingJog) this.pendingJog.cancelled = true;
        var disabled = !!this.pendingJog || !allowed;
        Deneb.ui.setDisabled(document.getElementById('jog-feed'), disabled);
        Deneb.ui.setDisabled(document.getElementById('jog-retract'), disabled);
    },

    jog: function(feed) {
        var card = document.getElementById('jog-card');
        if (!card || card.hidden || this.pendingJog || !this.jogAllowed() || window.location.protocol !== 'https:') return;
        var result = document.getElementById('jog-result');
        var action = feed ? 'feed' : 'retract';
        var sent = false;
        var route = '/deneb/admin/jog';
        var offer = this.pendingJog = {cancelled: false};
        this.updateJogControls();
        result.textContent = '';
        return Deneb.api.post(route, action).then(function(data) {
            if (offer.cancelled || card !== document.getElementById('jog-card') || card.hidden ||
                    !Deneb.network.jogAllowed() ||
                    typeof data.request !== 'string' || !/^[0-9]{19,20}$/.test(data.request) ||
                    !Number.isInteger(data.target)) return;
            if (!confirm(Deneb.i18n.t('web.jog.' + action) + ' (' + data.target + ' °C)?\n' +
                    Deneb.i18n.t('web.jog.motion'))) return;
            sent = true;
            return Deneb.api.put(route, data.request).then(function(reply) {
                if (!reply || reply.accepted !== true) throw Error();
                result.textContent = Deneb.i18n.t('web.jog.accepted');
            });
        }).catch(function() {
            result.textContent = Deneb.i18n.t(sent ? 'web.jog.check' : 'web.jog.ready');
        }).finally(function() {
            Deneb.network.pendingJog = null;
            Deneb.network.updateJogControls();
        });
    },

    uploadControls: function() {
        return '<section id="jobs-notices" class="card" hidden>' +
            '<h2 class="card-title" data-i18n="web.notice.title">Printer notices</h2>' +
            '<p id="notice-result" role="status"></p><div id="notice-list"></div>' +
            '<button onclick="Deneb.loadJobs()" data-i18n="web.jobs.refresh">Refresh Jobs</button></section>' +
            '<section id="upload-card" class="card" hidden>' +
            '<label for="upload-file" data-i18n="web.upload.file">G-code or UFP file</label>' +
            '<input id="upload-file" class="input" type="file" accept=".gcode,.ufp" aria-describedby="upload-space">' +
            '<p id="upload-space"></p>' +
            '<button class="btn-primary btn-block" id="upload-start" onclick="Deneb.network.upload()" data-i18n="web.upload.start">Upload and print</button>' +
            '<label for="upload-progress" data-i18n="web.jobs.progress">Progress</label>' +
            '<progress id="upload-progress" max="100" value="0" aria-describedby="upload-bytes"></progress>' +
            '<p id="upload-bytes"></p>' +
            '<button id="upload-cancel" disabled onclick="Deneb.network.cancel()" data-i18n="web.upload.cancel">Cancel upload</button>' +
            '<button id="upload-account" hidden data-i18n="web.files.account">Resolve previous request</button>' +
            '<p role="status" id="upload-result"></p></section>' +
            '<section id="stored-card" class="card" hidden>' +
            '<h2 class="card-title" data-i18n="web.files.title">Saved uploads on microSD</h2>' +
            '<button id="stored-account" hidden data-i18n="web.files.account">Resolve previous request</button>' +
            '<div class="control-group">' +
            '<button id="stored-read" onclick="Deneb.network.files(0)" data-i18n="web.files.read">Show files</button>' +
            '<button id="stored-prev" hidden data-i18n="web.files.prev">Previous</button>' +
            '<button id="stored-next" hidden data-i18n="web.files.next">Next</button></div>' +
            '<p role="status" id="stored-result"></p><div id="stored-list" role="list"></div></section>' +
            '<section id="usb-card" class="card" hidden>' +
            '<h2 class="card-title" data-i18n="web.usb.title">USB drive</h2>' +
            '<div id="usb-path" dir="auto"></div><div class="control-group">' +
            '<button id="usb-read" onclick="Deneb.network.usb(0,\'\')" data-i18n="web.usb.read">Browse USB</button>' +
            '<button id="usb-up" hidden data-i18n="web.usb.up">Up one folder</button>' +
            '<button id="usb-reload" hidden data-i18n="web.usb.reload">Refresh this folder page</button>' +
            '<button id="usb-prev" hidden data-i18n="web.files.prev">Previous</button>' +
            '<button id="usb-next" hidden data-i18n="web.files.next">Next</button></div>' +
            '<p role="status" id="usb-result"></p><div id="usb-list" role="list"></div></section>';
    },

    loadUpload: function() {
        var card = document.getElementById('upload-card');
        if (!card || window.location.protocol !== 'https:') return;
        /* Advice from an earlier visit may be to switch the printer off, while
         * a format now keeps the new reading waiting. Drop late replies too. */
        this.spaceRead++;
        if (this.cardProblem) {
            this.cardProblem = '';
            this.space = undefined;
        }
        var settings = Deneb.api.get('/deneb/config');
        this.loadNotices(settings);
        return settings.then(function(config) {
            if (config.image_admin && card === document.getElementById('upload-card')) {
                card.hidden = false;
                document.getElementById('stored-card').hidden = false;
                document.getElementById('usb-card').hidden = config.usb_jobs !== true;
                Deneb.network.renderTransfer();
                return Deneb.network.loadSpace();
            }
        }).catch(function() { card.hidden = true; });
    },

    /* Share the installed, setup-complete gate with uploads. A refresh
     * invalidates both old replies and their button handlers immediately. */
    loadNotices: function(settings, feedback, dismissed) {
        var card = document.getElementById('jobs-notices');
        if (!card || card.dismissing || window.location.protocol !== 'https:') return;
        var result = document.getElementById('notice-result');
        var list = document.getElementById('notice-list');
        var route = '/deneb/notices';
        var t = function(key) { return Deneb.i18n.t('web.notice.' + key); };
        var current = function() {
            return card === document.getElementById('jobs-notices') && card.read === current;
        };
        card.read = current;
        card.hidden = !feedback;
        list.textContent = '';
        result.textContent = feedback || '';

        function show(kind, record) {
            if (record === null) return;
            if (!record || typeof record !== 'object' || Array.isArray(record)) throw Error();
            /* Status may still describe the service iteration before the reply. */
            if (dismissed && record.review === dismissed) return;
            var interrupted = kind === 'print_interrupted';
            var title = t(interrupted ? 'interrupted' : 'updated');
            var details;
            if (interrupted && !Object.keys(record).length) {
                details = t('missing');
            } else if (interrupted && typeof record.name === 'string' && record.name &&
                    Number.isFinite(record.progress) && record.progress >= 0 && record.progress <= 100) {
                var saved = Deneb.ui.historyTime(record.last_saved_at);
                details = record.name + ' · ' + record.progress + '%' +
                    (record.source ? ' · ' + record.source : '') +
                    (saved ? '\n' + t('saved') + ' ' + saved : '');
            } else if (!interrupted && typeof record.previous === 'string' && record.previous &&
                    typeof record.version === 'string' && record.version) {
                details = record.previous + ' → ' + record.version;
            } else {
                throw Error();
            }
            var text = document.createElement('p');
            text.className = 'job-changes';
            text.textContent = title + '\n' + details;
            list.appendChild(text);
            if (typeof record.review !== 'string' || !/^[0-9a-f]{64}$/.test(record.review)) return;
            var button = document.createElement('button');
            button.textContent = t('dismiss');
            button.setAttribute('aria-label', t('dismiss') + ' · ' + title);
            button.onclick = function() {
                if (!current() || card.dismissing || Deneb.network.dismissing ||
                        !confirm(text.textContent + '\n\n' + t('confirm'))) return;
                card.dismissing = true;
                list.textContent = '';
                result.textContent = Deneb.i18n.t('web.files.busy');
                var body = {notice: kind, review: record.review};
                var accepted;
                Deneb.network.dismissing = Deneb.api.post(route + '/dismiss', body).then(function(reply) {
                    if (!reply || reply.message !== 'Dismissed') throw Error();
                    accepted = record.review;
                    return t('done');
                }).catch(function(error) {
                    return error.rejected ? t('changed') : t('unknown');
                }).then(function(message) {
                    Deneb.network.dismissing = null;
                    card.dismissing = false;
                    if (current()) return Deneb.network.loadNotices(Deneb.api.get('/deneb/config'), message, accepted);
                });
                return Deneb.network.dismissing;
            };
            list.appendChild(button);
        }

        return window.Promise.all([settings, this.dismissing]).then(function(values) {
            if (!current() || !values[0].image_admin) return;
            return Deneb.api.get(route).then(function(data) {
                if (!current()) return;
                show('print_interrupted', data.print_interrupted);
                show('update', data.update);
                card.hidden = !feedback && !list.firstChild;
            });
        }).catch(function() {
            if (!current()) return;
            list.textContent = '';
            result.textContent = (feedback ? feedback + ' ' : '') + t('unavailable');
            card.hidden = false;
        });
    },

    /* Load on demand. The storage reader and upload reservations use the
     * same single worker. Discard replies to a previous visit to Jobs. */
    files: function(offset, remove) {
        var card = document.getElementById('stored-card');
        if (!card || card.hidden || card.busy || window.location.protocol !== 'https:') return;
        var list = document.getElementById('stored-list');
        var result = document.getElementById('stored-result');
        var read = document.getElementById('stored-read');
        var prev = document.getElementById('stored-prev');
        var next = document.getElementById('stored-next');
        var route = '/deneb/admin/files';
        var t = function(key) { return Deneb.i18n.t('web.files.' + key); };
        if (remove && !confirm(t('confirm') + '\n' + remove.name)) return;
        document.getElementById('stored-account').hidden = true;
        card.busy = read.disabled = true;
        prev.hidden = next.hidden = true;
        list.textContent = '';
        result.textContent = t('busy');
        var request = remove ? Deneb.api.put(route, remove.id + '\n' + remove.name) :
            Deneb.api.post(route, String(offset));
        return request.then(function(reply) {
            if (card !== document.getElementById('stored-card')) return;
            if (remove) {
                if (!reply.deleted) throw new Error();
                result.textContent = t('deleted');
                return Deneb.network.loadSpace();
            }
            if (!Array.isArray(reply.files)) throw new Error();
            reply.files.forEach(function(file, index) {
                var row = Deneb.ui.createJobsItem(file.name, file.bytes.toLocaleString() + ' B', '');
                var print = document.createElement('button');
                print.textContent = t('print');
                print.setAttribute('data-reprint', '');
                print.disabled = !Deneb.network.canPrint();
                print.setAttribute('aria-label', t('print') + ' ' + file.name);
                print.onclick = function() { return Deneb.network.reprint(card, file); };
                var button = document.createElement('button');
                button.className = 'btn-warn';
                button.textContent = t('delete');
                button.setAttribute('aria-label', t('delete') + ' ' + file.name);
                button.onclick = function() { return Deneb.network.files(offset, file); };
                row.replaceChild(print, row.lastChild);
                row.appendChild(button);
                Deneb.network.addInspection(row, card, file, index);
                list.appendChild(row);
            });
            prev.hidden = !offset;
            prev.onclick = function() { return Deneb.network.files(Math.max(0, offset - 8)); };
            next.hidden = !reply.more;
            next.onclick = function() { return Deneb.network.files(offset + reply.files.length); };
            result.textContent = reply.files.length ?
                (offset + 1) + '–' + (offset + reply.files.length) : t('empty');
        }).catch(function() {
            result.textContent = t(remove ? 'unknown' : 'unavailable');
        }).finally(function() {
            card.busy = read.disabled = false;
        });
    },

    /* Request a page only on a user action. Bind every rendered button to
     * that page, even when a later scan returns the same names. A copy
     * attempt or a failed scan drops the rows and offers a fresh scan of
     * the same folder and offset; it never repeats a save. */
    usb: function(offset, folder, file) {
        var card = document.getElementById('usb-card');
        if (!card || card.hidden || card.busy || window.location.protocol !== 'https:') return;
        function t(key) { return Deneb.i18n.t('web.usb.' + key); }
        var result = document.getElementById('usb-result');
        var path = folder ? folder + '/' : '';
        var route = '/deneb/admin/usb';
        if (this.usbSaving || this.transfer || this.reprinting) {
            result.textContent = t('busy');
            return;
        }
        if (file) {
            path += file.name;
            if (!this.canPrint()) {
                result.textContent = Deneb.i18n.t('web.upload.busy');
                return;
            }
            if (!confirm(t('confirm') + '\n' + path)) return;
            this.usbSaving = true;
        }
        var read = document.getElementById('usb-read');
        var up = document.getElementById('usb-up');
        var reload = document.getElementById('usb-reload');
        var listed = false;
        var prev = document.getElementById('usb-prev');
        var next = document.getElementById('usb-next');
        var list = document.getElementById('usb-list');
        var current = function() {
            return card === document.getElementById('usb-card') && card.page === current && !card.hidden;
        };
        var trigger = document.activeElement;
        var restoreFocus = trigger && card.contains(trigger);
        card.page = current;
        card.busy = read.disabled = true;
        prev.hidden = next.hidden = up.hidden = reload.hidden = true;
        document.getElementById('usb-path').textContent = '/' + folder;
        list.textContent = '';
        result.textContent = Deneb.i18n.t('web.files.busy');
        var controller = new window.AbortController();
        var timer = setTimeout(function() { controller.abort(); }, file ? 30000 : 10000);
        var request = file ? Deneb.api.put(route, file.id + '\n' + path, controller.signal) :
            Deneb.api.post(route, offset + '\n' + folder, controller.signal);
        return request.then(function(reply) {
            if (!current()) return;
            if (file) {
                if (reply.saved !== true || typeof reply.name !== 'string' || !reply.name) throw Error();
                result.textContent = t('saved') + ' ' + reply.name;
                Deneb.network.loadSpace();
                return;
            }
            if (!Array.isArray(reply.files) || reply.files.length > 8 ||
                    typeof reply.more !== 'boolean' || (reply.more && reply.files.length !== 8)) throw Error();
            reply.files.forEach(function(item) {
                var directory = item.folder === true;
                if (typeof item.name !== 'string' || !item.name || /^[.]|[\\/\r\n]/.test(item.name) ||
                        (!directory && (!Number.isInteger(item.bytes) || item.bytes <= 0 ||
                        typeof item.id !== 'string' || !/^[0-9a-f]{64}$/.test(item.id)))) throw Error();
                var row = Deneb.ui.createJobsItem(item.name, directory ? '' : item.bytes.toLocaleString() + ' B', '');
                var button = document.createElement('button');
                button.textContent = t(directory ? 'open' : 'save');
                button.setAttribute('aria-label', button.textContent + ' ' + item.name);
                button.onclick = function() {
                    if (!current()) return;
                    return directory ? Deneb.network.usb(0, path + item.name) : Deneb.network.usb(offset, folder, item);
                };
                row.replaceChild(button, row.lastChild);
                list.appendChild(row);
            });
            prev.hidden = !offset;
            prev.onclick = function() { if (current()) return Deneb.network.usb(offset - 8, folder); };
            next.hidden = !reply.more || offset >= 99992;
            next.onclick = function() { if (current()) return Deneb.network.usb(offset + 8, folder); };
            result.textContent = reply.files.length ?
                (offset + 1) + '–' + (offset + reply.files.length) : t('empty');
            listed = true;
        }).catch(function(error) {
            if (!current()) return;
            list.textContent = '';
            var reason = error && error.rejected && error.reason;
            if (reason === 'space') result.textContent = Deneb.i18n.t('web.upload.space');
            else if (reason === 'size') result.textContent = Deneb.i18n.t('web.files.bounds_outside');
            else if (['absent', 'busy', 'changed', 'exists'].indexOf(reason) !== -1) result.textContent = t(reason);
            else result.textContent = t(file && !(error && error.rejected) ? 'unknown' : 'changed');
        }).finally(function() {
            clearTimeout(timer);
            if (file) Deneb.network.usbSaving = false;
            card.busy = read.disabled = false;
            up.hidden = !folder;
            up.onclick = function() {
                if (current()) return Deneb.network.usb(0, folder.substring(0, folder.lastIndexOf('/')));
            };
            reload.hidden = listed || !current();
            reload.onclick = function() { if (current()) return Deneb.network.usb(offset, folder); };
            if (restoreFocus && current() &&
                    (document.activeElement === document.body || document.activeElement === trigger)) {
                (list.querySelector('button') || (listed ? (folder ? up : read) : reload)).focus();
            }
        });
    },

    canPrint: function() {
        var state = Deneb.ui.lastStatus;
        if (!state || !state.connected || state.serviceUnavailable || state.plate_waiting ||
                state.native_active || state.is_printing || state.is_paused) return false;
        // Only the printer can distinguish a retryable refusal from a fault.
        if (state.print_start_allowed !== undefined)
            return state.print_start_allowed === true && (state.status === 'idle' || state.status === 'error');
        return state.status === 'idle' && !state.has_error;
    },

    updatePrintButtons: function() {
        var allowed = this.canPrint();
        var upload = document.getElementById('upload-start');
        if (upload) upload.disabled = !allowed || !!this.transfer;
        var print = document.querySelectorAll('[data-reprint]');
        for (var i = 0; i < print.length; i++) print[i].disabled = !allowed;
    },

    /* Read the selected file's header only. The service still checks the
     * current selection and the complete file when the user starts a job. */
    addInspection: function(row, card, file, index) {
        var button = document.createElement('button');
        var details = document.createElement('div');
        var t = function(key) { return Deneb.i18n.t('web.files.' + key); };
        details.id = 'stored-info-' + index;
        details.className = 'stored-info';
        details.setAttribute('role', 'status');
        button.setAttribute('aria-controls', details.id);
        var pending;
        function expand(open) {
            details.hidden = !open;
            button.textContent = t(open ? 'hide' : 'inspect');
            button.setAttribute('aria-label', button.textContent + ' ' + file.name);
            button.setAttribute('aria-expanded', String(open));
        }
        expand(false);
        button.onclick = function() {
            if (!details.hidden) {
                if (pending) pending.abort();
                pending = null;
                details.textContent = '';
                expand(false);
                return;
            }
            if (card !== document.getElementById('stored-card') || card.hidden || card.busy ||
                    button.isConnected === false || window.location.protocol !== 'https:') return;
            var controller = pending = new window.AbortController();
            var timer = setTimeout(function() { controller.abort(); }, 10000);
            expand(true);
            details.textContent = t('busy');
            function current() {
                return pending === controller && button.isConnected !== false &&
                    card === document.getElementById('stored-card') && !card.hidden;
            }
            return Deneb.api.post('/deneb/admin/files/inspect', file.id + '\n' + file.name,
                controller.signal).then(function(data) {
                if (!current()) return;
                if (controller.signal.aborted || !data ||
                        typeof data.nozzle_mm !== 'string' || !/^(?:0\.(?:25|4|6|8))?$/.test(data.nozzle_mm) ||
                        typeof data.material !== 'string' || data.material.length > 128 ||
                        !Number.isInteger(data.print_time_seconds) || data.print_time_seconds < 0 ||
                        data.print_time_seconds > 2147483647 ||
                        ['inside', 'outside', 'unknown'].indexOf(data.bounds) < 0) throw Error();
                var seconds = data.print_time_seconds;
                var duration = seconds ? Math.floor(seconds / 3600) + ':' +
                    String(Math.floor(seconds / 60) % 60).padStart(2, '0') + ':' +
                    String(seconds % 60).padStart(2, '0') : '—';
                var lines = [
                    Deneb.i18n.t('web.status.nozzle') + ' · ' + (data.nozzle_mm ? data.nozzle_mm + ' mm' : '—'),
                    Deneb.i18n.t('web.profile.material') + ' · ' + (data.material || '—'),
                    t('estimate') + ' · ' + duration
                ];
                // Older firmware returns the bounds verdict alone.
                var size = [data.size_x_um, data.size_y_um, data.size_z_um];
                if (size.some(function(n) { return n !== undefined; })) {
                    var limit = [223000, 220000, 205000];
                    if (data.bounds !== 'inside' || size.some(function(n, i) {
                        return !Number.isInteger(n) || n < 0 || n > limit[i];
                    })) throw Error();
                    lines.push(t('size') + ' · ' + size.map(function(n) { return n / 1000; }).join(' × ') + ' mm');
                }
                lines.push(t('bounds_' + data.bounds));
                details.textContent = lines.join('\n');
            }).catch(function() {
                if (current()) details.textContent = t('inspect_failed');
            }).finally(function() {
                clearTimeout(timer);
                if (pending === controller) pending = null;
            });
        };
        row.appendChild(button);
        row.appendChild(details);
    },

    reprint: function(card, file) {
        if (card !== document.getElementById('stored-card') || card.hidden || card.busy ||
                this.transfer || this.reprinting || window.location.protocol !== 'https:') return;
        var result = document.getElementById('stored-result');
        if (!this.canPrint()) {
            result.textContent = Deneb.i18n.t('web.upload.busy');
            return;
        }
        if (!confirm(Deneb.i18n.t('web.upload.confirm') + '\n' + file.name)) return;
        var slot = 'deneb-reprint-' + file.id;
        var controller = new window.AbortController();
        var timeout = setTimeout(function() { controller.abort(); }, 30000);
        var receipt;
        var account = document.getElementById('stored-account');
        account.hidden = true;
        this.reprinting = card.busy = true;
        result.textContent = Deneb.i18n.t('web.files.busy');
        return window.Promise.resolve().then(function() {
            return Deneb.network.reserveUpload(slot, controller.signal);
        }).then(function(key) {
            if (controller.signal.aborted || card !== document.getElementById('stored-card') ||
                    card.hidden || !Deneb.network.canPrint() || !/^[0-9a-f]{32}$/.test(key) ||
                    localStorage.getItem(slot) !== key) throw new Error();
            receipt = key;
            return Deneb.api.post('/deneb/admin/reprint',
                key + '\n' + file.id + '\n' + file.name, controller.signal);
        }).then(function(reply) {
            if (!reply || (!reply.uuid && reply.accepted !== true)) throw new Error();
            if (localStorage.getItem(slot) === receipt) localStorage.removeItem(slot);
            result.textContent = Deneb.i18n.t('web.upload.accepted');
            if (card === document.getElementById('stored-card')) Deneb.loadJobs();
        }).catch(function(error) {
            if (receipt && error.outcome === 'reservation_closed')
                Deneb.network.offerResolution('stored', card, file.name, slot, receipt);
            result.textContent = Deneb.i18n.t(receipt && !error.rejected ?
                'web.files.check' : 'web.files.rejected');
        }).finally(function() {
            clearTimeout(timeout);
            Deneb.network.reprinting = card.busy = false;
        });
    },

    // Only an explicit response about a closed reservation offers this
    // action. An empty list alone says nothing about the previous print.
    offerResolution: function(prefix, card, name, slot, receipt) {
        if (card !== document.getElementById(prefix + '-card') || card.hidden) return;
        var button = document.getElementById(prefix + '-account');
        button.hidden = false;
        button.onclick = function resolve() {
            if (!button.hidden && button.onclick === resolve && button === document.getElementById(prefix + '-account'))
                return Deneb.network.accountRequest(prefix, card, name, slot, receipt);
        };
        if (prefix === 'upload')
            document.getElementById('upload-file').onchange = function() { button.hidden = true; };
    },

    accountRequest: function(prefix, card, name, slot, receipt) {
        var button = document.getElementById(prefix + '-account');
        var result = document.getElementById(prefix + '-result');
        var action = button.onclick;
        function report(key) {
            if (card !== document.getElementById(prefix + '-card')) return;
            if (prefix === 'upload') Deneb.network.lastResult = key;
            result.textContent = Deneb.i18n.t(key);
        }
        function current() {
            return !document.hidden && window.location.protocol === 'https:' &&
                card === document.getElementById(prefix + '-card') && !card.hidden &&
                !button.hidden && button.onclick === action && !Deneb.network.transfer &&
                !Deneb.network.reprinting && Deneb.network.canPrint() &&
                !Deneb.ui.lastStatus.plate_waiting && localStorage.getItem(slot) === receipt;
        }
        if (card.busy || button.disabled) return;
        card.busy = button.disabled = true;
        var controller = new window.AbortController();
        var timer = setTimeout(function() { controller.abort(); }, 10000);
        function forget() {
            if (controller.signal.aborted || !current()) throw new Error();
            localStorage.removeItem(slot);
            button.hidden = true;
            report('web.files.accounted');
        }
        return window.Promise.resolve().then(function() {
            if (!current()) throw new Error();
            return Deneb.api.get('/deneb/print_jobs', controller.signal);
        }).then(function(jobs) {
            if (controller.signal.aborted || !current() || jobs.current !== null ||
                    !Array.isArray(jobs.pending) || jobs.pending.length) throw new Error();
            if (!confirm(Deneb.i18n.t('web.files.account_prompt') + '\n' + name)) return;
            return window.navigator && window.navigator.locks ?
                window.navigator.locks.request(slot, {signal: controller.signal}, forget) : forget();
        }).catch(function() {
            report('web.files.check');
        }).finally(function() {
            clearTimeout(timer);
            card.busy = button.disabled = false;
        });
    },

    /* Free print storage by the printer's own staging rule, or null when the
     * printer cannot measure it, and what is wrong with the card if the printer
     * says so. The printer checks again when it stages. */
    loadSpace: function(signal) {
        var read = ++this.spaceRead;
        return Deneb.api.get('/deneb/admin/storage', signal).then(function(reply) {
            var free = reply && reply.free_bytes;
            return {free: Number.isSafeInteger(free) && free >= 0 ? free : null, problem: ''};
        }, function(error) {
            return {free: null, problem: error && error.rejected && error.reason || ''};
        }).then(function(reading) {
            if (read === Deneb.network.spaceRead && !(signal && signal.aborted)) {
                Deneb.network.space = reading.free;
                Deneb.network.cardProblem = reading.problem;
                Deneb.network.renderTransfer();
            }
            return reading;
        });
    },

    renderTransfer: function() {
        var card = document.getElementById('upload-card');
        if (!card || card.hidden) return;
        var active = this.transfer;
        function show(id, text) {
            /* Rewriting the same text would repeat a status announcement. */
            var el = document.getElementById(id);
            if (el.textContent !== text) el.textContent = text;
        }
        function mib(bytes) { return (bytes / 1048576).toFixed(1); }
        document.getElementById('upload-start').disabled = !!active || !this.canPrint();
        document.getElementById('upload-file').disabled = !!active;
        document.getElementById('upload-progress').value = active ? active.percent : 0;
        document.getElementById('upload-cancel').disabled = !active || active.sent;
        /* Byte counts stay out of the status region so only phase changes
         * and the result are announced. */
        show('upload-bytes', active && active.total ?
            mib(active.loaded) + ' / ' + mib(active.total) + ' MiB' : '');
        show('upload-space', this.space === undefined ? '' :
            this.cardProblem ? Deneb.i18n.t(Deneb.ui.cardAdviceKey(this.cardProblem)) :
            this.space === null ? Deneb.i18n.t('web.upload.free_unknown') :
            Deneb.i18n.t('web.upload.free') + ' ' + Math.floor(this.space / 1048576) + ' MiB');
        show('upload-result', active ? Deneb.i18n.t(active.phase) :
            this.lastResult ? Deneb.i18n.t(this.lastResult) : '');
    },

    cancel: function() {
        if (this.transfer && !this.transfer.sent) this.transfer.cancel();
    },

    reserveUpload: function(slot, signal) {
        function reserve() {
            if (signal.aborted) return;
            var pending = localStorage.getItem(slot);
            if (pending) return pending;
            return Deneb.api.post('/deneb/admin/upload', 'reserve', signal).then(function(reply) {
                if (signal.aborted) return;
                if (!reply || !/^[0-9a-f]{32}$/.test(reply.key)) throw new Error('Missing receipt');
                localStorage.setItem(slot, reply.key);
                return reply.key;
            });
        }
        return window.navigator && window.navigator.locks ?
            window.navigator.locks.request(slot, {signal: signal}, reserve) : reserve();
    },

    upload: function() {
        var card = document.getElementById('upload-card');
        if (!card || card.hidden || card.busy || window.location.protocol !== 'https:' || this.transfer || this.reprinting) return;
        document.getElementById('upload-account').hidden = true;
        var input = document.getElementById('upload-file');
        var file = input.files[0];
        if (!file || !/\.(gcode|ufp)$/i.test(file.name) || !file.size || file.size >= 50 * 1024 * 1024) {
            this.lastResult = 'web.upload.invalid';
            return this.renderTransfer();
        }
        if (!this.canPrint()) {
            this.lastResult = 'web.upload.busy';
            return this.renderTransfer();
        }
        var ufp = /\.ufp$/i.test(file.name);
        var declined = {}, blocked = {}, tooLarge = {};
        var req = new XMLHttpRequest();
        var data = new FormData();
        data.append('file', file);
        var controller = new window.AbortController();
        var slot, receipt, timer, loaded = 0, opened = false, cancelled = false;
        var sentToken, page = window.location.hash;
        /* Before the request opens nothing reached the printer. A cancel
         * after that closes the connection, so the printer deletes a partial
         * body. A body that arrived just before the cancel may still start. */
        function interrupted() {
            finish(!opened ? 'web.upload.not_sent' :
                cancelled ? 'web.upload.cancelled' : 'web.upload.unknown');
        }
        function abort() {
            if (Deneb.network.transfer !== task) return;
            controller.abort();
            req.abort();
            // Before send(), XHR has no abort event.
            interrupted();
        }
        function armTimeout(delay) {
            clearTimeout(timer);
            timer = setTimeout(abort, delay);
        }
        var task = {
            abort: abort,
            cancel: function() { cancelled = true; abort(); },
            percent: 0, loaded: 0, total: 0, sent: false,
            phase: 'web.upload.preparing'
        };
        this.transfer = task;
        armTimeout(30000);
        this.lastResult = '';
        this.renderTransfer();
        function finish(key, keepFile) {
            if (Deneb.network.transfer !== task) return;
            clearTimeout(timer);
            Deneb.network.transfer = null;
            Deneb.network.lastResult = key;
            if (!keepFile) input.value = '';
            Deneb.network.renderTransfer();
            if (Deneb.ui.currentPage === 'jobs' && req.status !== 401) Deneb.loadJobs();
        }
        req.upload.onprogress = function(event) {
            if (event.loaded > loaded && !task.sent) {
                loaded = event.loaded;
                armTimeout(30000);
            }
            if (!event.lengthComputable || !event.total) return;
            task.percent = Math.floor(100 * event.loaded / event.total);
            task.loaded = event.loaded;
            task.total = event.total;
            if (event.loaded >= event.total) {
                task.sent = true;
                task.phase = 'web.upload.waiting';
            }
            Deneb.network.renderTransfer();
        };
        req.upload.onload = function() {
            armTimeout(120000); /* Only bound the reply once the entire body is sent. */
            task.sent = true;
            task.percent = 100;
            task.loaded = task.total;
            task.phase = 'web.upload.waiting';
            Deneb.network.renderTransfer();
        };
        req.onload = function() {
            if (Deneb.network.transfer !== task) return;
            var reply = req.response;
            if ((req.status === 201 || req.status === 200) && reply &&
                    ((typeof reply.uuid === 'string' && reply.uuid) || reply.accepted === true)) {
                try {
                    if (localStorage.getItem(slot) === receipt) localStorage.removeItem(slot);
                } catch (err) { /* A retained key can only replay its original result. */ }
                return finish('web.upload.accepted');
            }
            if (req.status === 401) {
                finish('web.upload.unknown');
                return Deneb.api.requireLogin(sentToken, page);
            }
            if (req.status === 409 && reply && reply.outcome === 'reservation_closed')
                Deneb.network.offerResolution('upload', card, file.name, slot, receipt);
            if (req.status === 422) return finish('web.files.bounds_outside');
            finish(req.status === 507 ? 'web.upload.space' : 'web.upload.unknown');
        };
        /* Stopping a browser transfer cannot revoke a job already accepted. */
        req.onerror = req.ontimeout = req.onabort = interrupted;
        /* Ask only after a fresh reading of free print storage. That also names
         * a card the printer cannot use, shown under the file. A G-code file
         * stages at its own size. A UFP unpacks to a size the browser cannot
         * see, so only warn. The printer checks both again when it stages. */
        return this.loadSpace(controller.signal).then(function(reading) {
            var free = reading.free;
            if (controller.signal.aborted) throw declined;
            if (reading.problem || !Deneb.network.canPrint()) throw blocked;
            var question = Deneb.i18n.t('web.upload.confirm') + '\n' + file.name;
            if (free !== null && file.size > free) {
                if (!ufp) throw tooLarge;
                question += '\n' + Deneb.i18n.t('web.upload.may_not_fit');
            }
            if (!confirm(question)) throw declined;
            armTimeout(30000);
            // Keep the same reservation across disconnects, reloads and filename changes.
            return file.arrayBuffer();
        }).then(function(bytes) {
            return window.crypto.subtle.digest('SHA-256', bytes);
        }).then(function(digest) {
            slot = 'deneb-upload-' + Array.from(new window.Uint8Array(digest), function(byte) {
                return byte.toString(16).padStart(2, '0');
            }).join('');
            return Deneb.network.reserveUpload(slot, controller.signal);
        }).then(function(key) {
            if (controller.signal.aborted || Deneb.network.transfer !== task) return;
            // The plate can become occupied during hashing or reservation.
            if (!Deneb.network.canPrint()) throw blocked;
            receipt = key;
            if (!/^[0-9a-f]{32}$/.test(receipt) || localStorage.getItem(slot) !== receipt)
                throw new Error('Upload reservation unavailable');
            req.open('POST', '/api/v1/print_job');
            req.responseType = 'json';
            opened = true;
            req.setRequestHeader('Idempotency-Key', receipt);
            armTimeout(30000);
            req.setRequestHeader('X-Deneb-Request', '1');
            sentToken = Deneb.api.token;
            if (sentToken) req.setRequestHeader('Authorization', 'Bearer ' + sentToken);
            task.phase = 'web.upload.sending';
            Deneb.network.renderTransfer();
            req.send(data);
        }).catch(function(error) {
            if (error === tooLarge) finish('web.upload.too_large');
            else if (error === blocked) finish('web.upload.not_sent', true);
            else if (error === declined) finish('', true);
            else interrupted();
        });
    },

    controls: function() {
        return '<section id="client-settings" class="card" hidden>' +
            '<h2 class="card-title">Wi-Fi</h2>' +
            '<p data-i18n="web.wifi.note">Use Ethernet. Changing Wi-Fi can disconnect the printer.</p>' +
            '<label for="wifi-ssid" data-i18n="web.wifi.ssid">Network name</label>' +
            '<input class="input" id="wifi-ssid" maxlength="32" autocomplete="off" spellcheck="false">' +
            '<label for="wifi-security" data-i18n="web.wifi.security">Security</label>' +
            '<select class="input" id="wifi-security"><option value="psk2">WPA2</option><option value="sae">WPA3</option></select>' +
            '<label for="wifi-password" data-i18n="web.wifi.password">Wi-Fi password</label>' +
            '<input id="wifi-password" class="input" type="password" maxlength="63" autocomplete="new-password">' +
            '<button class="btn-primary btn-block" id="wifi-save" onclick="Deneb.network.save()" data-i18n="web.wifi.save">Save Wi-Fi settings</button>' +
            '<p role="status" id="wifi-result"></p>' +
            '</section>' +
            '<section class="card" id="diag-card" hidden aria-labelledby="diag-title">' +
            '<h2 class="card-title" id="diag-title" data-i18n="web.diag.title">Printer diagnostics</h2>' +
            '<div role="status" id="diag-result"></div>' +
            '<button class="btn-block" id="diag-read" onclick="Deneb.network.readDiagnostics()" data-i18n="web.diag.read">Read diagnostics</button>' +
            '<button class="btn-block" id="diagnostics" onclick="Deneb.network.download()" data-i18n="web.diagnostics">Download redacted diagnostics</button>' +
            '</section>' +
            '<section class="card" id="lan-card" hidden aria-labelledby="lan-title">' +
            '<h2 class="card-title" id="lan-title" data-i18n="web.lan.title">LAN requests</h2>' +
            '<p data-i18n="web.lan.note">Up to five recent attempts. A routed request can still fail.</p>' +
            '<div role="status" id="lan-result"></div>' +
            '<button class="btn-block" id="lan-read" onclick="Deneb.network.readActivity()" data-i18n="web.lan.read">Check requests</button>' +
            '</section>';
    },

    show: function(allowed) {
        var card = document.getElementById('client-settings');
        var visible = allowed && !Deneb.ramPreview && window.location.protocol === 'https:';
        if (card) card.hidden = !visible;
        ['diag', 'lan'].forEach(function(id) {
            var panel = document.getElementById(id + '-card');
            if (!panel) return;
            panel.hidden = !visible;
            if (!visible) {
                var button = document.getElementById(id + '-read');
                if (button.request) button.request.abort();
                button.request = null;
                button.disabled = false;
                document.getElementById(id + '-result').textContent = '';
            }
        });
    },

    available: function() {
        var card = document.getElementById('client-settings');
        return card && !card.hidden && window.location.protocol === 'https:';
    },

    save: function() {
        var button = document.getElementById('wifi-save');
        if (!this.available() || button.disabled || Deneb.savingAccess) return;
        var name = document.getElementById('wifi-ssid').value;
        var security = document.getElementById('wifi-security').value;
        var secret = document.getElementById('wifi-password');
        var feedback = document.getElementById('wifi-result');
        if (!name.trim() || new Blob([name]).size > 32 ||
                !/^[ -~]{8,63}$/.test(secret.value) || !secret.value.trim()) {
            feedback.textContent = Deneb.i18n.t('web.wifi.invalid');
            return;
        }
        if (!confirm(Deneb.i18n.t('web.wifi.note'))) return;
        var body = security + '\n' + name + '\n' + secret.value;
        secret.value = '';
        button.disabled = true;
        feedback.textContent = '';
        return Deneb.api.put('/deneb/admin/wifi', body).then(function(data) {
            if (!data || !data.saved) throw Error();
            feedback.textContent = Deneb.i18n.t(data.reload ? 'web.wifi.saved' : 'web.wifi.reload');
        }).catch(function() {
            feedback.textContent = Deneb.i18n.t('web.wifi.unconfirmed');
        }).finally(function() {
            button.disabled = false;
        });
    },

    diagnosticText: function(data) {
        var t = Deneb.i18n.t.bind(Deneb.i18n);
        var at = t('web.profile.read_at') + ' · ' + new Date().toLocaleTimeString();
        if (!data || data.schema !== 2) throw Error();
        if (data.connected === 0) return at + '\n' + t('web.status.offline');
        if (data.connected !== 1 || (data.air_manager !== 0 && data.air_manager !== 1) ||
                !['sent', 'ack', 'resend', 'reject'].every(function(key) {
                    return Number.isInteger(data[key]) && data[key] >= 0 && data[key] <= 2147483647;
                })) throw Error();

        function temperature(value) {
            if (value === null) return '—';
            if (!Number.isInteger(value) || value < -1000 || value > 5000) throw Error();
            return (value / 10).toFixed(1) + ' °C';
        }
        return [
            at,
            t('web.status.nozzle') + ' · ' + temperature(data.nozzle_deci_c),
            t('web.status.bed') + ' · ' + temperature(data.bed_deci_c),
            'Air Manager · ' + t(data.air_manager ? 'web.diag.present' : 'web.diag.absent'),
            t('web.diag.volume') + ' · ' + temperature(data.air_manager ? data.volume_deci_c : null),
            t('web.diag.sent') + ' · ' + data.sent,
            t('web.diag.ack') + ' · ' + data.ack,
            t('web.diag.resend') + ' · ' + data.resend,
            t('web.diag.reject') + ' · ' + data.reject
        ].join('\n');
    },

    activityText: function(data) {
        var t = Deneb.i18n.t.bind(Deneb.i18n);
        if (!data || !Array.isArray(data.events) || data.events.length > 5) throw Error();
        var lines = [t('web.profile.read_at') + ' · ' + new Date().toLocaleTimeString()];
        if (!data.events.length) lines.push(t('web.lan.empty'));
        var lang = Deneb.i18n.lang;
        var ages = window.Intl && window.Intl.RelativeTimeFormat &&
            new window.Intl.RelativeTimeFormat(['fr', 'nl', 'de', 'zh-Hans'].includes(lang) ? lang : 'en');
        data.events.forEach(function(event) {
            if (!event || !Number.isSafeInteger(event.age_seconds) || event.age_seconds < 0 ||
                    !['cluster', 'settings', 'printer', 'job'].includes(event.group) ||
                    !['POST', 'PUT', 'DELETE'].includes(event.method) || typeof event.denied !== 'boolean') throw Error();
            var age = event.age_seconds;
            var unit = age < 60 ? 1 : age < 3600 ? 60 : age < 86400 ? 3600 : 86400;
            var when = ages ? ages.format(-Math.floor(age / unit),
                unit === 1 ? 'second' : unit === 60 ? 'minute' : unit === 3600 ? 'hour' : 'day') : age + ' s';
            var group = event.group === 'cluster' ? 'Cura API' :
                event.group === 'settings' ? t('web.nav.settings') : t('web.lan.' + event.group);
            lines.push(when + ' · ' + group + ' ' + event.method + ' · ' +
                t(event.denied ? 'web.lan.denied' : 'web.lan.routed'));
        });
        return lines.join('\n');
    },

    readActivity: function() {
        return this.readSnapshot('lan', '/deneb/admin/activity', this.activityText);
    },

    readDiagnostics: function() {
        return this.readSnapshot('diag', '/deneb/admin/diagnostics', this.diagnosticText);
    },

    readSnapshot: function(id, url, format) {
        var button = document.getElementById(id + '-read');
        if (!button || button.disabled || !this.available() || Deneb.ramPreview) return;
        var result = document.getElementById(id + '-result');
        var controller = button.request = new window.AbortController();
        var timer = setTimeout(function() { controller.abort(); }, 10000);
        button.disabled = true;
        result.textContent = Deneb.i18n.t('web.' + id + '.reading');
        function current() {
            return button.request === controller &&
                document.getElementById(id + '-read') === button && Deneb.network.available();
        }
        return Deneb.api.get(url, controller.signal).then(function(data) {
            if (!current()) return;
            if (controller.signal.aborted) throw Error();
            result.textContent = format(data);
        }).catch(function() {
            if (current()) result.textContent = Deneb.i18n.t('web.' + id + '.failed');
        }).finally(function() {
            clearTimeout(timer);
            if (button.request === controller) {
                button.request = null;
                button.disabled = false;
            }
        });
    },

    download: function() {
        if (!this.available()) return;
        return Deneb.api.get('/deneb/admin/diagnostics').then(function(summary) {
            if (!summary || summary.schema !== 2) throw Error();
            var file = new Blob([JSON.stringify(summary, null, 1) + '\n'], {type: 'application/json'});
            var link = document.createElement('a');
            var url = URL.createObjectURL(file);
            link.href = url;
            link.download = 'deneb-diagnostics.json';
            link.click();
            setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
        }).catch(function() {
            Deneb.ui.showError(Deneb.i18n.t('web.settings.retry'));
        });
    }
};
