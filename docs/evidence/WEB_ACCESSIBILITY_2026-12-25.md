# Accessibility scan of the Web pages

**SOURCE + HOST** on 2026-12-25. The generated image pages ran against the
stub backend over loopback HTTPS, in headless browsers on a PC. No printer
was used, and nobody used the pages with a screen reader.

## What was scanned

[axe-core](https://github.com/dequelabs/axe-core) 4.12.1 checked its WCAG
2.2 A and AA rules and its best-practice rules in Chromium: seven pages
(Status, Jobs, Control, Settings, About, setup and sign-in), eight printer
states from idle to a fault and an outage, 360 and 1280 pixels wide, in
the light and the dark theme, as loaded and with every hidden panel shown.
That is 448 checks. axe-core is not part of the repository.

A scan finds only part of the problems, so the pages were also looked at
in a contrast theme of the operating system, with wide text spacing at
320 pixels in German and French, and with the keyboard.

## What changed

| Found | Now |
| --- | --- |
| Fields and switches had an outline of 1.4:1 against the page. WCAG asks for 3:1 | At least 3:1 on every background in both themes. A [test](../../web/tests/test_ui_motion.cjs) calculates it from the style sheet |
| In a contrast theme, all pages in the navigation looked selected, a switch did not show whether it was on, and progress bars were empty | The current page, the switches and the progress show |
| An error covered the navigation and disappeared after 3 seconds | It stays at the bottom of the window, or right below the content of a short page, until **Dismiss** or the next button or link. It moves nothing on the page, and everything can be scrolled clear of it. **Dismiss** has a focus outline of at least 6:1 and returns the keyboard focus to the button that was used |
| Password managers could not tell a new password from the current one | The fields for a new password say so |
| The message about a lost connection had a role that its element may not have | A plain element with that role |

## Result

The scan finds no WCAG failure. Two best-practice notes remain: while the
Web service does not answer, the page has no main section and no heading,
because only the message with the link to the help page is left.

Wide text spacing cuts nothing off and needs no sideways scrolling.

With an error on screen, all 272 links, buttons and fields of the seven
pages were focused one after the other in German, at 360 by 740, 320 by
568, 740 by 320 and 1280 by 800 pixels. None stayed under the error or
the navigation.

The [browser check](../WEB_UI.md#optional-browser-smoke-test) now covers
the error message, and the contrast theme in Chromium and Firefox. It
passed in both. WebKit was not run, because the test computer lacks its
system libraries.

## Open

- A person using a screen reader.
- The pages on a printer, in Safari and on a phone.
