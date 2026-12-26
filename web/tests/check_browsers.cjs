// SPDX-License-Identifier: MPL-2.0
// Optional read-only browser check for test_image_routes.cjs. See docs/WEB_UI.md.
'use strict';
const assert = require('node:assert/strict');
const { chromium, firefox, webkit } = require('playwright');
const languages = ['nl', 'de', 'fr', 'zh-Hans', 'en'];

// Localized navigation can wrap onto two rows. Walk back through motion
// and heating to Cancel Print without activating any printer action.
async function checkReverseFocus(page, strings) {
    const original = page.viewportSize();
    await page.getByRole('link', { name: strings['web.nav.control'], exact: true }).click();
    for (const size of [original, { width: 320, height: 740 }, { width: 320, height: 568 },
        { width: 740, height: 320 }]) {
        const rotate = size.width > size.height;
        if (!rotate) await page.setViewportSize(size);
        await page.locator('#motion-step-input').click();
        for (let i = 0; ; ++i) {
            assert.ok(i < 32, 'Shift+Tab did not reach Cancel Print');
            await page.keyboard.press('Shift+Tab');
            const control = await page.locator('main :focus-visible').elementHandle();
            // Rotate with focus already on a button. It must stay in view.
            if (rotate && i === 0) await page.setViewportSize(size);
            await page.waitForFunction(el => {
                const doc = el.ownerDocument;
                const rect = el.getBoundingClientRect();
                const top = doc.querySelector('header').getBoundingClientRect().bottom;
                return doc.activeElement === el && rect.top >= top + 3 &&
                    rect.bottom <= doc.documentElement.clientHeight - 3;
            }, control);
            const cancel = await control.evaluate(el => el.dataset.i18n === 'web.control.cancel');
            await control.dispose();
            if (cancel) break;
        }
    }
    await page.setViewportSize(original);
}

async function checkLayout(page, wide) {
    assert.ok(await page.locator('html').evaluate(el => el.scrollWidth <= el.clientWidth),
        'page scrolls horizontally');
    const columns = await page.locator('main > .card:visible').evaluateAll(cards =>
        new Set(cards.map(card => card.getBoundingClientRect().left)).size);
    assert.ok(wide ? columns > 1 : columns === 1, 'unexpected card layout');
}

async function checkHeadings(page, title, sections) {
    await page.getByRole('heading', { name: title, exact: true, level: 1 }).waitFor();
    assert.equal(await page.getByRole('heading', { level: 1 }).count(), 1);
    for (const name of sections)
        assert.equal(await page.getByRole('heading', { name, exact: true, level: 2 }).count(), 1, name);
}

async function checkMotion(page, strings) {
    await page.getByRole('link', { name: strings['web.nav.control'], exact: true }).click();
    await checkHeadings(page, strings['web.nav.control'], [
        strings['web.control.print'], strings['web.control.temperature'], strings['web.control.motion']
    ]);
    for (const direction of ['bed_up', 'bed_down']) {
        const name = strings['web.control.build_plate'] + ' ' + strings['web.control.' + direction];
        assert.equal(await page.getByRole('button', { name, exact: true }).count(), 1);
    }
    const step = strings['web.control.step_input'];
    const preset = (n, pressed) => page.getByRole('button', { name: step + ' ' + n, pressed, exact: true });
    const input = page.getByRole('textbox', { name: step, exact: true });
    const distances = () => page.getByRole('button', { name: /^[XYZ][+−]$/ }).evaluateAll(buttons =>
        buttons.map(button => button.ariaDescribedByElements.map(el => el.textContent).join(' ')));
    assert.equal(await preset(10, true).count(), 1);
    assert.equal(await preset(50, false).count(), 1);

    // Only edit local step sizes. Never activate a movement button.
    await input.fill('7');
    assert.deepEqual(await distances(), Array(6).fill(step + ' 10'));
    await page.keyboard.press('Tab');
    assert.deepEqual(await distances(), Array(6).fill(step + ' 7'));
    assert.equal(await page.locator('[data-motion-step][aria-pressed=true]').count(), 0);
    assert.ok(await preset(1, false).evaluate(el => el.matches(':focus-visible')));
    await page.keyboard.press('Space');
    assert.equal(await input.inputValue(), '1');
    assert.deepEqual(await distances(), Array(6).fill(step + ' 1'));
    assert.equal(await preset(1, true).evaluate(el =>
        el.ownerDocument.defaultView.getComputedStyle(el).textDecorationLine), 'underline');
    await page.keyboard.press('Tab');
    assert.ok(await preset(10, false).evaluate(el => el.matches(':focus-visible')));
    await page.keyboard.press('Enter');
    assert.equal(await preset(10, true).count(), 1);
    assert.equal(await preset(1, false).count(), 1);
}

