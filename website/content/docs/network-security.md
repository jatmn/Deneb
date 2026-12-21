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
  <p>Use Deneb only on a network you control, where everyone who can connect may also operate the printer. Do not forward a port to it, put it on a guest or public network, or expose it to the internet. The printer has no firewall.</p>
</div>

This page describes the Deneb firmware image that is being built. It
cannot be installed yet, and none of this has been tested on an
installed printer. The details are in the
[security model](https://github.com/jatmn/Deneb/blob/main/docs/SECURITY_MODEL.md),
which an automatic check compares with the printer's configuration.

## What anyone on your network can do

These need no password, even when you set one for the Web UI:

- **Print from Cura.** Upload and start a print, pause, resume or abort
  it, remove a queued job, and save material profiles to the printer's
  microSD card. Cura talks to the printer over plain HTTP, so this
  traffic is not encrypted.
- **Read the printer's state.** Temperatures, the current job, the Cura
  job list, system information and the last lines of the system log.
- **Find the printer.** It announces itself to Cura on the local network
  with its name, address and an identifier made from its network
  hardware address.

## Before setup and in Open Access

The first time you open the Web UI you choose a password or **Open
Access**. Until you choose, the REST API lets anyone on your network
check status and cancel a print. It refuses other printer controls,
print uploads and changes to Wi-Fi or SSH. **Cura can still start
prints**, so keep the printer on a trusted network from the start.

With Open Access, anyone on your network can also:

- heat the bed and nozzle, move the print head, and
  upload, start, pause and cancel prints from a browser or a script;
- change the Wi-Fi network the printer uses, which can take it off your
  network;
- erase the microSD card after a confirmation, once a build can format
  cards (none can yet);
- **switch SSH on and log in as `root` with the public default password
  `deneb`**, which gives full control of the printer. SSH is off after
  an install. Change the SSH password before you switch it on.

Choosing a password or Open Access needs a one-use code from the printer's
console. Changing the SSH password under Open Access needs the same code.

In Open Access, anyone on your network can list saved G-code uploads
in **Jobs**. When the printer is idle, they can permanently delete
those files from the microSD card.

## What a Web password protects

On installed builds with USB browsing and the Web pages enabled,
**Open Access** lets anyone on your network use HTTPS to browse folders
and see print filenames on the printer's USB drive. After an idle check,
they can save a copy to the approved microSD card. Saving a copy does
not start a print. Set a Web password to require sign-in for browsing
and copying.

With a Web password, the Web UI's controls, its settings, the live status
feed and the saved print history need you to sign in. The password is
only accepted over HTTPS.

On an installed printer with Web pages enabled, **Open Access** lets
anyone on your network turn touchscreen sounds on or off over HTTPS.
Set a Web password to require sign-in for this change.

It does **not** protect Cura printing, material uploads or reading the
printer's state. A sign-in lasts up to 30 days.

Five wrong passwords within a minute pause new Web sign-ins for
15 seconds for everyone on the network. The sign-in page counts down
and enables **Sign in** again. The page announces the start and end of
the pause to screen readers. Enter your password and try again.
Trying sooner does not restart the timer. Signed-in browsers, the
touchscreen and Cura keep working.

Changing the Web password or switching to or from Open Access ends
previous sign-ins and live status feeds. The tab that saved the setting
reconnects automatically. Other browsers need the new password when
protection is on. Check the printer before retrying a Web upload.
The printer discards uploads still awaiting dispatch, but a print
already sent to the print service continues. Cura uploads also continue.

If the printer reports **Access unchanged**, the previous settings still
apply. Get a new pairing code if the change requires one. **Save
unconfirmed** means the change is active, but it might be lost on a power
cut. Check access after the next restart. If Cura pairing failed at this
stage, pair again to get new credentials.

## HTTPS and the browser warning

The Web UI uses HTTPS with a certificate the printer makes itself, so
your browser warns the first time. HTTPS hides what you send from others
on the network; it does not decide who may use the printer. Compare the
certificate's fingerprint with the one under **Settings → Network** on the
touchscreen before you type a password
([how](/docs/web-ui/#the-first-browser-warning)). If the printer
address is opened with plain HTTP, pages move to HTTPS and passwords and
Web actions are refused.

## Checking for updates

**Check for update** is off by default and unavailable on RAM builds.
If your installed developer build includes it, pressing the button in
Settings asks `https://deneb3d.dev/firmware/stable.txt` for the stable
version. The printer checks the site's certificate and hostname. The
site can see your network's public IP address. The request sends no
printer identifier or credentials and needs no Digital Factory pairing.

Deneb never checks automatically. A test build can show a stable version
but cannot say whether it is newer. The result is informational. No
firmware is downloaded or installed.

## Digital Factory

Digital Factory is off after an install. If you pair the printer with an
UltiMaker account on the touchscreen, whoever controls that account can
start, pause, resume and abort prints and rename the printer from outside
your network. Choose **Disconnect** on the touchscreen and wait for
**Disconnected**. Once the printer accepts the disconnect, it discards
unread messages from that session. Disconnecting does not cancel a print
that has already started.

Renaming changes the printer name and hostname. Your saved Wi-Fi network
and password stay the same.

Digital Factory cannot start or schedule a firmware update on Deneb.
If it still shows an update button, the printer will reject the request.

If the cloud connection opens but Digital Factory sends no confirmation
or pairing prompt within 30 seconds, the printer retries automatically.
You can leave **Settings → Digital Factory** open to watch for a PIN or
the **Connected** status.

Once the printer shows **Connected**, automatic retries use the saved
pairing. If Digital Factory asks for a new PIN during a later automatic
retry, the printer disconnects. Choose **Connect** to pair again.

## Knowing when someone used it

Tap **LAN request** on Status within 15 seconds of an attempt. Later,
open **Maintenance → Diagnostics** on the installed touchscreen and
scroll down to **LAN requests**. You can see up to five attempts, newest
first, with their age, API group and method (POST, PUT or DELETE).

**Denied** means the request failed an access check. **Routed** means
the printer service received it for processing. It can still refuse the
request. Check Status before assuming a print started or stopped.
**Cura API** identifies a group of requests that other clients can also
send. The printer records no sender, address, filename or request data
in this history.

The local record starts over after 128 attempts and clears at reboot.
It excludes status reads, sign-ins, material profile saves and requests
the Web server refuses before they reach the printer service.

## Related

- [Browser Web UI](/docs/web-ui/)
- [Cura plugin setup](/docs/cura/)
- [Installing Deneb](/docs/quick-start/)
