/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * WiFi setup via USB import.
 * Reads wifi.txt from a USB drive and configures wireless via UCI.
 * No external library dependencies — uses stdio/stdlib/string only.
 */

#include "wifi_setup.h"
#include "net_utils.h"
#include "locale.h"
#include "print_string.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifndef NET_USB_IMPORT_CHILD
/* ------------------------------------------------------------------ */
/* Find wifi.txt on USB                                                */
/* ------------------------------------------------------------------ */

wifi_result_t wifi_setup_find_config(char *path_out, int path_size)
{
    switch (net_find_usb_config("wifi.txt", path_out, path_size)) {
    case NET_USB_CONFIG_FOUND:
        return WIFI_OK;
    case NET_USB_CONFIG_NO_USB:
        return WIFI_ERR_NO_USB;
    case NET_USB_CONFIG_NO_FILE:
    default:
        return WIFI_ERR_NO_FILE;
    }
}
#endif

/* ------------------------------------------------------------------ */
/* Parse wifi.txt                                                      */
/* ------------------------------------------------------------------ */

enum {
    FIELD_SSID = 1u << 0, FIELD_PASSWORD = 1u << 1, FIELD_ENCRYPTION = 1u << 2,
    FIELD_IP = 1u << 3, FIELD_NETMASK = 1u << 4, FIELD_GATEWAY = 1u << 5,
    FIELD_DNS = 1u << 6, FIELD_NTP = 1u << 7, FIELD_HOSTNAME = 1u << 8,
    FIELD_COUNTRY = 1u << 9,
};

static bool is_key(const char *key, const char *const *names)
{
    for (; *names; ++names)
        if (!strcmp(key, *names))
            return true;
    return false;
}

static bool all_hex(const char *text, size_t length)
{
    for (size_t i = 0; i < length; ++i)
        if (!isxdigit((unsigned char)text[i]))
            return false;
    return true;
}

static bool printable_ascii(const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p < 0x20 || *p > 0x7e)
            return false;
    return true;
}

/* The 802.11 limits. Never pass a credential the radio would reject or
 * a network name it would shorten. */
static bool valid_ssid(const char *ssid)
{
    size_t length = strlen(ssid);
    if (!length || length > 32)
        return false;
    for (const unsigned char *p = (const unsigned char *)ssid; *p; ++p)
        if (*p < 0x20 || *p == 0x7f)
            return false;
    return true;
}

static bool valid_password(const char *encryption, const char *password)
{
    size_t length = strlen(password);
    if (!strcmp(encryption, "none"))
        return !length;
    if (!strcmp(encryption, "wep"))
        return ((length == 5 || length == 13) && printable_ascii(password)) ||
               ((length == 10 || length == 26) && all_hex(password, length));
    if (!strcmp(encryption, "sae")) {
        for (const unsigned char *p = (const unsigned char *)password; *p; ++p)
            if (*p < 0x20 || *p == 0x7f)
                return false;
        return length > 0;
    }
    /* WPA passphrase, or the 64-digit hexadecimal key. */
    return (length >= 8 && length <= 63 && printable_ascii(password)) ||
           (length == 64 && all_hex(password, length));
}

static const char *canonical_encryption(const char *value)
{
    static const struct { const char *name, *canonical; } names[] = {
        {"psk2", "psk2"}, {"wpa2", "psk2"}, {"wpa2-psk", "psk2"},
        {"psk", "psk"}, {"wpa", "psk"}, {"wpa1", "psk"}, {"wpa-psk", "psk"},
        {"sae", "sae"}, {"wpa3", "sae"}, {"wpa3-sae", "sae"},
        {"wep", "wep"}, {"none", "none"}, {"open", "none"},
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(value, names[i].name))
            return names[i].canonical;
    return NULL;
}

