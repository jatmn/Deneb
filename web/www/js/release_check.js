/* SPDX-License-Identifier: MPL-2.0 */
var Deneb = Deneb || {};

/* Present only in builds with the release check. ui.js adds the card
 * when this script is loaded; images without the switch omit it. */
Deneb.releaseCard = function() {
    return '<section class="card" id="release-card" hidden>' +
        '<p data-i18n="web.release.info">Contact deneb3d.dev once. No firmware is installed.</p>' +
        '<button id="release-check" class="btn-primary btn-block" onclick="Deneb.checkRelease()" data-i18n="web.release.check">Check for update</button>' +
        '<p id="release-result" role="status"></p></section>';
};

/* Called only by the explicit Settings button. Neither opening Settings
 * nor reconnecting status events starts a check or downloads firmware. */
Deneb.checkRelease = function() {
    var button = document.getElementById('release-check');
    var result = document.getElementById('release-result');
    var card = document.getElementById('release-card');
    if (!button || button.disabled || !result || !card || card.hidden ||
        window.location.protocol !== 'https:') return;
    button.disabled = true;
    result.textContent = Deneb.i18n.t('web.release.busy', 'Checking deneb3d.dev...');
    return Deneb.api.post('/deneb/admin/release', 'check').then(function(data) {
        var version = data.stable;
        if (data.result === 'none' && version === '') {
            result.textContent = Deneb.i18n.t('web.release.none', 'No stable release published.');
            return;
        }
        if (typeof version !== 'string' || !/^(?:0|[1-9][0-9]{0,5})(?:\.(?:0|[1-9][0-9]{0,5})){2}$/.test(version))
            throw new Error();
        var text;
        switch (data.result) {
        case 'newer': text = Deneb.i18n.t('web.release.newer', 'Newer release available'); break;
        case 'current': text = Deneb.i18n.t('web.release.current', 'No newer release. Latest stable'); break;
        case 'development': text = Deneb.i18n.t('web.release.dev', 'Cannot compare this build. Latest stable'); break;
        default: throw new Error();
        }
        result.textContent = text + ' ' + version;
    }).catch(function() {
        result.textContent = Deneb.i18n.t('web.release.failed', 'Could not check for updates. Try again.');
    }).finally(function() {
        button.disabled = false;
    });
};
