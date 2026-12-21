---
title: Cura plugin setup
kicker: "02 // Using Deneb"
subtitle: "Drop the prebuilt Deneb plugin into UltiMaker Cura 5.13 to discover your printer over LAN and send prints using the stock UM2+ Connect profile."
badge: "Tested: Cura 5.13"
badgeType: ok
audience: "Desktop slicer users"
artifact: "DenebUM2CNetworkPrinting.curapackage"
weight: 60
---

Use the Deneb plugin so UltiMaker Cura can find your printer on your home or
workshop network and send prints to it.

You download a ready-made file and drop it into Cura. You do not build
anything, and you do not copy this file onto the printer.

Want the build commands, or an explanation of how the connection works? Use
the [Cura technical guide](/docs/cura-technical/).

<div class="deneb-compare" aria-label="Where the Cura plugin goes vs printer firmware files">
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">Goes on your computer</span>
    <h3>Cura desktop plugin</h3>
    <code class="deneb-kv-cmd">DenebUM2CNetworkPrinting.curapackage</code>
    <p>Drag directly into UltiMaker Cura's main window on your desktop computer, then restart Cura.</p>
  </div>
  <div class="deneb-compare-card">
    <span class="deneb-compare-kicker">Stays on the printer</span>
    <h3>Deneb firmware</h3>
    <p>The printer must run Deneb before Cura can connect to it. Deneb cannot be installed yet: see <a href="/docs/quick-start/">Installing Deneb</a>.</p>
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

## Before you start

You need:

- **UltiMaker Cura** on your computer. Deneb's documented tests used
  **Cura 5.13**. Other versions may work, but they have not been fully tested.
- A printer that runs **Deneb**. Deneb cannot be installed yet; see
  [Installing Deneb](/docs/quick-start/). On the retired two-file install,
  the `Deneb_get_started.img` file by itself is not enough.
- Your computer and the printer on the **same trusted network**. The printer
  can use [Wi-Fi](/docs/wifi-setup/) or [Ethernet](/docs/ethernet-setup/).

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Desktop plugin, not printer firmware</p>
  <p><code>DenebUM2CNetworkPrinting.curapackage</code> is installed on the computer running Cura—do not copy it to the printer's USB drive. Keep the printer on a trusted local network and never expose it to the public internet.</p>
</div>

## 1. Get the plugin file

Open the [Deneb Cura plugin download page](https://github.com/jatmn/Deneb/releases/tag/cura-plugin).

Under **Assets** (expand it if needed), download **DenebUM2CNetworkPrinting.curapackage**.

Keep the name exactly as shown. Do not unzip it or rename it. Save it
somewhere easy to find, such as your Downloads folder.

This file is installed on the computer that runs Cura. Do not put it on the
printer's USB drive. Skip the **Source code** downloads. This is not the
get-started printer image.

## 2. Install the plugin

1. Open Cura and wait for its main window.
   If this is your first time using Cura, finish the welcome setup first.
   You can add a non-networked **UltiMaker 2+ Connect** for now.
2. Open the folder containing **DenebUM2CNetworkPrinting.curapackage**.
3. Drag the file into Cura's main window, over the area showing the build plate.
4. Cura should show a message that the package will be installed after
   restarting.
5. Close Cura completely, then open it again.

The plugin needs that restart before it can help Cura find your printer.
You do not need to copy files into Cura's installation folders.

## 3. Add your printer

1. Turn on your Deneb printer and make sure it has joined your network.
2. In Cura, open **Settings > Printer > Add Printer**.
3. If asked, choose **UltiMaker printer**, then **Add local printer**.
   Use the list of printers found on your network.
4. Look for your printer's name followed by **(Deneb UM2C)**.
   Click **Refresh** if needed.
5. Select it and finish Cura's add-printer prompts.

The plugin lets Cura use its normal **UltiMaker 2+ Connect** profile for the
Deneb printer. You do not need to create a custom printer profile.

## 4. Check the connection

Select the new network printer in Cura. Confirm that its printer type is
**UltiMaker 2+ Connect**, then open **Monitor** to check that Cura can see it.

If you kept an older, non-networked printer entry, make sure the new network
entry is selected when you want to send a job to Deneb.

You do not need to start a print just to check that the plugin is installed
and the printer is connected.

Cura **Monitor** can show a thumbnail for the current local Cura upload
if the UFP includes one. Anyone who can reach the printer's Cura interface
can see that preview, even with a Web password. Use a trusted network.
Restarting the printer's API clears the preview. A missing image does
not mean the upload failed.

## If something does not work

If Cura reports an upload failure, check **Monitor** and the printer
before sending the file again. A lost reply can mean the job was accepted.
On the image under development, an accepted upload replaces a saved print
with the same name. If the printer refuses registration, Deneb restores the
earlier copy. If cleanup fails, check the microSD card before reusing the file.

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3>Cura does not accept the file</h3>
    <p>Check that its name ends in <code>.curapackage</code>, not <code>.zip</code>, and that you dropped it onto the main window. If Cura reports an incompatible package, check your Cura version against Cura 5.13.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>The printer is missing</h3>
    <p>Restart Cura after installing the plugin, confirm both devices are on the same network, then click <strong>Refresh</strong>. Guest networks or a VPN can block mDNS discovery.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Discovery still fails</h3>
    <p>Use <strong>Add printer by IP</strong> in Cura's network-printer list and enter the printer's local IP address shown in its network settings.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Printer shows as offline</h3>
    <p>Confirm you selected the network printer entry rather than an older offline one, and that the printer shows the Deneb touchscreen, not the UltiMaker menu.</p>
  </div>
</div>

For build commands, discovery details, and known limitations, use the
[Cura technical guide](/docs/cura-technical/).