static bool store_setting(wifi_config_t *cfg, char *country, size_t country_size,
                          const char *key, const char *val, unsigned *seen)
{
    static const char *const password[] = {"password", "pass", "key", "psk", NULL};
    static const char *const encryption[] = {"encryption", "encr", "auth", "security", NULL};
    static const char *const ip[] = {"ip", "ip_address", "ipaddress", "static_ip", NULL};
    static const char *const netmask[] = {"netmask", "mask", "subnet", NULL};
    static const char *const gateway[] = {"gateway", "gw", "router", NULL};
    static const char *const dns[] = {"dns", "nameserver", "dns_server", NULL};
    static const char *const ntp[] = {"ntp", "ntp_server", "ntpserver", "timeserver", "time_server", NULL};
    static const char *const hostname[] = {"hostname", "host", "name", "device_name", "printer_name", NULL};
    static const char *const region[] = {"country", "country_code", "region", NULL};

    if (!strcmp(key, "ssid"))
        return net_take(cfg->ssid, sizeof(cfg->ssid), val, seen, FIELD_SSID);
    if (is_key(key, password))
        return net_take(cfg->password, sizeof(cfg->password), val, seen, FIELD_PASSWORD);
    if (is_key(key, encryption))
        return net_take(cfg->encryption, sizeof(cfg->encryption), val, seen, FIELD_ENCRYPTION);
    if (is_key(key, ip))
        return net_take(cfg->ip_address, sizeof(cfg->ip_address), val, seen, FIELD_IP);
    if (is_key(key, netmask))
        return net_take(cfg->netmask, sizeof(cfg->netmask), val, seen, FIELD_NETMASK);
    if (is_key(key, gateway))
        return net_take(cfg->gateway, sizeof(cfg->gateway), val, seen, FIELD_GATEWAY);
    if (is_key(key, dns))
        return net_take(cfg->dns, sizeof(cfg->dns), val, seen, FIELD_DNS);
    if (is_key(key, ntp))
        return net_take(cfg->ntp_server, sizeof(cfg->ntp_server), val, seen, FIELD_NTP);
    if (is_key(key, hostname))
        return net_take(cfg->hostname, sizeof(cfg->hostname), val, seen, FIELD_HOSTNAME);
    if (is_key(key, region))
        return net_take(country, country_size, val, seen, FIELD_COUNTRY);
    /* Unknown keys are ignored, so newer files still import. */
    return true;
}

wifi_result_t wifi_setup_parse_text(const char *text, size_t length, wifi_config_t *cfg)
{
    char line[WIFI_SETUP_MAX_LINE], country[3] = "";
    char *key, *val;
    unsigned seen = 0;
    int rc;

    memset(cfg, 0, sizeof(*cfg));
    const char *cursor = net_skip_bom(text, &length), *end = cursor + length;
    while ((rc = net_next_setting(&cursor, end, line, sizeof(line), &key, &val)) > 0)
        if (!store_setting(cfg, country, sizeof(country), key, val, &seen)) {
            rc = -1;
            break;
        }
    net_forget(line, sizeof(line));
    if (rc < 0)
        goto invalid;
    if (!cfg->ssid[0])
        goto no_ssid;
    net_str_lower(cfg->encryption);
    const char *encryption = cfg->encryption[0] ? canonical_encryption(cfg->encryption) :
                             cfg->password[0] ? "psk2" : "none";
    if (!encryption || !valid_ssid(cfg->ssid) || !valid_password(encryption, cfg->password))
        goto invalid;
    snprintf(cfg->encryption, sizeof(cfg->encryption), "%s", encryption);
    if ((seen & FIELD_COUNTRY) && (!isalpha((unsigned char)country[0]) ||
                                   !isalpha((unsigned char)country[1]) || country[2]))
        goto invalid;
    snprintf(cfg->country, sizeof(cfg->country), "%c%c",
             (seen & FIELD_COUNTRY) ? toupper((unsigned char)country[0]) : 'U',
             (seen & FIELD_COUNTRY) ? toupper((unsigned char)country[1]) : 'S');
    if ((cfg->ip_address[0] && !net_valid_ipv4(cfg->ip_address)) ||
        (cfg->netmask[0] && !net_valid_ipv4(cfg->netmask)) ||
        (cfg->gateway[0] && !net_valid_ipv4(cfg->gateway)) ||
        (cfg->dns[0] && !net_valid_address_list(cfg->dns)) ||
        (cfg->ntp_server[0] && !net_valid_server_list(cfg->ntp_server)) ||
        (cfg->hostname[0] && !net_valid_hostname(cfg->hostname)))
        goto invalid;
    cfg->valid = true;
    return WIFI_OK;
no_ssid:
    net_forget(cfg, sizeof(*cfg));
    return WIFI_ERR_NO_SSID;
invalid:
    net_forget(cfg, sizeof(*cfg));
    return WIFI_ERR_PARSE;
}

