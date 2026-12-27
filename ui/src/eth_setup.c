/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Ethernet setup via USB import.
 * Reads eth.txt from a USB drive and configures wired Ethernet via UCI.
 * No external library dependencies — uses stdio/stdlib/string only.
 */

#include "eth_setup.h"
#include "net_utils.h"
#include "locale.h"
#include "printer_identity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef ETH_STAGE_DIR
#define ETH_STAGE_DIR "/tmp"
#endif

/* Both platforms use eth0, but name the UCI interface differently. */
#ifdef DENEB_IMAGE_BOOT
#define ETHERNET_SECTION "network.lan"
#else
#define ETHERNET_SECTION "network.wan"
#endif

#ifndef NET_USB_IMPORT_CHILD
/* ------------------------------------------------------------------ */
/* Find eth.txt on USB                                                 */
/* ------------------------------------------------------------------ */

eth_result_t eth_setup_find_config(char *path_out, int path_size)
{
    switch (net_find_usb_config("eth.txt", path_out, path_size)) {
    case NET_USB_CONFIG_FOUND:
        return ETH_OK;
    case NET_USB_CONFIG_NO_USB:
        return ETH_ERR_NO_USB;
    case NET_USB_CONFIG_NO_FILE:
    default:
        return ETH_ERR_NO_FILE;
    }
}
#endif

/* ------------------------------------------------------------------ */
/* Parse eth.txt                                                       */
/* ------------------------------------------------------------------ */

enum {
    FIELD_IP = 1u << 0, FIELD_NETMASK = 1u << 1, FIELD_GATEWAY = 1u << 2,
    FIELD_DNS = 1u << 3, FIELD_NTP = 1u << 4, FIELD_HOSTNAME = 1u << 5,
};

static bool is_key(const char *key, const char *const *names)
{
    for (; *names; ++names)
        if (!strcmp(key, *names))
            return true;
    return false;
}

static bool store_setting(eth_config_t *cfg, const char *key, const char *val, unsigned *seen)
{
    static const char *const ip[] = {"ip", "ip_address", "ipaddress", "static_ip", NULL};
    static const char *const netmask[] = {"netmask", "mask", "subnet", NULL};
    static const char *const gateway[] = {"gateway", "gw", "router", NULL};
    static const char *const dns[] = {"dns", "nameserver", "dns_server", NULL};
    static const char *const ntp[] = {"ntp", "ntp_server", "ntpserver", "timeserver", "time_server", NULL};
    static const char *const hostname[] = {"hostname", "host", "name", "device_name", "printer_name", NULL};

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
    /* Unknown keys are ignored, so newer files still import. */
    return true;
}

eth_result_t eth_setup_parse_text(const char *text, size_t length, eth_config_t *cfg)
{
    char line[ETH_SETUP_MAX_LINE];
    char *key, *val;
    unsigned seen = 0;
    int rc;

    memset(cfg, 0, sizeof(*cfg));
    const char *cursor = net_skip_bom(text, &length), *end = cursor + length;
    while ((rc = net_next_setting(&cursor, end, line, sizeof(line), &key, &val)) > 0)
        if (!store_setting(cfg, key, val, &seen)) {
            rc = -1;
            break;
        }
    if (rc < 0 ||
        (cfg->ip_address[0] && !net_valid_ipv4(cfg->ip_address)) ||
        (cfg->netmask[0] && !net_valid_ipv4(cfg->netmask)) ||
        (cfg->gateway[0] && !net_valid_ipv4(cfg->gateway)) ||
        (cfg->dns[0] && !net_valid_address_list(cfg->dns)) ||
        (cfg->ntp_server[0] && !net_valid_server_list(cfg->ntp_server)) ||
        (cfg->hostname[0] && !net_valid_hostname(cfg->hostname))) {
        memset(cfg, 0, sizeof(*cfg));
        return ETH_ERR_PARSE;
    }
    cfg->valid = true;
    return ETH_OK;
}

/* ------------------------------------------------------------------ */
/* Apply config via UCI                                                */
/* ------------------------------------------------------------------ */

/* Even with a private save directory, UCI reads the shared changes and
 * would include them in a network commit. Leave pending edits alone. */
static bool network_clean(void)
{
    FILE *changes = popen("uci -q changes network", "r");
    if (!changes)
        return false;
    bool empty = fgetc(changes) == EOF && !ferror(changes);
    return pclose(changes) == 0 && empty;
}

