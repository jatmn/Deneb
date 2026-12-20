/**
 * SPDX-License-Identifier: MPL-2.0
 * Deneb Web UI - API client and SSE connection
 */

var Deneb = Deneb || {};

Deneb.api = {
    base: '/api/v1',
    token: localStorage.getItem('deneb_token'),
    tokenExpiry: parseInt(localStorage.getItem('deneb_token_expiry') || '0', 10),
    sseSource: null,
    sseTimer: null,
    sseHasSnapshot: false,
    statusHidden: null,
    liveStatus: null,
    statusPoll: null,
    statusCallbacks: [],

    request: function(method, path, body, signal) {
        var sentToken = this.token;
        var page = window.location.hash;
        var opts = {
            method: method,
            /* Let the app handle a 401 even without a token. The Digest
             * challenge is for native clients, not a browser login prompt. */
            credentials: 'omit',
            headers: { 'X-Deneb-Request': '1' }
        };
        if (signal) opts.signal = signal;
        if (sentToken && path !== '/deneb/auth') {
            opts.headers['Authorization'] = 'Bearer ' + sentToken;
        }
        if (body !== undefined && body !== null) {
            if (typeof body === 'string') {
                opts.headers['Content-Type'] = 'text/plain';
                opts.body = body;
            } else {
                opts.headers['Content-Type'] = 'application/json';
                opts.body = JSON.stringify(body);
            }
        }
        return fetch(this.base + path, opts)
            .then(function(r) {
                if (r.status === 401) {
                    if (path !== '/deneb/auth' && sentToken === Deneb.api.token &&
                            page === window.location.hash && page !== '#/login') {
                        Deneb.api.setToken(null);
                        Deneb.api.afterLogin = page === '#/jobs' || page === '#/settings' ? page : '#/status';
                        window.location.hash = '#/login';
                    }
                    var unauthorized = new Error('Unauthorized');
                    unauthorized.rejected = true;
                    throw unauthorized;
                }
                return r.json().catch(function() { return {}; }).then(function(data) {
                    if (!r.ok) {
                        var error = new Error(data.message || ('HTTP ' + r.status));
                        error.rejected = data.outcome === 'rejected';
                        error.outcome = typeof data.outcome === 'string' ? data.outcome : '';
                        error.reason = typeof data.reason === 'string' ? data.reason : '';
                        error.pairingConsumed = error.rejected && data.pairing_consumed === true;
                        if (path === '/deneb/auth' && r.status === 429 &&
                                Number.isInteger(data.retry_after) && data.retry_after > 0 && data.retry_after <= 60)
                            error.retryAfter = data.retry_after;
                        throw error;
                    }
                    return data;
                });
            });
    },

    get: function(path, signal) { return this.request('GET', path, null, signal); },
    post: function(path, body, signal) { return this.request('POST', path, body, signal); },
    put: function(path, body, signal) { return this.request('PUT', path, body, signal); },

    jog: function(axis, distance) {
        return this.put('/printer/heads/0/position', {axis: axis, distance: distance});
    },

    motionAction: function(action) {
        return this.post('/printer/heads/0/position', {action: action});
    },

    home: function() {
        return this.motionAction('home');
    },

    zHome: function() {
        return this.motionAction('z_home');
    },

    bedUp: function() {
        return this.motionAction('bed_up');
    },

    bedDown: function() {
        return this.motionAction('bed_down');
    },

    isTokenValid: function() {
        return this.token && Date.now() / 1000 < this.tokenExpiry;
    },

    connectSSE: function() {
        if (this.statusHidden) return;
        this.disconnectSSE();
        if (!this.isTokenValid() && this.token) {
            this.setToken(null);
        }
        var url = this.base + '/deneb/events';
        if (this.token) {
            url += '?token=' + this.token;
        }
        var self = this;
        var source = new EventSource(url);
        this.sseSource = source;
        function reconnect() {
            if (self.sseSource !== source) return;
            self.retireStatus();
            self.pollStatus();
            self.sseTimer = setTimeout(function() {
                self.sseTimer = null;
                self.connectSSE();
            }, 3000);
        }
        /* The API sends a status change or a ping every 500 ms. Ethernet
         * can go silent without the browser receiving an error. */
        function armDeadline() {
            if (self.sseTimer !== null) clearTimeout(self.sseTimer);
            self.sseTimer = setTimeout(reconnect, 5000);
        }
        armDeadline();
        source.onerror = reconnect;
        source.addEventListener('ping', function() {
            if (self.sseSource === source && self.sseHasSnapshot) armDeadline();
        });
        source.onmessage = function(e) {
            if (self.sseSource !== source) return;
            var data;
            try {
                data = JSON.parse(e.data);
            } catch(err) {
                return reconnect();
            }
            if (!data || typeof data.status !== 'string') return reconnect();
            armDeadline();
            self.cancelStatusPoll();
            self.sseHasSnapshot = true;
            self.publishStatus(data);
        };
    },

    retireStatus: function() {
        this.disconnectSSE();
        // Keep the Stop flags until the API supplies a new snapshot.
        if (this.liveStatus) {
            this.publishStatus(Object.assign({}, this.liveStatus, {status: 'offline', connected: false}));
        }
    },

    disconnectSSE: function() {
        this.cancelStatusPoll();
        if (this.sseTimer !== null) {
            clearTimeout(this.sseTimer);
            this.sseTimer = null;
        }
        if (this.sseSource) {
            this.sseSource.close();
            this.sseSource = null;
        }
        this.sseHasSnapshot = false;
    },

    onStatus: function(callback) {
        this.statusCallbacks.push(callback);
    },

    publishStatus: function(data) {
        this.liveStatus = data.connected === true ? data : null;
        for (var i = 0; i < this.statusCallbacks.length; i++) {
            this.statusCallbacks[i](data);
        }
    },

    setToken: function(token, expires) {
        this.token = token;
        this.tokenExpiry = expires || 0;
        if (token) {
            localStorage.setItem('deneb_token', token);
            localStorage.setItem('deneb_token_expiry', String(expires || 0));
        } else {
            localStorage.removeItem('deneb_token');
            localStorage.removeItem('deneb_token_expiry');
        }
    },

    cancelStatusPoll: function() {
        var poll = this.statusPoll;
        if (!poll) return;
        this.statusPoll = null;
        clearTimeout(poll.timer);
        poll.controller.abort();
    },

    /* Retire a stuck GET before the next stream attempt. */
    pollStatus: function() {
        if (this.statusHidden || this.sseHasSnapshot) return;
        this.cancelStatusPoll();
        var self = this;
        var poll = this.statusPoll = {controller: new window.AbortController()};
        function show(data) {
            if (self.statusPoll !== poll) return;
            clearTimeout(poll.timer);
            self.statusPoll = null;
            self.publishStatus(data);
        }
        function unavailable() {
            show({status: 'offline', connected: false, serviceUnavailable: true});
        }
        poll.timer = setTimeout(function() {
            poll.controller.abort();
            unavailable();
        }, 2500);
        return this.get('/printer', poll.controller.signal).then(function(data) {
            if (!data || typeof data.status !== 'string') return unavailable();
            show(data);
        }, unavailable);
    }
};