/* ------------------------------------------------------------------ */
/* Apply config via UCI                                                */
/* ------------------------------------------------------------------ */

wifi_result_t wifi_setup_apply(const wifi_config_t *cfg)
{
    int rc;

    if (!cfg || !cfg->valid || cfg->ssid[0] == '\0')
        return WIFI_ERR_NO_SSID;

    /* Enable the radio */
    rc = system("uci set wireless.radio0.disabled='0'");
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    /* Set country code */
    rc = net_uci_option("set", "wireless.radio0.country", cfg->country);
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    /* Configure STA interface */
    rc = net_uci_option("set", "wireless.sta.ssid", cfg->ssid);
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    rc = net_uci_option("set", "wireless.sta.encryption", cfg->encryption);
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    system("uci delete wireless.sta.key 2>/dev/null");

    /* Set password (skip for open networks) */
    if (strcmp(cfg->encryption, "none") != 0 && cfg->password[0] != '\0') {
        rc = net_uci_option("set", "wireless.sta.key", cfg->password);
        if (rc != 0)
            return WIFI_ERR_UCI_FAIL;
    }

    /* Enable STA, disable AP */
    system("uci set wireless.sta.disabled='0'");
    system("uci set wireless.ap.disabled='1'");
    system("uci set wireless.ap.hidden='1'");

    /* Configure network interface (static or dhcp) */
    if (cfg->ip_address[0] != '\0') {
        /* Static IP configuration */
        system("uci set network.wwan.proto='static'");
        system("uci delete network.wwan.gateway 2>/dev/null");
        system("uci delete network.wwan.dns 2>/dev/null");

        net_uci_option("set", "network.wwan.ipaddr", cfg->ip_address);

        if (cfg->netmask[0] != '\0') {
            net_uci_option("set", "network.wwan.netmask", cfg->netmask);
        } else {
            /* Default netmask for static IP */
            system("uci set network.wwan.netmask='255.255.255.0'");
        }

        if (cfg->gateway[0] != '\0') {
            net_uci_option("set", "network.wwan.gateway", cfg->gateway);
        }

        if (cfg->dns[0] != '\0') {
            /* Remove existing DNS entries and add new ones */
            system("uci delete network.wwan.dns 2>/dev/null");
            /* DNS can be space-separated; add each as a separate list entry */
            char dns_copy[WIFI_SETUP_MAX_DNS];
            strncpy(dns_copy, cfg->dns, sizeof(dns_copy) - 1);
            dns_copy[sizeof(dns_copy) - 1] = '\0';
            char *tok = strtok(dns_copy, " ,;");
            while (tok) {
                net_uci_option("add_list", "network.wwan.dns", tok);
                tok = strtok(NULL, " ,;");
            }
        }
    } else {
        /* DHCP (default) */
        system("uci set network.wwan.proto='dhcp'");
        /* Clear any static config leftovers */
        system("uci delete network.wwan.ipaddr 2>/dev/null");
        system("uci delete network.wwan.netmask 2>/dev/null");
        system("uci delete network.wwan.gateway 2>/dev/null");
        system("uci delete network.wwan.dns 2>/dev/null");
    }

    /* Set hostname */
    if (cfg->hostname[0] != '\0') {
        net_uci_option("set", "network.wwan.hostname", cfg->hostname);
        /* Also set system hostname */
        net_uci_option("set", "system.@system[0].hostname", cfg->hostname);
    } else {
        system("uci set network.wwan.hostname='Ultimaker-2C'");
    }

    /* Configure NTP server if specified */
    if (cfg->ntp_server[0] != '\0') {
        /* Remove existing NTP servers and add new ones */
        system("uci delete system.ntp.server 2>/dev/null");
        char ntp_copy[WIFI_SETUP_MAX_NTP];
        strncpy(ntp_copy, cfg->ntp_server, sizeof(ntp_copy) - 1);
        ntp_copy[sizeof(ntp_copy) - 1] = '\0';
        char *tok = strtok(ntp_copy, " ,;");
        while (tok) {
            net_uci_option("add_list", "system.ntp.server", tok);
            tok = strtok(NULL, " ,;");
        }
    }

    /* Commit all changes */
    rc = system("uci commit");
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    /* Restart networking to apply */
    rc = system("(wifi reload; /etc/init.d/network restart) >/dev/null 2>&1");
    if (rc != 0)
        return WIFI_ERR_NET_FAIL;

    /* Reload NTP daemon when import changed time servers (matches UCI apply). */
    if (cfg->ntp_server[0] != '\0') {
        rc = system("/etc/init.d/sysntpd restart >/dev/null 2>&1");
        if (rc != 0)
            return WIFI_ERR_NTP_FAIL;
    }

    return WIFI_OK;
}

