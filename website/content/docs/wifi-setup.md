---
title: Wi-Fi setup
kicker: "03 // Network Setup"
subtitle: "Join an existing WPA2/WPA3 network on screen, over Ethernet, or with a plain-text wifi.txt file on a FAT32 USB drive—no captive portal."
badge: "Interactive wifi.txt builder"
badgeType: ok
audience: "Wireless LAN"
artifact: "wifi.txt"
weight: 90
---

Deneb joins an existing Wi-Fi network as a client (no access point or captive portal). Choose whichever method fits your setup:

1. **On the touchscreen** (installed build) — enter SSID and password directly.
2. **Over Ethernet in the Web UI** (installed build) — configure Wi-Fi from a browser.
3. **Via `wifi.txt` on USB** — works for static IP, custom DNS, hostname, NTP, or batch setup.

Related: [Ethernet setup](/docs/ethernet-setup/), [wifi.txt template](https://github.com/jatmn/Deneb/blob/main/ui/wifi.txt.example).

## Set up Wi-Fi on the touchscreen

Available on the installed build after completing initial setup (unavailable in the RAM preview and retired two-file install; computer tests only):

1. When the printer is idle, open **Settings → Network → Set up Wi-Fi**.
2. Enter the exact network name (1–32 printable ASCII characters) and tap the check mark.
3. Enter the password (8–63 printable ASCII characters) and tap the check mark.
4. Verify the network name and tap **Save WPA2** or **Save WPA3** to match your router. Tap **×** or **Cancel** to leave saved settings unchanged.

Reopen **Network** to confirm it connected. If settings saved but Wi-Fi did not reload, restart the printer when idle.

## Setup over Ethernet

On the installed build, connect Ethernet, verify the printer's [HTTPS certificate](/docs/web-ui/#the-first-browser-warning), and open **Settings → Wi-Fi** in the [Web UI](/docs/web-ui/) to enter your SSID and WPA2/WPA3 password. In Open Access, anyone on the LAN can change this setting.

## Interactive `wifi.txt` builder

Generate a clean UTF-8 (no BOM) `wifi.txt` locally in your browser—nothing leaves your computer. Copy it to the root of a FAT32 USB drive and import via **Settings → Network → Load WiFi Settings from USB**.

<div class="deneb-builder" data-net-builder="wifi">
  <div class="deneb-builder-bar">
    <span class="deneb-builder-title">wifi.txt generator</span>
    <div class="deneb-builder-presets" role="group" aria-label="Wi-Fi presets">
      <button type="button" class="deneb-filter-btn is-active" data-preset="wpa2" aria-pressed="true">WPA2 Home</button>
      <button type="button" class="deneb-filter-btn" data-preset="static" aria-pressed="false">Static + NTP</button>
      <button type="button" class="deneb-filter-btn" data-preset="wpa3" aria-pressed="false">WPA3 SAE</button>
      <button type="button" class="deneb-filter-btn" data-preset="open" aria-pressed="false">Open</button>
    </div>
  </div>
  <div class="deneb-builder-body">
    <div class="deneb-builder-form">
      <div class="deneb-field">
        <label for="wifi-ssid">SSID (required)</label>
        <input id="wifi-ssid" type="text" data-field="ssid" value="MyHomeWiFi" maxlength="32" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-pass">Password</label>
        <input id="wifi-pass" type="text" data-field="password" value="MySecretPassword" maxlength="127" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-enc">Encryption</label>
        <select id="wifi-enc" data-field="encryption">
          <option value="auto" selected>Auto (psk2 if password set)</option>
          <option value="psk2">psk2 (WPA2-Personal)</option>
          <option value="sae">sae (WPA3-Personal)</option>
          <option value="psk">psk (WPA-Personal)</option>
          <option value="none">none (Open)</option>
          <option value="wep">wep (Legacy)</option>
        </select>
      </div>
      <div class="deneb-field">
        <label for="wifi-country">Country code</label>
        <input id="wifi-country" type="text" data-field="country" value="US" maxlength="2" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-host">Hostname (optional)</label>
        <input id="wifi-host" type="text" data-field="hostname" placeholder="Printer-3D-01" maxlength="63" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-ip">Static IP (optional)</label>
        <input id="wifi-ip" type="text" data-field="ip" placeholder="192.168.1.100" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-mask">Netmask (static IP only)</label>
        <input id="wifi-mask" type="text" data-field="netmask" placeholder="255.255.255.0" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field">
        <label for="wifi-gw">Gateway (static IP only)</label>
        <input id="wifi-gw" type="text" data-field="gateway" placeholder="192.168.1.1" maxlength="47" autocomplete="off">
      </div>
      <div class="deneb-field is-full">
        <label for="wifi-dns">DNS server(s) (static IP only, space-separated)</label>
        <input id="wifi-dns" type="text" data-field="dns" placeholder="8.8.8.8 8.8.4.4" maxlength="127" autocomplete="off">
      </div>
      <div class="deneb-field is-full">
        <label for="wifi-ntp">NTP server(s) (blank keeps existing)</label>
        <input id="wifi-ntp" type="text" data-field="ntp" placeholder="0.us.pool.ntp.org 1.us.pool.ntp.org" maxlength="127" autocomplete="off">
      </div>
    </div>
    <div class="deneb-builder-preview">
      <div class="deneb-builder-preview-head">
        <span>USB_ROOT/wifi.txt</span>
        <div class="deneb-builder-actions">
          <button type="button" class="deneb-builder-btn" data-builder-copy data-label="Copy">Copy</button>
          <button type="button" class="deneb-builder-btn is-primary" data-builder-download>Download</button>
        </div>
      </div>
      <pre class="deneb-builder-code" data-builder-output>ssid=MyHomeWiFi
password=MySecretPassword
country=US
</pre>
      <p class="deneb-builder-status" data-builder-status role="status" aria-live="polite" hidden></p>
      <div class="deneb-builder-foot">Runs 100% locally in your browser · UTF-8 (no BOM) · LF line endings</div>
    </div>
  </div>
</div>

## Supported `wifi.txt` fields

Use `key=value`, one per line (keys are case-insensitive; `#` or `;` starts a comment). Omit `ip=` to use DHCP.

| Field | Required | Description | Default |
| --- | --- | --- | --- |
| `ssid` | Yes | Network name (case-sensitive, 1–32 bytes) | — |
| `password` | If encrypted | See [Password rules](#password-rules) | (empty) |
| `encryption` | No | See [Encryption types](#encryption-types) | `psk2` with password, else `none` |
| `country` | No | 2-letter regulatory code (e.g. `US`) | `US` |
| `hostname` | No | Up to 63 chars (`A-Z`, `0-9`, `-`, `.`) | (unchanged: `Deneb-2C-` and four digits after install) |
| `ip` | No | Static IPv4 address | (DHCP) |
| `netmask` | No | Subnet mask (static IP only) | `255.255.255.0` |
| `gateway` | No | Default gateway (static IP only) | (empty) |
| `dns` | No | Space-separated DNS IPv4 addresses (static IP only) | (from DHCP) |
| `ntp` | No | Space-separated NTP servers (shared with Ethernet; omitted keeps existing list) | (unchanged) |

A new `hostname` is used as soon as the import finishes. The touchscreen, the API and Cura show it without a restart. If Cura already found the printer, click **Refresh** in its **Connect via Network** window.

If you see [WiFi saved but time sync did not restart](/images/screens/wifi-time-sync.png), your Wi-Fi settings are saved—restart when idle to retry time sync.

Older Deneb images used `Ultimaker-2C` as the Wi-Fi name when `wifi.txt` had no `hostname`. An update removes that name unless it is the printer's hostname too. If you chose it yourself and later gave the printer another name with `eth.txt`, import `wifi.txt` with `hostname=Ultimaker-2C` again, then `eth.txt`.

### Encryption types

| Value | Alias for | Description |
| --- | --- | --- |
| `psk2` | — | WPA2-Personal (most common; aliases: `wpa2`, `wpa2-psk`) |
| `sae` | — | WPA3-Personal (aliases: `wpa3`, `wpa3-sae`) |
| `psk` | — | WPA-Personal (older; aliases: `wpa`, `wpa1`, `wpa-psk`) |
| `none` | — | Open network, no password (alias: `open`) |
| `wep` | — | Legacy WEP (not recommended) |

### Password rules

| Encryption | Accepted password |
| --- | --- |
| `psk2`, `psk` | 8–63 printable ASCII characters, or 64 hex digits |
| `sae` | Required; any characters except control characters |
| `wep` | 5 or 13 printable ASCII characters, or 10 or 26 hex digits |
| `none` | Must be empty |

### Field name aliases

| Setting | Accepted keys |
| --- | --- |
| SSID | `ssid` |
| Password | `password`, `pass`, `key`, `psk` |
| Encryption | `encryption`, `encr`, `auth`, `security` |
| IP address | `ip`, `ip_address`, `ipaddress`, `static_ip` |
| Netmask | `netmask`, `mask`, `subnet` |
| Gateway | `gateway`, `gw`, `router` |
| DNS | `dns`, `nameserver`, `dns_server` |
| NTP server | `ntp`, `ntp_server`, `ntpserver`, `timeserver`, `time_server` |
| Hostname | `hostname`, `host`, `name`, `device_name`, `printer_name` |
| Country | `country`, `country_code`, `region` |

## Turning off or forgetting Wi-Fi

- **Disable temporarily:** toggle **WiFi** off under **Settings → Network** (keeps your saved credentials).
- **Remove saved network:** when idle, choose **Forget Wi-Fi** and confirm (installed build). This turns Wi-Fi off and clears the saved SSID and password without changing Ethernet or the USB file. If the screen warns that Wi-Fi may still be on, restart when idle.

## File and USB rules

- Put `wifi.txt` (exact lowercase name) in the root of the first FAT/FAT32 partition. Close **Print from USB** before importing.
- Maximum file size: 4 KiB; maximum line length: 255 bytes; UTF-8 or ASCII (LF or CRLF; BOM ignored).
- Each setting may appear once (including aliases). Invalid lines or values refuse the whole file without changing saved settings; unknown keys are ignored.
