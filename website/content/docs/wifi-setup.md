---
title: Wi-Fi setup
kicker: "03 // Network Setup"
subtitle: "Configure WPA2/WPA3 Wi-Fi, optional static IP, custom hostname, and NTP servers with a plain-text wifi.txt file on a FAT32 USB drive—no captive portal."
badge: "Interactive wifi.txt builder"
badgeType: ok
audience: "Wireless LAN"
artifact: "wifi.txt"
weight: 90
---

Deneb joins an existing network. You can prepare a `wifi.txt` file on a USB
drive and import it on the touchscreen. The installed developer build also
supports direct entry on the printer or setup over Ethernet.

Related: [Ethernet setup](/docs/ethernet-setup/), [UI README](https://github.com/jatmn/Deneb/blob/main/ui/README.md), and
the [wifi.txt example template](https://github.com/jatmn/Deneb/blob/main/ui/wifi.txt.example).

## Set up Wi-Fi on the touchscreen

This option has computer tests only. It is unavailable in the RAM preview
and on the earlier two-file install. Finish and save the printer's initial
setup first.

1. When the printer is idle, open **Settings → Network → Set up Wi-Fi**.
2. Enter the exact network name (SSID), then tap the check mark. Enter
   the password and tap the check mark again. The name accepts 1 to 32
   printable ASCII characters and the masked password accepts 8 to 63.
   Neither can be all spaces.
3. Check the network name. **Save WPA2** or **Save WPA3** replaces the
   saved network and password and asks Wi-Fi to reconnect. Choose the
   type your router uses. This can disconnect the printer. To leave the
   saved settings unchanged, tap **×** on either keyboard or **Cancel**
   before saving.

Reopen **Network** to check whether the printer joined. Saving only
requests a connection. If the setting was saved but reloading failed,
restart the printer when idle.

## Setup over Ethernet

The interactive development build also offers **Settings → Wi-Fi** in
the [Web UI](/docs/web-ui/). Connect by Ethernet and verify the printer's
HTTPS certificate before entering a network name and WPA2 or WPA3
password. Saving requests a reconnect. Check the printer to confirm it
joined. In Open Access, anyone on the local network can change this
setting. This option has computer tests only. The RAM test keeps it off.

## Interactive `wifi.txt` builder

Build and download a clean UTF-8 (no BOM) `wifi.txt` locally in your browser—nothing leaves your computer. Copy it to the root of a FAT32 USB drive and import via **Settings > Network > Load WiFi Settings from USB**.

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
        <input id="wifi-host" type="text" data-field="hostname" placeholder="Ultimaker-2C" maxlength="63" autocomplete="off">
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

## Quick Start

1. Create a file called `wifi.txt` on a USB drive (FAT32 formatted)
2. Add at minimum your network name:

```ini
ssid=MyHomeNetwork
password=MyPassword
```

3. Insert USB drive into the printer
4. On the touchscreen: **Settings > Network > Load WiFi Settings from USB**
5. Wait for confirmation. WiFi will connect automatically.

## Supported Fields

All fields use `key=value` format, one per line. Keys are **case-insensitive**.
Lines starting with `#` or `;` are comments. Blank lines are ignored.

### Required

| Field    | Description                        | Example            |
|----------|------------------------------------|--------------------|
| `ssid`   | WiFi network name (case-sensitive, 1 to 32 bytes) | `ssid=MyNetwork`   |

### Optional — Authentication

| Field        | Description                   | Values                                    | Default  |
|--------------|-------------------------------|-------------------------------------------|----------|
| `password`   | WiFi password                 | See [Password rules](#password-rules)     | (empty)  |
| `encryption` | Authentication type           | See [Encryption Types](#encryption-types) | `psk2` with password, otherwise `none` |
| `country`    | Exactly 2 letters             | `US` (United States), or your country’s code              | `US`     |

### Optional — IP Configuration

If omitted, DHCP is used (the default for most networks).

| Field      | Description              | Example                | Default           |
|------------|--------------------------|------------------------|--------------------|
| `ip`       | Static IP address        | `ip=192.168.1.100`     | (DHCP)             |
| `netmask`  | Subnet mask              | `netmask=255.255.255.0`| `255.255.255.0`   |
| `gateway`  | Default gateway          | `gateway=192.168.1.1`  | (empty)            |
| `dns`      | DNS server address(es)   | `dns=8.8.8.8 8.8.4.4` | (from DHCP)        |

### Optional — Device Identity

| Field      | Description              | Example                | Default          |
|------------|--------------------------|------------------------|-------------------|
| `hostname` | Device network name      | `hostname=MyPrinter`   | `Ultimaker-2C`   |

The hostname appears on the network and in DHCP leases. It is set on both
the WAN interface (`network.wwan.hostname`) and the system hostname
(`system.@system[0].hostname`). Use up to 63 letters, digits, hyphens and dots,
not starting or ending with a hyphen or dot.

### Optional — Time

The examples use the [US NTP pool](https://www.ntppool.org/zone/us).
Leaving out `ntp` keeps the existing time-server list; it does not reset it.
This setting is shared by Wi-Fi and Ethernet. Importing an `ntp` line saves
the new list and restarts the time service so sync uses it.
If you see [WiFi saved but time sync did not restart](/images/screens/wifi-time-sync.png),
the network settings are already saved. Restart the printer when it is
idle to retry time sync.

| Field        | Description                  | Example                         | Default                |
|--------------|------------------------------|---------------------------------|------------------------|
| `ntp`        | NTP time server(s)           | `ntp=0.us.pool.ntp.org`             | Existing system setting (unchanged)|

Multiple NTP servers can be space-separated: `ntp=0.us.pool.ntp.org 1.us.pool.ntp.org`

## Encryption Types

| Value in wifi.txt    | Alias for | Description                |
|----------------------|-----------|----------------------------|
| `psk2`               | —         | WPA2-Personal (most common)|
| `wpa2`               | `psk2`    | WPA2-Personal              |
| `wpa2-psk`           | `psk2`    | WPA2-Personal              |
| `wpa-psk`            | `psk`     | WPA-Personal               |
| `psk`                | —         | WPA-Personal (older)       |
| `wpa`                | `psk`     | WPA-Personal               |
| `wpa1`               | `psk`     | WPA-Personal               |
| `sae`                | —         | WPA3-Personal              |
| `wpa3`               | `sae`     | WPA3-Personal              |
| `wpa3-sae`           | `sae`     | WPA3-Personal              |
| `wep`                | —         | WEP (legacy, not recommended)|
| `none`               | —         | Open network (no password) |
| `open`               | `none`    | Open network               |

If `encryption` is omitted and a `password` is set, WPA2 (`psk2`) is assumed.
If `encryption` is omitted and no `password` is set, open (`none`) is assumed.

## Password rules

The printer refuses a password that the encryption type cannot use.

| Encryption | Password |
|------------|----------|
| `psk2`, `psk` | 8 to 63 printable ASCII characters, or 64 hexadecimal digits |
| `sae` | Required. Any characters except control characters |
| `wep` | 5 or 13 printable ASCII characters, or 10 or 26 hexadecimal digits |
| `none` | Must be empty |

## Field Name Aliases

For convenience, several field names are accepted for the same setting:

| Setting      | Accepted keys                                          |
|--------------|-------------------------------------------------------|
| SSID         | `ssid`                                                |
| Password     | `password`, `pass`, `key`, `psk`                      |
| Encryption   | `encryption`, `encr`, `auth`, `security`              |
| IP address   | `ip`, `ip_address`, `ipaddress`, `static_ip`          |
| Netmask      | `netmask`, `mask`, `subnet`                           |
| Gateway      | `gateway`, `gw`, `router`                             |
| DNS          | `dns`, `nameserver`, `dns_server`                     |
| NTP server   | `ntp`, `ntp_server`, `ntpserver`, `timeserver`, `time_server` |
| Hostname     | `hostname`, `host`, `name`, `device_name`, `printer_name`     |
| Country      | `country`, `country_code`, `region`                           |

## Examples

### Simple WPA2 network (most common)

```ini
ssid=MyHomeWiFi
password=MySecretPassword
```

### Open network (no password)

```ini
ssid=GuestNetwork
encryption=none
```

### Static IP with custom DNS, NTP, and hostname

```ini
ssid=OfficeNetwork
password=OfficePass123
hostname=Printer-3D-01
ip=10.0.0.50
netmask=255.255.255.0
gateway=10.0.0.1
dns=10.0.0.1 8.8.8.8
ntp=0.us.pool.ntp.org 1.us.pool.ntp.org
country=US
```

### WPA3 network with DHCP

```ini
ssid=SecureNetwork
password=WPA3Passphrase
encryption=sae
country=US
```

### WEP legacy network (not recommended)

```ini
ssid=OldRouter
password=abcde
encryption=wep
```

## Behavior Notes

- Wi-Fi starts disabled. Once configured, it tries to reconnect on later
  boots. Deneb runs no access point, captive portal, DHCP server or DNS
  server.

- You can also change the saved network by importing a new `wifi.txt`.

- To turn off Wi-Fi temporarily, open **Settings → Network** on the
  touchscreen and switch off **WiFi**. This keeps the saved network.

- To remove the network, wait until the printer is idle. Select **Forget
  Wi-Fi**, check the network name and confirm. This turns off Wi-Fi and
  removes its saved name and password. Ethernet, static IP preferences
  and the USB file remain unchanged. If the screen reports that Wi-Fi
  may still be on, restart the printer when idle. Set up Wi-Fi again to
  reconnect. This action has computer tests only and is unavailable in
  the RAM preview.

- **USB drive**: Use a FAT-formatted drive (FAT32 works) and put the file in
  the root of its first partition. The touchscreen mounts the drive
  read-only for the import and unmounts it before it shows the result.
  Close **Print from USB** first; while it is open, the import asks you to.
  A link, folder or other special file named `wifi.txt` is refused.

- **File limits**: The file may be up to 4 KiB, and each line up to 255
  bytes. Each setting may appear only once, including under an alias. A
  line without `=`, a control character or a value out of range refuses
  the whole file, and nothing changes. Unknown keys are ignored.

- **File name**: Must be exactly `wifi.txt` (case-sensitive on Linux).

- **Encoding**: Use plain ASCII or UTF-8. A byte order mark is ignored. Use
  Unix or Windows line endings (both work).

- **NTP**: Importing an `ntp` line replaces the saved time-server list and
  restarts the time service. Leaving that line out keeps the existing list; it
  does not restore defaults. This setting is shared by Wi-Fi and Ethernet.