/* ------------------------------------------------------------------ */
/* Full import flow                                                    */
/* ------------------------------------------------------------------ */

const char *wifi_setup_import(char *argument, size_t argument_size)
{
    char text[NET_CONFIG_MAX_FILE + 1];
    size_t length;
    wifi_config_t cfg;
    argument[0] = '\0';

    /* Read the whole file first. The drive is unmounted before parsing. */
    net_usb_config_result_t found = net_read_usb_config("wifi.txt", text, sizeof(text), &length);
    if (found != NET_USB_CONFIG_FOUND)
        return net_usb_config_error(found, "network.no_wifi_txt", "network.wifi_parse_error");

    wifi_result_t res = wifi_setup_parse_text(text, length, &cfg);
    net_forget(text, sizeof(text));
    if (res != WIFI_OK)
        return res == WIFI_ERR_NO_SSID ? "network.wifi_no_ssid" : "network.wifi_parse_error";

    const char *key;
    switch (wifi_setup_apply(&cfg)) {
    case WIFI_OK:
        snprintf(argument, argument_size, "%s", cfg.ssid);
        key = "network.wifi_configured_fmt";
        break;
    case WIFI_ERR_UCI_FAIL:
        key = "network.wifi_save_failed";
        break;
    case WIFI_ERR_NET_FAIL:
        key = "network.wifi_restarting";
        break;
    case WIFI_ERR_NTP_FAIL:
        key = "network.wifi_ntp_restart_failed";
        break;
    default:
        key = "network.wifi_setup_failed";
        break;
    }
    net_forget(&cfg, sizeof(cfg));
    return key;
}

/* ------------------------------------------------------------------ */
/* Status queries                                                      */
/* ------------------------------------------------------------------ */

bool wifi_setup_is_configured(void)
{
    /* Check if STA has an SSID configured */
    char buf[128] = {0};

    net_read_command(buf, sizeof(buf),
                     "uci -q get wireless.sta.ssid 2>/dev/null");

    return buf[0] != '\0';
}

bool wifi_setup_is_enabled(void)
{
    char buf[128] = {0};
    int radio_disabled = 1;
    int sta_disabled = 1;

    if (!wifi_setup_is_configured())
        return false;

    net_read_command(buf, sizeof(buf),
                     "uci -q get wireless.radio0.disabled 2>/dev/null");
    if (deneb_parse_int(buf, &radio_disabled) != 0)
        radio_disabled = 1;

    buf[0] = '\0';
    net_read_command(buf, sizeof(buf),
                     "uci -q get wireless.sta.disabled 2>/dev/null");
    if (deneb_parse_int(buf, &sta_disabled) != 0)
        sta_disabled = 1;

    return radio_disabled != 1 && sta_disabled != 1;
}

