/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Ethernet setup via USB import.
 * Reads eth.txt from a USB drive and configures the wired Ethernet interface
 * (eth0) via UCI. Deneb images use network.lan and legacy systems use
 * network.wan.
 *
 * No external library dependencies — uses system() for UCI calls.
 */

#ifndef ETH_SETUP_H
#define ETH_SETUP_H

#include <stdbool.h>
#include <stddef.h>

#define ETH_SETUP_MAX_IP    48
#define ETH_SETUP_MAX_DNS   128
#define ETH_SETUP_MAX_NTP   128
#define ETH_SETUP_MAX_HOST  64
#define ETH_SETUP_MAX_LINE  256

/* Ethernet configuration parsed from eth.txt */
typedef struct {
    char ip_address[ETH_SETUP_MAX_IP];     /* static IP, empty=dhcp */
    char netmask[ETH_SETUP_MAX_IP];
    char gateway[ETH_SETUP_MAX_IP];
    char dns[ETH_SETUP_MAX_DNS];           /* space-separated DNS servers */
    char ntp_server[ETH_SETUP_MAX_NTP];    /* custom NTP server(s), space-sep */
    char hostname[ETH_SETUP_MAX_HOST];     /* device hostname */
    bool valid;
} eth_config_t;

/* Result codes for eth_setup operations */
typedef enum {
    ETH_OK = 0,
    ETH_ERR_NO_USB,        /* No USB drive found */
    ETH_ERR_NO_FILE,       /* eth.txt not found on USB */
    ETH_ERR_UCI_FAIL,      /* UCI command failed */
    ETH_ERR_NET_FAIL,      /* Network restart failed */
    ETH_ERR_NTP_FAIL,      /* NTP daemon restart failed after ntp= import */
    ETH_ERR_PARSE,         /* Malformed, oversized or out-of-range eth.txt */
} eth_result_t;

/**
 * Builds without the installed USB owner: scan mounted drives for eth.txt.
 * Checks /mnt/sda1, /mnt/usb, /media/usb in order.
 */
eth_result_t eth_setup_find_config(char *path_out, int path_size);

/**
 * Parse the contents of eth.txt into an eth_config_t struct.
 * Format: key=value, one per line. # comments supported.
 * Keys: ip, netmask, gateway, dns, ntp, hostname
 * Each setting may appear once. Values are checked, never shortened.
 * An empty file means DHCP. A failure clears cfg.
 */
eth_result_t eth_setup_parse_text(const char *text, size_t length, eth_config_t *cfg);

/**
 * Apply a parsed Ethernet configuration via UCI and restart networking.
 * Sets the wired interface to static or DHCP.
 */
eth_result_t eth_setup_apply(const eth_config_t *cfg);

/**
 * Full import flow: find eth.txt on USB, parse, apply.
 *
 * @param argument       Output for the status template's IP, empty if unused
 * @param argument_size  Size of argument buffer (at least ETH_SETUP_MAX_IP)
 * @return Locale key for the status, to be translated on the UI thread
 */
const char *eth_setup_import(char *argument, size_t argument_size);

/**
 * Check if Ethernet is currently configured with a static IP.
 */
bool eth_setup_is_static(void);

/**
 * Get current Ethernet connection status string.
 */
void eth_setup_get_status(char *buf, int size);

/**
 * Reset Ethernet to DHCP.
 */
eth_result_t eth_setup_clear(void);

#endif /* ETH_SETUP_H */
