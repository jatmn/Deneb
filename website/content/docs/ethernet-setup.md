---
title: Ethernet setup
kicker: "03 // Network Setup"
subtitle: "Ethernet uses DHCP out of the box—use a plain-text eth.txt file on a FAT32 USB drive whenever you want static IP, custom DNS, hostname, or NTP servers."
badge: "Interactive eth.txt builder"
badgeType: ok
audience: "Wired LAN"
artifact: "eth.txt"
weight: 100
---

Deneb supports configuring the wired Ethernet interface via a file-based
approach: create an `eth.txt` file on a USB drive, insert it into the printer,
and import via the touchscreen.

Related: [WiFi setup](/docs/wifi-setup/), [UI README](https://github.com/jatmn/Deneb/blob/main/ui/README.md), and the
[eth.txt example template](https://github.com/jatmn/Deneb/blob/main/ui/eth.txt.example).

## Interactive `eth.txt` builder

Generate a clean `eth.txt` locally in your browser, copy it to a FAT32 USB root, and import via **Settings > Network > Load Ethernet Settings from USB**.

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

## Quick Start

1. Create a file called `eth.txt` on a USB drive (FAT32 formatted)
2. Add your desired settings (at minimum, just `ip=` for static):

```ini
ip=192.168.1.100
gateway=192.168.1.1
```

3. Insert USB drive into the printer
4. On the touchscreen: **Settings > Network > Load Ethernet Settings from USB**
5. Wait for confirmation.

<div class="deneb-callout">
  <p class="deneb-callout-title">DHCP by default</p>
  <p>If no <code>eth.txt</code> is present or all IP fields are omitted, the Ethernet interface uses DHCP automatically. You can return to DHCP anytime from <strong>Settings &gt; Network &gt; Reset Ethernet to DHCP</strong>.</p>
</div>

## Supported Fields

All fields use `key=value` format, one per line. Keys are **case-insensitive**.
Lines starting with `#` or `;` are comments. Blank lines are ignored.

### Optional — IP Configuration

If all IP fields are omitted, DHCP is used.

| Field      | Description              | Example                | Default           |
|------------|--------------------------|------------------------|--------------------|
| `ip`       | Static IP address        | `ip=192.168.1.100`     | (DHCP)             |
| `netmask`  | Subnet mask              | `netmask=255.255.255.0`| `255.255.255.0`   |
| `gateway`  | Default gateway          | `gateway=192.168.1.1`  | (empty)            |
| `dns`      | DNS server address(es)   | `dns=8.8.8.8 8.8.4.4` | (from DHCP)        |

### Optional — Device Identity

| Field      | Description              | Example                | Default          |
|------------|--------------------------|------------------------|-------------------|
| `hostname` | Device network name      | `hostname=MyPrinter`   | (unchanged)       |

The hostname is set on both the WAN interface and the system hostname.
Use up to 63 letters, digits, hyphens and dots, not starting or ending
with a hyphen or dot.

### Optional — Time

The examples use the [US NTP pool](https://www.ntppool.org/zone/us).
Leaving out `ntp` keeps the existing time-server list; it does not reset it.
This setting is shared by Ethernet and Wi-Fi. Importing an `ntp` line saves
the new list and restarts the time service so sync uses it.
If you see [Ethernet saved but time sync did not restart](/images/screens/ethernet-time-sync.png),
the network settings are already saved. Restart the printer when it is
idle to retry time sync.

| Field  | Description          | Example                  | Default                |
|--------|----------------------|--------------------------|------------------------|
| `ntp`  | NTP time server(s)   | `ntp=0.us.pool.ntp.org`      | Existing system setting (unchanged)|

Multiple NTP servers can be space-separated: `ntp=0.us.pool.ntp.org 1.us.pool.ntp.org`

## Field Name Aliases

| Setting      | Accepted keys                                          |
|--------------|-------------------------------------------------------|
| IP address   | `ip`, `ip_address`, `ipaddress`, `static_ip`          |
| Netmask      | `netmask`, `mask`, `subnet`                           |
| Gateway      | `gateway`, `gw`, `router`                             |
| DNS          | `dns`, `nameserver`, `dns_server`                     |
| NTP server   | `ntp`, `ntp_server`, `ntpserver`, `timeserver`, `time_server` |
| Hostname     | `hostname`, `host`, `name`, `device_name`, `printer_name`     |

## Examples

### Simple static IP

```ini
ip=192.168.1.100
gateway=192.168.1.1
dns=8.8.8.8
```

### Full static config with hostname and NTP

```ini
hostname=Printer-3D-01
ip=10.0.0.50
netmask=255.255.255.0
gateway=10.0.0.1
dns=10.0.0.1 8.8.8.8
ntp=0.us.pool.ntp.org 1.us.pool.ntp.org
```

### Reset to DHCP (empty file or no ip field)

```ini
# This file resets Ethernet to DHCP
# (omit ip= to use DHCP)
```

Or simply delete `eth.txt` from the USB and use **Settings > Network >
Reset Ethernet to DHCP** on the touchscreen.

## Behavior Notes

- **Default**: Ethernet uses DHCP out of the box.
- **Changing config**: Create a new `eth.txt` and import again. The old static
  config is overwritten.
- **Reset to DHCP**: Use **Settings > Network > Reset Ethernet to DHCP** on the
  touchscreen, or import an `eth.txt` with no `ip=` field.
- **USB drive**: Use a FAT-formatted drive (FAT32 works) and put the file in
  the root of its first partition. The touchscreen mounts the drive
  read-only for the import and unmounts it before it shows the result.
  Close **Print from USB** first; while it is open, the import asks you to.
  A link, folder or other special file named `eth.txt` is refused.
- **File limits**: The file may be up to 4 KiB, and each line up to 255
  bytes. Each setting may appear only once, including under an alias. A
  line without `=`, a control character or a value out of range refuses
  the whole file, and nothing changes. Unknown keys are ignored.
- **File name**: Must be exactly `eth.txt` (case-sensitive on Linux).
- **Encoding**: Use plain ASCII or UTF-8. A byte order mark is ignored. Unix or Windows line endings.
- **Both interfaces**: You can have `wifi.txt` and `eth.txt` on the same USB
  drive. Import them separately via their respective buttons.