void wifi_setup_get_status(char *buf, int size)
{
    if (!buf || size <= 0)
        return;

    buf[0] = '\0';

    if (!wifi_setup_is_configured()) {
        snprintf(buf, size, "%s", locale_get("network.wifi_not_configured"));
        return;
    }

    /* Get SSID */
    char ssid[128] = {0};
    net_read_command(ssid, sizeof(ssid),
                     "uci -q get wireless.sta.ssid 2>/dev/null");

    if (!wifi_setup_is_enabled()) {
        if (ssid[0] != '\0')
            locale_format_s(buf, size, "network.wifi_off_fmt", ssid);
        else
            snprintf(buf, size, "%s", locale_get("network.wifi_disabled"));
        return;
    }

    /* The Deneb image uses a netifd station with a dynamic device name. */
    char ip[64] = {0};
#ifdef DENEB_IMAGE_BOOT
    net_read_command(ip, sizeof(ip),
                     "ubus -t 1 call network.interface.wwan status 2>/dev/null | "
                     "jsonfilter -e '@[\"ipv4-address\"][0].address' 2>/dev/null");
#else
    net_read_command(ip, sizeof(ip),
                     "ip -4 addr show apcli0 2>/dev/null | "
                     "grep -o 'inet [^ ]*' | cut -d' ' -f2 | cut -d/ -f1");
#endif

    if (ip[0] != '\0')
        locale_format_ss(buf, size, "network.wifi_connected_fmt",
                         ssid, ip);
    else if (ssid[0] != '\0')
        locale_format_s(buf, size, "network.wifi_connecting_fmt", ssid);
    else
        snprintf(buf, size, "%s", locale_get("network.wifi_configured"));
}

/* ------------------------------------------------------------------ */
/* Clear WiFi config                                                   */
/* ------------------------------------------------------------------ */

wifi_result_t wifi_setup_clear(void)
{
    /* Clear STA config */
    system("uci set wireless.sta.ssid=''");
    system("uci set wireless.sta.key=''");
    system("uci set wireless.sta.disabled='1'");

    /* Disable radio */
    system("uci set wireless.radio0.disabled='1'");

    /* Reset network to DHCP */
    system("uci set network.wwan.proto='dhcp'");
    system("uci delete network.wwan.ipaddr 2>/dev/null");
    system("uci delete network.wwan.netmask 2>/dev/null");
    system("uci delete network.wwan.gateway 2>/dev/null");
    system("uci delete network.wwan.dns 2>/dev/null");

    int rc = system("uci commit");

    /* Bring down WiFi */
    system("(wifi down) >/dev/null 2>&1");

    return rc == 0 ? WIFI_OK : WIFI_ERR_UCI_FAIL;
}

wifi_result_t wifi_setup_set_enabled(bool enabled)
{
    int rc;

    if (enabled && !wifi_setup_is_configured())
        return WIFI_ERR_NO_SSID;

    if (enabled) {
        system("uci set wireless.radio0.disabled='0'");
        system("uci set wireless.sta.disabled='0'");
        system("uci set wireless.ap.disabled='1'");
        system("uci set wireless.ap.hidden='1'");
    } else {
        system("uci set wireless.sta.disabled='1'");
        system("uci set wireless.radio0.disabled='1'");
    }

    rc = system("uci commit");
    if (rc != 0)
        return WIFI_ERR_UCI_FAIL;

    if (enabled)
        rc = system("(wifi reload; /etc/init.d/network restart) >/dev/null 2>&1");
    else
        rc = system("(wifi down) >/dev/null 2>&1");

    return rc == 0 ? WIFI_OK : WIFI_ERR_NET_FAIL;
}