async function checkConnectionFocus(page, settings) {
    // Stop real events while replaying the disconnect and fallback timeout.
    const live = await page.evaluate(() => {
        globalThis.Deneb.api.disconnectSSE();
        return globalThis.Deneb.ui.lastStatus;
    });
    const offline = { ...live, connected: false, status: 'offline' };
    const outage = { connected: false, status: 'offline', serviceUnavailable: true };
    async function update(data, expected) {
        const focused = await page.evaluate(async status => {
            const { Deneb, document, requestAnimationFrame } = globalThis;
            Deneb.liveStatus(status);
            // Let the browser process focus loss when a control becomes disabled.
            await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
            const el = document.activeElement;
            return el.id || el.dataset.page || el.tagName;
        }, data);
        assert.equal(focused, expected);
    }

    await page.locator('#skip-nav').press('Enter');
    await update(offline, 'content');
    await update(outage, 'connection-link');
    await update(outage, 'connection-link');
    await update(offline, 'connection-link');
    await update(live, 'content');
    await update(live, 'content');

    await page.locator('nav [data-page=control]').click();
    const home = page.locator('.motion-home');
    await home.focus();
    assert.ok(await home.evaluate(el => el.matches(':enabled:focus')));
    await update(offline, 'content');
    assert.ok(await home.isDisabled());
    await update(outage, 'connection-link');
    await update(live, 'content');

    await page.locator('#motion-step-input').focus();
    await update(offline, 'motion-step-input');
    await settings.focus();
    for (const status of [offline, outage, outage, offline, live, live])
        await update(status, 'settings');

    // Jobs removes the acknowledgement button when its fault is no longer live.
    await page.locator('nav [data-page=jobs]').click();
    await page.locator('#jobs-history').getByText('sample.gcode', { exact: true }).waitFor();
    await update({ connected: true, status: 'error', has_error: true, native_active: false,
        is_printing: false, is_paused: false, file_refusal_id: '23',
        diagnostics: { error_detail: 'Simulated file refusal' } }, 'content');
    const acknowledge = page.locator('#jobs-refusal button');
    await acknowledge.focus();
    assert.ok(await acknowledge.evaluate(el => el.matches(':enabled:focus')));
    await update(offline, 'content');
    assert.equal(await acknowledge.count(), 0);
    await update(outage, 'connection-link');
    await update(live, 'content');
}

