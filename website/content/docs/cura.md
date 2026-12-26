---
title: Cura plugin setup
kicker: "02 // Using Deneb"
subtitle: "Drop the prebuilt Deneb plugin into UltiMaker Cura to discover your printer over LAN using the stock UM2+ Connect profile."
badge: "Tested: Cura 5.13 and 5.14.1"
badgeType: ok
audience: "Desktop slicer users"
artifact: "DenebUM2CNetworkPrinting.curapackage"
weight: 60
---

Install the Deneb plugin in UltiMaker Cura on your computer so Cura can discover your printer on your local network and send prints directly. For API internals and building the plugin from source, see the [Cura technical guide](/docs/cura-technical/).

<div class="deneb-compare" aria-label="Where the Cura plugin goes vs printer firmware files">
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">Goes on your computer</span>
    <h3>Cura desktop plugin</h3>
    <code class="deneb-kv-cmd">DenebUM2CNetworkPrinting.curapackage</code>
    <p>Drag directly into UltiMaker Cura's main window on your computer, then restart Cura. Do not copy this file to the printer's USB drive.</p>
  </div>
  <div class="deneb-compare-card">
    <span class="deneb-compare-kicker">Stays on the printer</span>
    <h3>Deneb firmware</h3>
    <p>The printer must run Deneb before Cura can connect. Deneb cannot be installed yet—see <a href="/docs/quick-start/">Installing Deneb</a>.</p>
  </div>
</div>

<div class="deneb-arch-flow" aria-label="4-step Cura setup overview">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 01</span>
    <span class="deneb-arch-node-title">Download package</span>
    <span class="deneb-arch-node-desc">Grab <code>.curapackage</code> from the <code>cura-plugin</code> release.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 02</span>
    <span class="deneb-arch-node-title">Drag into Cura</span>
    <span class="deneb-arch-node-desc">Drop onto Cura's build plate area, then restart Cura completely.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 03</span>
    <span class="deneb-arch-node-title">Add local printer</span>
    <span class="deneb-arch-node-desc">Pick <strong>(Deneb UM2C)</strong> from discovered LAN printers.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 04</span>
    <span class="deneb-arch-node-title">Check Monitor</span>
    <span class="deneb-arch-node-desc">Confirm profile is <strong>UltiMaker 2+ Connect</strong> and online.</span>
  </div>
</div>

## Requirements

- **UltiMaker Cura 5.13 or 5.14.1** on your computer. Cura 5.14.1 was tested on Linux with an emulated printer only, both with a printer that Cura finds on the network and with one added by IP. Other versions may work but are untested.
- A printer running **Deneb** on the **same trusted local network** ([Wi-Fi](/docs/wifi-setup/) or [Ethernet](/docs/ethernet-setup/)). Keep the printer off guest networks and the public internet.

## 1. Download the plugin

1. Open the [Deneb Cura plugin release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin).
2. Under **Assets**, download `DenebUM2CNetworkPrinting.curapackage` (skip the source code archives).
3. Keep the `.curapackage` filename intact—do not unzip or rename it.

## 2. Install the plugin

1. Open Cura (if it is your first run, finish the welcome wizard first).
2. Drag `DenebUM2CNetworkPrinting.curapackage` into Cura's main window over the build plate.
3. Close Cura completely and reopen it so the plugin loads.

## 3. Add your printer

1. Power on your Deneb printer and make sure it has joined your network.
2. In Cura, open **Settings → Printer → Add Printer**.
3. Choose **UltiMaker printer → Add local printer**.
4. Select your printer named `<name> (Deneb UM2C)` (click **Refresh** if needed) and finish the prompt. The name is `Deneb-2C-` and the last four digits of the printer's Ethernet address, unless you changed it. If your printer is not in the list, see [Troubleshooting](#troubleshooting): you can also add it by IP address.

The plugin maps Deneb to Cura's stock **UltiMaker 2+ Connect** profile—no custom machine profile is needed.

## 4. Verify the connection

Select the new network printer in Cura, confirm the printer type is **UltiMaker 2+ Connect**, and open **Monitor** to verify it shows online.

- Cura **Monitor** displays a thumbnail for the current local Cura upload when the `.ufp` includes one (visible to anyone on the LAN; cleared on API restart; a missing preview does not mean the upload failed).
- **Manage in browser** opens **Jobs** and **Manage printer** opens **Status** in the [Web UI](/docs/web-ui/). Both open **Jobs** if you set `deneb.mdns.firmware` to `7.0.2` or later. Your browser warns about the certificate the first time.
- If Cura reports an upload error, check **Monitor** and the printer before re-sending—a lost reply can mean the job was already accepted.
- **Abort** in Cura's upload message only stops what has not left your computer yet. The printer can already have a small file and still start it. Check **Monitor**, and abort the print there.
- If Cura sent the file but the printer shows **Storage fault** and does not start, do not send it again. Check the microSD card, then start the file from **Print from USB → Saved jobs** on the touchscreen.
- Deneb refuses a print when the size in the file header is incomplete, unreadable, or outside 223 × 220 × 205 mm. Cura counts travel moves in that size, so a part of almost full height can go over the limit. If **Z Hop When Retracted** is on, turn it off or leave room for the hop. A **One at a Time** print always ends with a lift of 5 mm, whatever that setting is: leave 5 mm free above the tallest part.

## Troubleshooting

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3>Cura rejects the file</h3>
    <p>Make sure the file ends in <code>.curapackage</code> (not <code>.zip</code>), was dropped onto Cura's main window, and that you are running Cura 5.13 or 5.14.1.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Printer is missing</h3>
    <p>Restart Cura after installing the plugin, confirm both devices are on the same LAN, and click <strong>Refresh</strong>. Guest Wi-Fi or VPNs can block mDNS.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Discovery still fails</h3>
    <p>Use <strong>Add printer by IP</strong> in Cura and enter the IP address shown under <strong>Settings → Network</strong> on the printer.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Could not upload the data</h3>
    <p>Cura shows this for every refusal. The printer takes no new job while it prints, while another job waits for an answer, until you confirm <strong>Print removed</strong> on the touchscreen, or when the microSD card is full. It also refuses an upload of more than 50 MiB and a print <a href="#4-verify-the-connection">larger than the build volume</a>.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Monitor stands still</h3>
    <p>Restart Cura. It stops updating <strong>Monitor</strong> when you click <strong>Refresh</strong> in <strong>Add Printer</strong> while the printer is connected. The print goes on.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Printer shows offline</h3>
    <p>Confirm you selected the network printer entry (not an older non-networked entry) and that the printer is running the Deneb touchscreen. After the printer gets another IP address, Cura usually finds it again by itself in about a minute. If it does not, restart Cura. A printer that you added by IP keeps its old address: add it again with the new one.</p>
  </div>
</div>

For discovery internals, REST endpoints, and building from source, see the [Cura technical guide](/docs/cura-technical/).
