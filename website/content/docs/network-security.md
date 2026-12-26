---
title: Network security
kicker: "02 // Using Deneb"
subtitle: "Who on your network can control a Deneb printer, what a Web password protects, and what it does not."
badge: "Trusted LAN only"
badgeType: warn
audience: "Everyone who puts Deneb on a network"
weight: 70
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Deneb is for a trusted local network</p>
  <p>Use Deneb only on a network you control, where everyone who can connect may also operate the printer. Do not forward ports to it, put it on a guest or public network, or expose it to the internet. The printer has no firewall.</p>
</div>

This page summarizes the Deneb firmware image under development (not yet installable or target-tested). For the full CI-checked table of listeners, routes, and limits, see [docs/SECURITY_MODEL.md](https://github.com/jatmn/Deneb/blob/main/docs/SECURITY_MODEL.md).

## What anyone on your network can do

These work without a password, even when a Web UI password is set:

- **Print from Cura:** upload and start prints, pause/resume/abort jobs, clear queued jobs, and save material profiles (up to 128 KiB) to an approved microSD card. Cura uses plain HTTP on port 80, so this traffic is unencrypted.
- **Read printer state:** temperatures, current job, Cura job list, system info, whether Ethernet and Wi-Fi are connected, and the last 20 lines of the system log.
- **Discover the printer:** Deneb announces itself via mDNS (`_ultimaker._tcp.local.`) with its name, IP address, and an identifier derived from its MAC address. The default name ends in the last four digits of that address, and the printer ID that anyone on the LAN can read contains the whole Ethernet address.

## Before setup and in Open Access

On first visit to the Web UI, you use a one-use pairing code to set a **Web password** or choose **Open Access**. Anyone who can touch the printer's screen can create one under **Settings → Access and storage → Web UI pairing code**. It lasts five minutes, and a new code replaces the last one. On a printer console, `deneb-api --pair` prints one too.

- **Before setup:** the REST API allows reading status and cancelling a print, and refuses other controls, uploads, and settings changes. **Cura routes still accept prints**, so keep the printer on a trusted LAN from first boot.
- **In Open Access:** anyone on the LAN can also use HTTPS to:
  - heat the nozzle/bed, move axes, upload/start/pause/cancel prints, and read print history;
  - browse USB folders, save copies to microSD, list or delete saved uploads, and toggle touchscreen sounds or G-code warnings;
  - change Wi-Fi settings (which can disconnect the printer), restart the printer, or reformat the microSD card (once a formatter build exists);
  - **enable SSH and log in as `root` with the public default password `deneb`**, gaining full control of the printer. SSH starts off after install—change the SSH password before turning it on. (Changing the SSH password in Open Access still requires a fresh pairing code.)
- **Switching SSH off** refuses new sign-ins. Someone who is already signed in stays connected until they leave or the printer restarts.

## What a Web password protects

Setting a Web password (accepted only over HTTPS) requires sign-in for Web UI controls, settings, live SSE status feeds, saved print history, saved upload management, USB browsing/copying, touch sounds, and administration actions.

- **What it does not protect:** Cura printing, Cura material uploads, and public status reads.
- **Session lifetime & lockout:** sign-ins last up to 30 days (cleared on API restart). Five wrong passwords in 60 seconds pause new sign-ins for 15 seconds across all LAN clients (existing sessions, the touchscreen, and Cura keep working).
- **API clients:** programs that sign in with HTTP Digest over HTTPS (user `operator`, the Web password) share this pause. If one keeps failing, stop it and correct its password; you can sign in again after at most 15 seconds. If the password is correct, sign in to the Web UI once: after an update from an early build, that sign-in turns Digest back on.
- **API pairing in Open Access:** credentials that a program gets from the API while Open Access is on stop working when you switch the Web password back on. Pair the program again from a signed-in session. If you use the user `operator` instead, sign in to the Web UI once to turn it back on. Earlier builds kept such credentials. If the printer ever used Open Access on an earlier build, set a new Web password once after the update, even if you had already switched back to a password. That ends every earlier API pairing.
- **Changing access settings:** changing the password or switching to/from Open Access ends other browser sessions and live feeds; the current tab reconnects. Pending Web uploads awaiting dispatch are discarded, while active prints and Cura uploads continue.
- **Save notices:** **Access unchanged** means previous rules still apply (get a new pairing code if required). **Save unconfirmed** means the change is active now but may not survive a power cut—check again after reboot.

## HTTPS and the browser warning

The Web UI uses HTTPS with a self-signed certificate generated on the printer. HTTPS encrypts browser traffic on the LAN, but it does not decide who may use the printer. Compare its SHA-256 fingerprint under **Settings → Network** on the touchscreen before entering a password ([step-by-step](/docs/web-ui/#the-first-browser-warning)). Plain HTTP page requests redirect to HTTPS, and Web actions/passwords are refused over HTTP.

## Checking for updates

**Check for update** is off by default and absent on RAM builds. On installed developer builds compiled with `--release-check`, pressing the button in Settings makes one HTTPS request to `https://deneb3d.dev/firmware/stable.txt` (verifying TLS certificate and hostname, sending no printer ID or credentials, though the site sees your public IP). Deneb never checks automatically, and never downloads or installs firmware from this check.

## Digital Factory

Digital Factory is off after install. When paired from the touchscreen:

- Anyone with access to that UltiMaker account can start, pause, resume, and abort prints and rename the printer from outside your LAN (renaming updates printer name and hostname without changing saved Wi-Fi credentials).
- Digital Factory cannot trigger firmware updates on Deneb; update requests are rejected.
- If the cloud link opens without a reply within 30 seconds, the printer retries automatically using the saved pairing (if Digital Factory demands a new PIN on a later retry, the printer disconnects until you tap **Connect** again).
- Tap **Disconnect** on the touchscreen and wait for **Disconnected** to end pairing; active prints keep running.

## Knowing when someone used it

Tap the **LAN request** badge on Status within 15 seconds of a control attempt, or open **Maintenance → Diagnostics → LAN requests** (or **Settings → LAN requests** in the Web UI) to view the five latest write attempts, newest first.

- **What each entry shows:** age, API group (such as **Cura API**), HTTP method (`POST`, `PUT`, `DELETE`), and **Routed** or **Denied**. **Routed** only means the request reached a handler—check Status before assuming the printer acted.
- **What is not recorded:** sender IP, username, filenames, request payloads, reads, sign-ins, material saves, or requests rejected by lighttpd. The ring buffer holds 128 entries and clears on reboot.

## Related

- [Browser Web UI](/docs/web-ui/)
- [Cura plugin setup](/docs/cura/)
- [Installing Deneb](/docs/quick-start/)