// Turn on each Settings preference switch. The check answers each write and
// sets the preference values Settings reads, so no write reaches the fixture.
async function checkPreferences(page, strings, settings) {
    const reads = url => new URL(url).pathname === '/api/v1/deneb/admin';
    const writes = url => /^\/api\/v1\/deneb\/admin\/(touch-sound|reject-job-warnings)$/.test(new URL(url).pathname);
    let installed;
    let failRead = false;
    let hold = null;
    let write;
    const sent = [];
    const answerRead = async route => {
        if (hold) {
            const gate = hold;
            hold = null;
            gate.reached();
            await gate.released;
        }
        if (failRead) {
            failRead = false;
            return route.fulfill({ status: 503, json: {} });
        }
        const response = await route.fetch();
        return route.fulfill({ json: { ...await response.json(), ...installed } });
    };
    const answerWrite = route => {
        const request = route.request();
        sent.push(request.method() + ' ' + new URL(request.url()).pathname + ' ' + request.postData());
        return route.fulfill({ json: write(request.postData() === 'on') });
    };
    await page.route(reads, answerRead);
    await page.route(writes, answerWrite);
    const result = id => page.locator('#' + id + '-result');
    const shows = (id, text) => page.waitForFunction(([el, expected]) =>
        globalThis.document.getElementById(el).textContent === expected, [id + '-result', text]);

    for (const [id, route, field] of [['sound', 'touch-sound', 'touch_sound'],
        ['policy', 'reject-job-warnings', 'reject_job_warnings']]) {
        const open = async () => {
            installed = { touch_sound: false, reject_job_warnings: false };
            await page.locator('nav [data-page=status]').click();
            await settings.click();
            await page.locator('#' + id + '-card:visible #' + id + '-toggle[aria-pressed=false]:enabled').waitFor();
            assert.equal(await result(id).textContent(), '');
        };
        const toggle = page.locator('#' + id + '-toggle');
        const saved = value => ({ saved: true, [field]: value });

        // The read-back matches the request.
        await open();
        write = value => { installed[field] = value; return saved(value); };
        await toggle.click();
        await shows(id, strings['web.ssh.saved']);
        assert.equal(await toggle.getAttribute('aria-pressed'), 'true');

        // The printer or another browser turns it off again before the read-back.
        await open();
        const gate = {};
        gate.arrived = new Promise(resolve => { gate.reached = resolve; });
        gate.released = new Promise(resolve => { gate.release = resolve; });
        hold = gate;
        write = saved;
        // Bound the wait: a save without a read-back must fail, not hang.
        // Await both together so either failure reaches the runner's cleanup.
        const readBack = page.waitForRequest(request => reads(request.url()), { timeout: 5000 })
            .catch(() => { throw new Error(id + ' sent no read-back after the write'); });
        await Promise.all([readBack, toggle.click()]);
        await gate.arrived;
        assert.equal(await result(id).textContent(), strings['web.files.busy'], 'Saved before the read-back');
        gate.release();
        await shows(id, strings['web.settings.changed']);
        assert.equal(await toggle.getAttribute('aria-pressed'), 'false');

        // The read-back fails. Retry shows the current value and no result.
        await open();
        write = value => { installed[field] = value; failRead = true; return saved(value); };
        await toggle.click();
        await page.locator('#' + id + '-card').waitFor({ state: 'hidden' });
        installed[field] = false;
        await page.getByRole('button', { name: strings['web.settings.retry'], exact: true }).click();
        await page.locator('#' + id + '-card:visible #' + id + '-toggle[aria-pressed=false]:enabled').waitFor();
        assert.equal(await result(id).textContent(), '');
        assert.deepEqual(sent.splice(0), Array(3).fill('PUT /api/v1/deneb/admin/' + route + ' on'));
    }
    await page.unroute(reads, answerRead);
    await page.unroute(writes, answerWrite);
    await page.locator('nav [data-page=status]').click();
    await page.locator('nav [data-page=status][aria-current=page]').waitFor();
}

// An error moves nothing on the page, and Dismiss returns to the switch that
// caused it. No request is sent without a password.
async function checkError(page, strings, settings) {
    await settings.click();
    const toggle = page.locator('#auth-toggle:enabled');
    const place = () => toggle.evaluate(el => el.getBoundingClientRect().top);
    const before = await place();
    await toggle.press('Enter');
    const error = page.getByRole('alert').getByText(strings['web.settings.password_required'], { exact: true });
    await error.waitFor();
    assert.equal(await place(), before, 'an error moved the page');
    await page.locator('#error-dismiss').press('Enter');
    await error.waitFor({ state: 'hidden' });
    assert.ok(await toggle.evaluate(el => el.ownerDocument.activeElement === el));
}

