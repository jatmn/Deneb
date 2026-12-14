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
    sseRetry: null,
    sseHasSnapshot: false,
    statusSequence: 0,
    lastStatusSequence: 0,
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
                        error.pairingConsumed = error.rejected && data.pairing_consumed === true;
                        throw error;
                    }
                    return data;
                });
            });
    },

    get: function(path) { return this.request('GET', path); },
    post: function(path, body, signal) { return this.request('POST', path, body, signal); },
    put: function(path, body) { return this.request('PUT', path, body); },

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
        source.onmessage = function(e) {
            if (self.sseSource !== source) return;
            try {
                var data = JSON.parse(e.data);
                self.sseHasSnapshot = true;
                self.lastStatusSequence = ++self.statusSequence;
                for (var i = 0; i < self.statusCallbacks.length; i++) {
                    self.statusCallbacks[i](data);
                }
            } catch(err) {}
        };
        source.onerror = function() {
            if (self.sseSource !== source) return;
            self.disconnectSSE();
            self.pollStatus();
            self.sseRetry = setTimeout(function() {
                self.sseRetry = null;
                self.connectSSE();
            }, 3000);
        };
    },

    disconnectSSE: function() {
        /* Retire outstanding fallback polls with the stream that requested them. */
        this.lastStatusSequence = ++this.statusSequence;
        if (this.sseRetry !== null) {
            clearTimeout(this.sseRetry);
            this.sseRetry = null;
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

    /* Poll status via GET when SSE is not available */
    pollStatus: function() {
        if (this.sseHasSnapshot) return;
        var self = this;
        var sequence = ++this.statusSequence;
        function show(data) {
            if (sequence < self.lastStatusSequence) return;
            self.lastStatusSequence = sequence;
            for (var i = 0; i < self.statusCallbacks.length; i++) {
                self.statusCallbacks[i](data);
            }
        }
        function unavailable() {
            show({status: 'offline', connected: false, serviceUnavailable: true});
        }
        return this.get('/printer').then(function(data) {
            if (!data || typeof data.status !== 'string') return unavailable();
            show(data);
        }, unavailable);
    }
};