static bool stage_dhcp(char *stage)
{
    /* An empty UCI assignment removes the option and also succeeds when
     * it is already absent. A failed write must still abort the change. */
    return !net_uci_run(stage, "set", ETHERNET_SECTION ".proto=dhcp") &&
           !net_uci_run(stage, "set", ETHERNET_SECTION ".ipaddr=") &&
           !net_uci_run(stage, "set", ETHERNET_SECTION ".netmask=") &&
           !net_uci_run(stage, "set", ETHERNET_SECTION ".gateway=") &&
           !net_uci_run(stage, "set", ETHERNET_SECTION ".dns=");
}

eth_result_t eth_setup_apply(const eth_config_t *cfg)
{
    int rc;

    if (!cfg || !cfg->valid)
        return ETH_ERR_UCI_FAIL;

    if (cfg->ip_address[0] != '\0') {
        /* Static IP configuration */
        system("uci set " ETHERNET_SECTION ".proto='static'");
        system("uci delete " ETHERNET_SECTION ".gateway 2>/dev/null");
        system("uci delete " ETHERNET_SECTION ".dns 2>/dev/null");

        net_uci_option("set", ETHERNET_SECTION ".ipaddr", cfg->ip_address);

        if (cfg->netmask[0] != '\0') {
            net_uci_option("set", ETHERNET_SECTION ".netmask", cfg->netmask);
        } else {
            system("uci set " ETHERNET_SECTION ".netmask='255.255.255.0'");
        }

        if (cfg->gateway[0] != '\0') {
            net_uci_option("set", ETHERNET_SECTION ".gateway", cfg->gateway);
        }

        if (cfg->dns[0] != '\0') {
            char dns_copy[ETH_SETUP_MAX_DNS];
            strncpy(dns_copy, cfg->dns, sizeof(dns_copy) - 1);
            dns_copy[sizeof(dns_copy) - 1] = '\0';
            char *tok = strtok(dns_copy, " ,;");
            while (tok) {
                net_uci_option("add_list", ETHERNET_SECTION ".dns", tok);
                tok = strtok(NULL, " ,;");
            }
        }
    } else {
        if (!network_clean())
            return ETH_ERR_UCI_FAIL;
        if (!stage_dhcp(NULL)) {
            system("uci revert " ETHERNET_SECTION);
            return ETH_ERR_UCI_FAIL;
        }
    }

    /* Configure NTP server if specified */
    if (cfg->ntp_server[0] != '\0') {
        system("uci delete system.ntp.server 2>/dev/null");
        char ntp_copy[ETH_SETUP_MAX_NTP];
        strncpy(ntp_copy, cfg->ntp_server, sizeof(ntp_copy) - 1);
        ntp_copy[sizeof(ntp_copy) - 1] = '\0';
        char *tok = strtok(ntp_copy, " ,;");
        while (tok) {
            net_uci_option("add_list", "system.ntp.server", tok);
            tok = strtok(NULL, " ,;");
        }
    }

    /* Save the whole file or nothing of it. A new name is in use before the
     * network restart sends it to DHCP. */
    if (deneb_printer_identity_save(cfg->hostname, ETHERNET_SECTION ".hostname", NULL) != 0)
        return ETH_ERR_UCI_FAIL;

    /* Restart networking to apply */
    rc = system("/etc/init.d/network restart >/dev/null 2>&1");
    if (rc != 0)
        return ETH_ERR_NET_FAIL;

    /* Reload NTP daemon when import changed time servers (matches UCI apply). */
    if (cfg->ntp_server[0] != '\0') {
        rc = system("/etc/init.d/sysntpd restart >/dev/null 2>&1");
        if (rc != 0)
            return ETH_ERR_NTP_FAIL;
    }

    return ETH_OK;
}

/* ------------------------------------------------------------------ */
/* Full import flow                                                    */
/* ------------------------------------------------------------------ */

const char *eth_setup_import(char *argument, size_t argument_size)
{
    char text[NET_CONFIG_MAX_FILE + 1];
    size_t length;
    eth_config_t cfg;
    argument[0] = '\0';

    /* Read the whole file first. The drive is unmounted before parsing. */
    net_usb_config_result_t found = net_read_usb_config("eth.txt", text, sizeof(text), &length);
    if (found != NET_USB_CONFIG_FOUND)
        return net_usb_config_error(found, "network.no_eth_txt", "network.eth_parse_error");

    eth_result_t res = eth_setup_parse_text(text, length, &cfg);
    net_forget(text, sizeof(text));
    if (res != ETH_OK)
        return "network.eth_parse_error";

    switch (eth_setup_apply(&cfg)) {
    case ETH_OK:
        if (cfg.ip_address[0] == '\0')
            return "network.eth_dhcp_set";
        snprintf(argument, argument_size, "%s", cfg.ip_address);
        return "network.eth_static_fmt";
    case ETH_ERR_UCI_FAIL:
        return "network.eth_save_failed";
    case ETH_ERR_NET_FAIL:
        return "network.eth_restarting";
    case ETH_ERR_NTP_FAIL:
        return "network.eth_ntp_restart_failed";
    default:
        return "network.eth_setup_failed";
    }
}