// Nothing may stay under an error: not Cancel Print at the top of a page, not
// its last button, and not the help link when the printer does not answer.
// Runs without live events. A refused step causes the error and sends nothing.
async function checkErrorSpace(page) {
    await page.locator('nav [data-page=control]').click();
    const input = page.locator('#motion-step-input');
    const notice = page.locator('#error-notice');
    const fail = async () => {
        await input.fill('0');
        await input.press('Tab');
        await notice.waitFor();
        // The browser first brings the focused control clear of the error.
        await page.evaluate(() => new Promise(resolve =>
            globalThis.requestAnimationFrame(() => globalThis.requestAnimationFrame(resolve))));
    };
    await fail();
    const free = async (locator, name) => assert.ok(await locator.evaluate(el => {
        const [{ left, top, width, height }] = el.getClientRects();
        return el.ownerDocument.elementFromPoint(left + width / 2, top + height / 2) === el;
    }), 'an error covers ' + name);
    const scroll = y => page.evaluate(to => {
        globalThis.scrollTo(0, to);
        return globalThis.scrollY;
    }, y);

    await scroll(0);
    assert.ok(await notice.evaluate(el => el.getBoundingClientRect().bottom <=
        el.ownerDocument.documentElement.clientHeight + 1), 'an error starts out of sight');
    await free(page.locator('main [data-i18n="web.control.cancel"]'), 'Cancel Print');
    for (const link of await page.locator('nav a').all()) await free(link, 'the navigation');
    const end = await scroll(1e6);
    await free(page.locator('main button:visible').last(), 'the last button');

    // A second press must meet the same button.
    await page.locator('#error-dismiss').click();
    await notice.waitFor({ state: 'hidden' });
    assert.equal(await page.evaluate(() => globalThis.scrollY), end, 'Dismiss moved the page');

    // The outage hides the button that was used last. The link takes the focus.
    await page.locator('#step-10').click();
    await fail();
    await page.evaluate(() => globalThis.Deneb.liveStatus(
        { connected: false, status: 'offline', serviceUnavailable: true }));
    await free(page.locator('#connection-link'), 'the help link');
    await page.locator('#error-dismiss').press('Enter');
    assert.ok(await page.locator('#connection-link').evaluate(el => el.matches(':focus-visible')));
}

// Contrast themes draw their own backgrounds. The current page, the position
// of a switch and the progress must still show.
async function checkContrastTheme(page, settings) {
    await page.emulateMedia({ forcedColors: 'active' });
    await settings.click();
    const colors = await page.evaluate(() => {
        const { document, getComputedStyle } = globalThis;
        const color = (selector, property, part) =>
            getComputedStyle(document.querySelector(selector), part)[property];
        const text = document.body.appendChild(document.createElement('i'));
        text.style.color = 'ButtonText';
        const toggle = document.querySelector('#auth-toggle');
        const pressed = toggle.getAttribute('aria-pressed');
        const knobs = ['false', 'true'].map(state => {
            toggle.setAttribute('aria-pressed', state);
            return color('#auth-toggle', 'backgroundColor', '::after');
        });
        toggle.setAttribute('aria-pressed', pressed);
        const result = {
            page: color('body', 'backgroundColor'),
            current: color('nav [aria-current]', 'borderBottomColor'),
            other: color('nav a:not([aria-current])', 'borderBottomColor'),
            text: getComputedStyle(text).color,
            knobs
        };
        text.remove();
        return result;
    });
    assert.equal(colors.other, colors.page);
    assert.notEqual(colors.current, colors.page);
    assert.deepEqual(colors.knobs, [colors.text, colors.text]);
    await page.emulateMedia({ forcedColors: null });
}

