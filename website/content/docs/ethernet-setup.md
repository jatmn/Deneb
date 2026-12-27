---
title: Ethernet setup
kicker: "03 // Network Setup"
subtitle: "Ethernet uses DHCP out of the box—import a plain-text eth.txt file from USB whenever you need a static IP, custom DNS, hostname, or NTP servers."
badge: "Interactive eth.txt builder"
badgeType: ok
audience: "Wired LAN"
artifact: "eth.txt"
weight: 100
---

<div class="deneb-callout">
  <p class="deneb-callout-title">DHCP works out of the box</p>
  <p>Plug in an Ethernet cable and Deneb requests an address via DHCP automatically. You only need <code>eth.txt</code> for static IP, custom DNS, hostname, or NTP settings—and you can switch back anytime with <strong>Settings → Network → Reset Ethernet to DHCP</strong>.</p>
</div>

After **Reset Ethernet to DHCP**, stay on **Network** to see the result and the new address. If you see **Failed to save Ethernet config**, check for pending network edits over SSH. Finish those edits before trying again. If you see **Ethernet saved. Network restart failed.**, restart the printer when idle to apply DHCP.

Related: [Wi-Fi setup](/docs/wifi-setup/), [eth.txt template](https://github.com/jatmn/Deneb/blob/main/ui/eth.txt.example).

## Interactive `eth.txt` builder

Generate a clean UTF-8 (no BOM) `eth.txt` locally in your browser, copy it to the root of a FAT32 USB drive, and import via **Settings → Network → Load Ethernet Settings from USB**.

<div class="deneb-builder" data-net-builder="eth">
  <div class="deneb-builder-bar">
    <span class="deneb-builder-title">eth.txt generator</span>
    <div class="deneb-builder-presets" role="group" aria-label="Ethernet presets">
      <button type="button" class="deneb-filter-btn is-active" data-preset="static" aria-pressed="true">Simple Static</button>
      <button type="button" class="deneb-filter-btn" data-preset="full" aria-pressed="false">Full + NTP</button>
      <button type="button" class="deneb-filter-btn" data-preset="dhcp" aria-pressed="false">Reset to DHCP</button>
    </div>
  </div>
  <div class="deneb-builder-body">
    <div class="deneb-builder-form">
      <div class="deneb-field">
        <label for="eth-ip">Static IP (optional)</label>
        <input id="eth-ip" type="text" data-field="ip" value="192.168.1.100" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="eth-mask">Netmask (static IP only)</label>
        <input id="eth-mask" type="text" data-field="netmask" value="255.255.255.0" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="eth-gw">Gateway (static IP only)</label>
        <input id="eth-gw" type="text" data-field="gateway" value="192.168.1.1" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="eth-host">Hostname (optional)</label>
        <input id="eth-host" type="text" data-field="hostname" placeholder="Printer-3D-01" maxlength="63" autocomplete="off">
      </div>
      <div class="deneb-field is-full">
        <label for="eth-dns">DNS server(s) (static IP only, space-separated)</label>
        <input id="eth-dns" type="text" data-field="dns" value="8.8.8.8" maxlength="127" autocomplete="off">
      </div>
      <div class="deneb-field is-full">
        <label for="eth-ntp">NTP server(s) (blank keeps existing)</label>
        <input id="eth-ntp" type="text" data-field="ntp" placeholder="0.us.pool.ntp.org 1.us.pool.ntp.org" maxlength="127" autocomplete="off">
      </div>
    </div>
    <div class="deneb-builder-preview">
      <div class="deneb-builder-preview-head">
        <span>USB_ROOT/eth.txt</span>
        <div class="deneb-builder-actions">
          <button type="button" class="deneb-builder-btn" data-builder-copy data-label="Copy">Copy</button>
          <button type="button" class="deneb-builder-btn is-primary" data-builder-download>Download</button>
        </div>
      </div>
      <pre class="deneb-builder-code" data-builder-output>ip=192.168.1.100
netmask=255.255.255.0
gateway=192.168.1.1
dns=8.8.8.8
</pre>
      <p class="deneb-builder-status" data-builder-status role="status" aria-live="polite" hidden></p>
      <div class="deneb-builder-foot">Runs 100% locally in your browser · UTF-8 (no BOM) · LF line endings</div>
    </div>
  </div>
</div>

## Supported `eth.txt` fields

Use `key=value`, one per line (keys are case-insensitive; `#` or `;` starts a comment). Omitting `ip=` resets Ethernet to DHCP.

| Field | Description | Example | Default |
| --- | --- | --- | --- |
| `ip` | Static IPv4 address | `ip=192.168.1.100` | (DHCP) |
| `netmask` | Subnet mask (static IP only) | `netmask=255.255.255.0` | `255.255.255.0` |
| `gateway` | Default gateway (static IP only) | `gateway=192.168.1.1` | (empty) |
| `dns` | Space-separated DNS IPv4 addresses (static IP only) | `dns=8.8.8.8 8.8.4.4` | (from DHCP) |
| `hostname` | Device network name (up to 63 chars: `A-Z`, `0-9`, `-`, `.`) | `hostname=MyPrinter` | (unchanged: `Deneb-2C-` and four digits after install) |
| `ntp` | Space-separated NTP servers (shared with Wi-Fi; omitted keeps existing list) | `ntp=0.us.pool.ntp.org` | (unchanged) |

A new `hostname` is used as soon as the import finishes. The touchscreen, the API and Cura show it without a restart. If Cura already found the printer, click **Refresh** in its **Connect via Network** window.

If you see [Ethernet saved but time sync did not restart](/images/screens/ethernet-time-sync.png), your Ethernet settings are saved—restart when idle to retry time sync.

### Field name aliases

| Setting | Accepted keys |
| --- | --- |
| IP address | `ip`, `ip_address`, `ipaddress`, `static_ip` |
| Netmask | `netmask`, `mask`, `subnet` |
| Gateway | `gateway`, `gw`, `router` |
| DNS | `dns`, `nameserver`, `dns_server` |
| NTP server | `ntp`, `ntp_server`, `ntpserver`, `timeserver`, `time_server` |
| Hostname | `hostname`, `host`, `name`, `device_name`, `printer_name` |

## File and USB rules

- Put `eth.txt` (exact lowercase name) in the root of the first FAT/FAT32 partition. You can keep both `wifi.txt` and `eth.txt` on the same stick and import each separately. Close **Print from USB** before importing.
- Maximum file size: 4 KiB; maximum line length: 255 bytes; UTF-8 or ASCII (LF or CRLF; BOM ignored).
- Each setting may appear once (including aliases). Invalid lines or values refuse the whole file without changing saved settings; unknown keys are ignored.
