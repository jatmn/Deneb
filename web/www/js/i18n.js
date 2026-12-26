/**
 * SPDX-License-Identifier: MPL-2.0
 * Deneb Web UI - Internationalization
 */

var Deneb = Deneb || {};

Deneb.i18n = {
    strings: {},
    request: 0,
    lang: localStorage.getItem('deneb_lang') || 'en',

    load: function(lang) {
        var self = this;
        var request = ++self.request;
        lang = lang || self.lang;
        return fetch('/api/v1/deneb/locale/' + lang)
            .then(function(r) {
                if (!r.ok) throw new Error('Locale unavailable');
                return r.json();
            })
            .then(function(data) {
                if (request !== self.request) return;
                self.strings = data;
                self.lang = lang;
                localStorage.setItem('deneb_lang', lang);
                document.documentElement.lang = lang;
                self.apply();
                if (Deneb.ui.lastStatus) Deneb.ui.updateStatus(Deneb.ui.lastStatus);
                // Draw lists that came before the catalog again. A list that
                // is still on its way uses it anyway.
                if (Deneb.ui.currentPage === 'jobs' && !Deneb.readingJobs)
                    Deneb.ui.updateJobsPage(Deneb.ui.jobsData);
            })
            .catch(function() {
                /* Fallback to English */
                if (request === self.request && lang !== 'en') return self.load('en');
            });
    },

    t: function(key, fallback) {
        return this.strings[key] || fallback || key;
    },

    apply: function() {
        var select = document.getElementById('lang-select');
        if (select) select.value = this.lang;
        var els = document.querySelectorAll('[data-i18n]');
        for (var i = 0; i < els.length; i++) {
            var key = els[i].getAttribute('data-i18n');
            if (this.strings[key]) els[i].textContent = this.strings[key];
        }
        var heading = document.getElementById('page-heading');
        if (heading) document.title = heading.textContent + ' · Deneb';
    }
};