async function checkPage(page, origin, wide) {
    const errors = [];
    page.setDefaultTimeout(5000);
    page.on('pageerror', error => errors.push(error.message));
    await page.route('**/*', route => {
        const request = route.request();
        if (request.method() === 'GET' && new URL(request.url()).origin === origin)
            return route.continue();
        errors.push(request.method() + ' ' + request.url());
        return route.abort();
    });
    // "Manage in browser" in Cura opens this address.
    await page.goto(origin + '/print_jobs');
    await page.locator('nav [data-page=jobs][aria-current=page]').waitFor();
    await page.goto(origin);
    await page.locator('header [role=status]').getByText('Idle', { exact: true }).waitFor();
    await checkLayout(page, wide);

    // Reach Settings from the top of the document without setting focus in script.
    const settings = page.locator('nav [data-page=settings]');
    for (let i = 0; i < 8 && !await settings.evaluate(el => el.matches(':focus-visible')); ++i)
        await page.keyboard.press('Tab');
    const outlined = await settings.evaluate(el => {
        const style = el.ownerDocument.defaultView.getComputedStyle(el);
        return el.matches(':focus-visible') && style.outlineStyle !== 'none' && parseFloat(style.outlineWidth) > 0;
    });
    assert.ok(outlined, 'Settings lacks a visible keyboard focus outline');
    await page.keyboard.press('Enter');

    // Finish in English so every selection changes the language.
    for (const lang of languages) {
        if (lang !== languages[0]) await settings.click();
        const strings = require('../www/locales/' + lang + '.json');
        await page.locator('#sd-format:disabled').waitFor();
        await page.locator('#lang-select').selectOption(lang);
        await page.locator('html[lang="' + lang + '"]').waitFor();
        assert.equal(await page.getByLabel(strings['web.settings.language']).inputValue(), lang);
        await checkHeadings(page, strings['web.nav.settings'], [strings['web.settings.auth'], 'Wi-Fi', 'microSD']);
        assert.equal(await page.getByRole('heading', { name: strings['web.settings.language'], exact: true }).count(), 0);
        await checkLayout(page, wide);
        if (!wide && (lang === 'de' || lang === 'fr')) await checkReverseFocus(page, strings);

        await page.getByRole('link', { name: strings['web.nav.jobs'], exact: true }).click();
        await page.locator('nav [data-page=jobs][aria-current=page]').waitFor();
        await page.locator('#jobs-history').getByText('sample.gcode', { exact: true }).waitFor();
        await page.locator('#jobs-history').getByText(strings['web.jobs.result.error'], { exact: true }).waitFor();
        assert.equal(await page.locator('#jobs-current').textContent(), strings['web.jobs.no_current']);
        await checkHeadings(page, strings['web.nav.jobs'], [
            strings['web.jobs.current'], strings['web.jobs.pending'], strings['web.jobs.history']
        ]);
        await checkLayout(page, wide);
        await checkMotion(page, strings);

        await page.getByRole('link', { name: strings['web.nav.about'], exact: true }).click();
        await checkHeadings(page, strings['web.nav.about'], [strings['web.about.title']]);
        await page.getByRole('link', { name: strings['web.about.notices'], exact: true }).waitFor();
        await checkLayout(page, wide);
        await page.getByRole('link', { name: strings['web.nav.status'], exact: true }).click();
        await checkHeadings(page, strings['web.nav.status'], [
            strings['web.status.progress'], strings['web.status.temperatures'], strings['web.status.position'] + ' (mm)'
        ]);
        assert.deepEqual(errors, []);
    }
    await checkError(page, require('../www/locales/en.json'), settings);
    // Playwright cannot emulate contrast themes in WebKit.
    if (page.context().browser().browserType().name() !== 'webkit') await checkContrastTheme(page, settings);
    await checkPreferences(page, require('../www/locales/en.json'), settings);
    await checkConnectionFocus(page, settings);
    await checkErrorSpace(page);
    assert.deepEqual(errors, []);
}

module.exports = async function checkBrowsers(tlsPort) {
    for (const engine of [chromium, firefox, webkit]) {
        const browser = await engine.launch();
        try {
            for (const viewport of [{ width: 360, height: 740 }, { width: 1280, height: 800 }]) {
                const label = [engine.name(), browser.version(), viewport.width + 'x' + viewport.height].join(' ');
                const page = await browser.newPage({ viewport, ignoreHTTPSErrors: true });
                try {
                    await checkPage(page, 'https://127.0.0.1:' + tlsPort, viewport.width > 740);
                    console.log('PASS:', label, languages.join(' '));
                } catch (error) {
                    throw new Error(label, { cause: error });
                } finally {
                    await page.close();
                }
            }
        } finally {
            await browser.close();
        }
    }
};
