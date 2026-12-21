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
    // Apply the snapshots together so real status events cannot interleave.
    const transitions = () => page.evaluate(() => {
        const { Deneb, document } = globalThis;
        const live = Deneb.ui.lastStatus;
        const offline = { connected: false, status: 'offline' };
        const outage = { serviceUnavailable: true };
        return [offline, outage, outage, offline, live, live].map(status => {
            Deneb.liveStatus(status);
            return document.activeElement.id || document.activeElement.dataset.page;
        });
    });
    await page.locator('#skip-nav').press('Enter');
    assert.deepEqual(await transitions(),
        ['content', 'connection-link', 'connection-link', 'connection-link', 'content', 'content']);
    await settings.focus();
    assert.deepEqual(await transitions(), Array(6).fill('settings'));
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
        await page.getByRole('link', { name: strings['web.nav.status'], exact: true }).click();
        await checkHeadings(page, strings['web.nav.status'], [
            strings['web.status.progress'], strings['web.status.temperatures'], strings['web.status.position'] + ' (mm)'
        ]);
        assert.deepEqual(errors, []);
    }
    await checkConnectionFocus(page, settings);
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
