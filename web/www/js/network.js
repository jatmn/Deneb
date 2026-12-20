/* SPDX-License-Identifier: MPL-2.0 */
var Deneb = Deneb || {};

Deneb.network = {
    transfer: null,
    lastResult: '',
    space: undefined, /* Not read yet. Null when the printer cannot measure it. */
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

    jog: function(feed) {
        var card = document.getElementById('jog-card');
        if (!card || card.hidden || this.jogBusy || window.location.protocol !== 'https:') return;
        var first = document.getElementById('jog-feed');
        var second = document.getElementById('jog-retract');
        var result = document.getElementById('jog-result');
        var action = feed ? 'feed' : 'retract';
        var sent = false;
        var route = '/deneb/admin/jog';
        first.disabled = second.disabled = this.jogBusy = true;
        result.textContent = '';
        return Deneb.api.post(route, action).then(function(data) {
            if (card !== document.getElementById('jog-card') || card.hidden ||
                    typeof data.request !== 'string' || !/^[0-9]{19,20}$/.test(data.request) ||
                    !Number.isInteger(data.target)) return;
            if (!confirm(Deneb.i18n.t('web.jog.' + action) + ' (' + data.target + ' °C)?')) return;
            sent = true;
            return Deneb.api.put(route, data.request).then(function(reply) {
                if (!reply || reply.accepted !== true) throw Error();
                result.textContent = Deneb.i18n.t('web.jog.accepted');
            });
        }).catch(function() {
            result.textContent = Deneb.i18n.t(sent ? 'web.jog.check' : 'web.jog.ready');
        }).finally(function() {
            first.disabled = second.disabled = Deneb.network.jogBusy = false;
        });
    },

    uploadControls: function() {
        return '<section id="upload-card" class="card" hidden>' +
            '<label for="upload-file" data-i18n="web.upload.file">G-code or UFP file</label>' +
            '<input id="upload-file" class="input" type="file" accept=".gcode,.ufp" aria-describedby="upload-space">' +
            '<p id="upload-space"></p>' +
            '<button class="btn-primary btn-block" id="upload-start" onclick="Deneb.network.upload()" data-i18n="web.upload.start">Upload and print</button>' +
            '<label for="upload-progress" data-i18n="web.jobs.progress">Progress</label>' +
            '<progress id="upload-progress" max="100" value="0" aria-describedby="upload-bytes"></progress>' +
            '<p id="upload-bytes"></p>' +
            '<button id="upload-cancel" disabled onclick="Deneb.network.cancel()" data-i18n="web.upload.cancel">Cancel upload</button>' +
            '<p role="status" id="upload-result"></p></section>' +
            '<section id="stored-card" class="card" hidden>' +
            '<h2 class="card-title" data-i18n="web.files.title">Saved uploads on microSD</h2>' +
            '<div class="control-group">' +
            '<button id="stored-read" onclick="Deneb.network.files(0)" data-i18n="web.files.read">Show files</button>' +
            '<button id="stored-prev" hidden data-i18n="web.files.prev">Previous</button>' +
            '<button id="stored-next" hidden data-i18n="web.files.next">Next</button></div>' +
            '<p role="status" id="stored-result"></p><div id="stored-list"></div></section>';
    },

    loadUpload: function() {
        var card = document.getElementById('upload-card');
        if (!card || window.location.protocol !== 'https:') return;
        return Deneb.api.get('/deneb/config').then(function(config) {
            if (config.image_admin && card === document.getElementById('upload-card')) {
                card.hidden = false;
                document.getElementById('stored-card').hidden = false;
                Deneb.network.renderTransfer();
                return Deneb.network.loadSpace();
            }
        }).catch(function() { card.hidden = true; });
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

    canPrint: function() {
        var state = Deneb.ui.lastStatus;
        return state && state.connected && !state.plate_waiting && state.status === 'idle' && !state.native_active &&
            !state.has_error && !state.is_printing && !state.is_paused;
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
                details.textContent = [
                    Deneb.i18n.t('web.status.nozzle') + ' · ' + (data.nozzle_mm ? data.nozzle_mm + ' mm' : '—'),
                    Deneb.i18n.t('web.profile.material') + ' · ' + (data.material || '—'),
                    t('estimate') + ' · ' + duration,
                    t('bounds_' + data.bounds)
                ].join('\n');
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
            result.textContent = Deneb.i18n.t(receipt && !error.rejected ?
                'web.files.check' : 'web.files.rejected');
        }).finally(function() {
            clearTimeout(timeout);
            Deneb.network.reprinting = card.busy = false;
        });
    },

    /* Free print storage by the printer's own staging rule, or null when the
     * printer cannot measure it. The printer checks again when it stages. */
    loadSpace: function(signal) {
        var read = ++this.spaceRead;
        return Deneb.api.get('/deneb/admin/storage', signal).then(function(reply) {
            var free = reply && reply.free_bytes;
            return Number.isSafeInteger(free) && free >= 0 ? free : null;
        }, function() {
            return null;
        }).then(function(free) {
            if (read === Deneb.network.spaceRead && !(signal && signal.aborted)) {
                Deneb.network.space = free;
                Deneb.network.renderTransfer();
            }
            return free;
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
        if (!card || card.hidden || window.location.protocol !== 'https:' || this.transfer || this.reprinting) return;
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
        var declined = {}, tooLarge = {};
        var req = new XMLHttpRequest();
        var data = new FormData();
        data.append('file', file);
        var controller = new window.AbortController();
        var slot, receipt, timer, loaded = 0, opened = false, cancelled = false;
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
        function finish(key) {
            if (Deneb.network.transfer !== task) return;
            clearTimeout(timer);
            Deneb.network.transfer = null;
            Deneb.network.lastResult = key;
            if (key) input.value = '';
            Deneb.network.renderTransfer();
            if (Deneb.ui.currentPage === 'jobs') Deneb.loadJobs();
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
            if (req.status === 201 || req.status === 200) {
                try {
                    if (localStorage.getItem(slot) === receipt) localStorage.removeItem(slot);
                } catch (err) { /* A retained key can only replay its original result. */ }
            }
            if (req.status === 201 || req.status === 200) finish('web.upload.accepted');
            else if (req.status === 507) finish('web.upload.space');
            else finish('web.upload.unknown');
        };
        /* Stopping a browser transfer cannot revoke a job already accepted. */
        req.onerror = req.ontimeout = req.onabort = interrupted;
        /* Ask only after a fresh reading of free print storage. A G-code file
         * stages at its own size. A UFP unpacks to a size the browser cannot
         * see, so only warn. The printer checks both again when it stages. */
        return this.loadSpace(controller.signal).then(function(free) {
            if (controller.signal.aborted || !Deneb.network.canPrint()) throw declined;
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
            if (!Deneb.network.canPrint()) throw declined;
            receipt = key;
            if (!/^[0-9a-f]{32}$/.test(receipt) || localStorage.getItem(slot) !== receipt)
                throw new Error('Upload reservation unavailable');
            req.open('POST', '/api/v1/print_job');
            opened = true;
            req.setRequestHeader('Idempotency-Key', receipt);
            armTimeout(30000);
            req.setRequestHeader('X-Deneb-Request', '1');
            if (Deneb.api.token) req.setRequestHeader('Authorization', 'Bearer ' + Deneb.api.token);
            task.phase = 'web.upload.sending';
            Deneb.network.renderTransfer();
            req.send(data);
        }).catch(function(error) {
            if (error === tooLarge) finish('web.upload.too_large');
            else if (error === declined) finish('');
            else interrupted();
        });
    },

    controls: function() {
        return '<section id="client-settings" class="card" hidden>' +
            '<div class="card-title">Wi-Fi</div>' +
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
        if (!data || data.schema !== 1) throw Error();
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
            if (!summary || summary.schema !== 1) throw Error();
            var file = new Blob([JSON.stringify(summary) + '\n'], {type: 'application/json'});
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