/* ------------------------------------------------------------------ */
/* Status queries                                                      */
/* ------------------------------------------------------------------ */

bool eth_setup_is_static(void)
{
    char buf[32] = {0};
    net_read_command(buf, sizeof(buf),
                     "uci -q get " ETHERNET_SECTION ".proto 2>/dev/null");
    return strcmp(buf, "static") == 0;
}

void eth_setup_get_status(char *buf, int size)
{
    if (!buf || size <= 0)
        return;

    buf[0] = '\0';

    /* Get IP on eth0 */
    char ip[64] = {0};
    net_read_command(ip, sizeof(ip),
                     "ip -4 addr show eth0 2>/dev/null | "
                     "grep -o 'inet [^ ]*' | cut -d' ' -f2 | cut -d/ -f1");

    if (ip[0] != '\0') {
        if (eth_setup_is_static())
            locale_format_s(buf, size, "network.eth_status_static_fmt", ip);
        else
            locale_format_s(buf, size, "network.eth_status_dhcp_fmt", ip);
    } else {
        snprintf(buf, size, "%s", locale_get("network.not_connected"));
    }
}

/* ------------------------------------------------------------------ */
/* Reset to DHCP                                                       */
/* ------------------------------------------------------------------ */

/* UCI can report success after a buffered write fails. Check the private
 * changes before committing, then the saved settings before reloading. */
static bool dhcp_settings_match(const char *stage)
{
    static const char *const cleared[] = {
        ETHERNET_SECTION ".ipaddr=", ETHERNET_SECTION ".netmask=",
        ETHERNET_SECTION ".gateway=", ETHERNET_SECTION ".dns=", ETHERNET_SECTION ".hostname="
    };
    char command[128], line[256];
    /* stage is the local mkdtemp path below, never input from eth.txt. */
    if (stage) {
        int n = snprintf(command, sizeof(command), "uci -p '%s' -q show " ETHERNET_SECTION, stage);
        if (n < 0 || (size_t)n >= sizeof(command))
            return false;
    }
    FILE *settings = popen(stage ? command : "uci -q show " ETHERNET_SECTION, "r");
    if (!settings)
        return false;
    bool dhcp = false, clean = true;
    while (fgets(line, sizeof(line), settings)) {
        if (!strcmp(line, ETHERNET_SECTION ".proto='dhcp'\n"))
            dhcp = true;
        for (size_t i = 0; i < sizeof(cleared) / sizeof(*cleared); ++i)
            if (!strncmp(line, cleared[i], strlen(cleared[i])))
                clean = false;
        /* The option name fits in the first chunk. Skip the rest of a
         * long list (for example ip6addr) before checking the next key. */
        while (!strchr(line, '\n')) {
            if (!fgets(line, sizeof(line), settings)) {
                clean = false;
                break;
            }
        }
    }
    bool read_ok = !ferror(settings);
    return pclose(settings) == 0 && read_ok && dhcp && clean;
}

eth_result_t eth_setup_clear(void)
{
    char stage[] = ETH_STAGE_DIR "/deneb-eth-XXXXXX";
    if (!network_clean() || !mkdtemp(stage))
        return ETH_ERR_UCI_FAIL;

    bool saved = stage_dhcp(stage) &&
                 !net_uci_run(stage, "set", ETHERNET_SECTION ".hostname=") &&
                 dhcp_settings_match(stage) && network_clean() &&
                 !net_uci_run(stage, "commit", "network") && dhcp_settings_match(NULL);
    char delta[sizeof(stage) + sizeof("/network")];
    snprintf(delta, sizeof(delta), "%s/network", stage);
    unlink(delta);
    rmdir(stage);
    if (!saved)
        return ETH_ERR_UCI_FAIL;

    /* The restart wrapper can mask a failed start. Reload returns the
     * result of asking the running network service to apply the change. */
    return system("/etc/init.d/network reload >/dev/null 2>&1") ? ETH_ERR_NET_FAIL : ETH_OK;
}
