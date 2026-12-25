/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Printer endpoint implementations. Maps printer_state_t to UM API v1 format.
 */

#include "api_cluster.h"
#include "api_printer.h"
#include "api_auth.h"
#include "backend_zmq.h"
#include "command_format.h"
#include "gcode_command.h"
#include "json_field.h"
#include "json_writer.h"
#include "manual_motion.h"
#include "printer_status_response.h"
#ifdef DENEB_IMAGE_ADMIN
#include "admin_settings.h"
#endif

#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef DENEB_NET_CLASS_DIR
#define DENEB_NET_CLASS_DIR "/sys/class/net"
#endif

static bool position_allowed(http_response_t *resp)
{
    if (!backend_zmq_manual_action_allowed()) {
        resp->status_code = 409;
        api_http_set_body_str(resp, "{\"message\":\"Motion unavailable while printer is disconnected, printing, paused, or in error\"}");
        return false;
    }
    /* Only axis travel requires clearance. The service also checks at
     * dispatch in case the cached status predates the end of a print. */
    if (backend_zmq_get_state()->plate_id) {
        resp->status_code = 409;
        api_http_set_body_str(resp, "{\"message\":\"Confirm build plate clearance on the touchscreen\"}");
        return false;
    }
    return true;
}

static void set_motion_result(http_response_t *resp, int rc)
{
    char body[80];

    if (rc < 0) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"message\":\"Failed to send motion command\"}");
        return;
    }
    snprintf(body, sizeof(body), "{\"message\":\"OK\",\"homes_first\":%s,\"shortened\":%s}",
             rc & DENEB_COMMAND_HOMES_FIRST ? "true" : "false",
             rc & DENEB_COMMAND_SHORTENED ? "true" : "false");
    api_http_set_body_str(resp, body);
}

static void set_heater_target(const http_request_t *req,
                              http_response_t *resp,
                              deneb_gcode_heater_t heater)
{
    float temp = 0.0f;
    char cmd[32];

    if (deneb_gcode_plan_temperature_target_from_json(
            heater, req->body, &temp, cmd, sizeof(cmd)) < 0) {
        resp->status_code = 400;
        api_http_set_body_str(resp,
                              deneb_gcode_temperature_target_error_response());
        return;
    }

    if (backend_zmq_send_gcode(cmd) < 0) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"message\":\"Failed to set temperature\"}");
        return;
    }

    api_http_set_body_str(resp, "{\"message\":\"OK\"}");
}

static void set_motion_plan_error(http_response_t *resp, int rc)
{
    resp->status_code = 400;
    api_http_set_body_str(resp, deneb_gcode_motion_plan_error_response(rc));
}

static int send_motion_plan(const deneb_gcode_motion_plan_t *plan)
{
    if (!plan)
        return -1;

    if (plan->kind == DENEB_GCODE_MOTION_PLAN_JOG)
        return backend_zmq_send_gcodes(plan->jog.lines, 3);

    if (plan->kind == DENEB_GCODE_MOTION_PLAN_ABSOLUTE_POSITION)
        return backend_zmq_send_gcodes(plan->absolute_lines, 2);

    return -1;
}

static void set_printer_response(http_response_t *resp,
                                 int rc,
                                 const char *body,
                                 const char *message)
{
    if (rc < 0) {
        resp->status_code = 500;
        api_http_set_body_str(resp, message);
        return;
    }
    api_http_set_body_str(resp, body);
}

void api_printer_status_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[32];
    deneb_printer_status_response_t status;
    backend_zmq_get_printer_status_response(&status);
    status.status_label = backend_zmq_get_client_status_label();
    if (deneb_printer_status_response_format_status(&status, buf,
                                                    sizeof(buf)) < 0) {
        resp->status_code = 500;
        api_http_set_body_str(resp,
                              "{\"message\":\"Printer status too large\"}");
        return;
    }
    api_http_set_body_str(resp, buf);
}

void api_printer_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[DENEB_PRINTER_ROOT_CAP];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    status.profile = api_cluster_printer_profile();
    if (deneb_printer_status_response_format_um_root(&status, buf,
                                                     sizeof(buf)) < 0) {
        resp->status_code = 500;
        api_http_set_body_str(resp,
                              "{\"message\":\"Printer response too large\"}");
        return;
    }
    backend_zmq_add_job_material(buf, sizeof(buf), strlen(buf));
    api_http_set_body_str(resp, buf);
}

void api_printer_bed_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[256];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_bed(&status, buf,
                                                    sizeof(buf)),
        buf, "{\"message\":\"Printer bed response too large\"}");
}

void api_printer_bed_temp_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[128];
    deneb_printer_status_response_t status;
    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_temperature(
            &status, 1, buf, sizeof(buf)),
        buf, "{\"message\":\"Printer temperature response too large\"}");
}

void api_printer_bed_type_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    api_http_set_body_str(resp, "\"glass\"");
}

void api_printer_bed_preheat_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[32];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_bed_preheat(
            &status, buf, sizeof(buf)),
        buf, "{\"message\":\"Printer bed preheat response too large\"}");
}

void api_printer_heads_get(const http_request_t *req, http_response_t *resp)
{
    /* Return heads as an array with single element */
    (void)req;
    char buf[640];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_heads(&status, buf,
                                                      sizeof(buf)),
        buf, "{\"message\":\"Printer heads response too large\"}");
}

void api_printer_head_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[512];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_head(&status, buf,
                                                     sizeof(buf)),
        buf, "{\"message\":\"Printer head response too large\"}");
}

void api_printer_position_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[128];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_position(&status, buf,
                                                         sizeof(buf)),
        buf, "{\"message\":\"Printer position response too large\"}");
}

void api_printer_extruders_get(const http_request_t *req, http_response_t *resp)
{
    /* Return extruders as an array with single element */
    (void)req;
    char buf[640];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    status.profile = api_cluster_printer_profile();
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_extruders(&status, buf,
                                                          sizeof(buf)),
        buf, "{\"message\":\"Printer extruders response too large\"}");
}

void api_printer_extruder_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[512];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    status.profile = api_cluster_printer_profile();
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_extruder(&status, buf,
                                                         sizeof(buf)),
        buf, "{\"message\":\"Printer extruder response too large\"}");
}

void api_printer_hotend_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[384];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    status.profile = api_cluster_printer_profile();
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_hotend(&status, 1, buf,
                                                       sizeof(buf)),
        buf, "{\"message\":\"Printer hotend response too large\"}");
}

void api_printer_hotend_temp_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[128];
    deneb_printer_status_response_t status;
    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_temperature(
            &status, 0, buf, sizeof(buf)),
        buf, "{\"message\":\"Printer temperature response too large\"}");
}

void api_printer_feeder_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[128];
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_feeder(buf, sizeof(buf)),
        buf, "{\"message\":\"Printer feeder response too large\"}");
}

void api_printer_material_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[DENEB_PRINTER_MATERIAL_CAP];
    deneb_printer_profile_t profile = api_cluster_printer_profile();
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_material(
            profile.material_guid, buf, sizeof(buf)),
        buf, "{\"message\":\"Printer material response too large\"}");
}

static void light_target(http_response_t *resp, int scalar)
{
    const printer_state_t *state = backend_zmq_get_state();
    if (!state->connected || state->frame_light_pct < 0) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"message\":\"Light target unknown\"}");
        return;
    }
    char buf[128];
    int level = state->frame_light_pct;
    int n = scalar ? deneb_printer_status_response_format_um_led_brightness(level, buf, sizeof(buf)) :
                     deneb_printer_status_response_format_um_led(level, buf, sizeof(buf));
    set_printer_response(resp, n, buf, "{\"message\":\"Invalid light target\"}");
}

void api_printer_led_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    light_target(resp, 0);
}

void api_printer_led_brightness_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    light_target(resp, 1);
}

void api_printer_led_hue_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[8];
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_led_hue(buf, sizeof(buf)),
        buf, "{\"message\":\"Printer LED hue response too large\"}");
}

void api_printer_led_saturation_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[8];
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_led_saturation(buf,
                                                               sizeof(buf)),
        buf, "{\"message\":\"Printer LED saturation response too large\"}");
}

/* 1 if a network device has a Wi-Fi radio, 0 if not, -1 if unknown. */
static int has_radio(const char *device)
{
    char path[sizeof(DENEB_NET_CLASS_DIR "//phy80211") + IF_NAMESIZE];
    snprintf(path, sizeof(path), DENEB_NET_CLASS_DIR "/%s", device);
    if (access(path, F_OK) != 0)
        return -1;
    strcat(path, "/phy80211");
    if (access(path, F_OK) == 0)
        return 1;
    return errno == ENOENT ? 0 : -1;
}

typedef struct {
    bool ethernet_enabled;
    bool ethernet_connected;
    bool wifi_connected;
} network_links_t;

/* An interface is connected while its link is up and it holds the IPv4
 * address the touchscreen shows. This runs on the event loop, so ask the
 * kernel instead of starting the commands the touchscreen uses. False means
 * that a state could not be read. */
static bool read_links(network_links_t *links)
{
    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces) != 0)
        return false;

    bool complete = true;
    for (const struct ifaddrs *ifa = interfaces; ifa; ifa = ifa->ifa_next) {
        /* The label of an extra address, like eth0:1, names its device. */
        char device[IF_NAMESIZE];
        snprintf(device, sizeof(device), "%.*s",
                 (int)strcspn(ifa->ifa_name, ":"), ifa->ifa_name);
        bool connected = (ifa->ifa_flags & IFF_UP) && (ifa->ifa_flags & IFF_RUNNING) &&
                         ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET;
        if (strcmp(device, "eth0") == 0) {
            links->ethernet_enabled |= (ifa->ifa_flags & IFF_UP) != 0;
            links->ethernet_connected |= connected;
            continue;
        }
        /* netifd names the Wi-Fi station itself. */
        int radio = has_radio(device);
        if (radio < 0)
            complete = false;
        else if (radio)
            links->wifi_connected |= connected;
    }
    freeifaddrs(interfaces);
    return complete;
}

void api_printer_network_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    network_links_t links = {0};
    int wifi_enabled = -1;
#ifdef DENEB_IMAGE_ADMIN
    wifi_enabled = deneb_wifi_enabled();
#endif
    if (wifi_enabled < 0 || !read_links(&links)) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"message\":\"Network state unavailable\"}");
        return;
    }

    char buf[192];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_key(&w, "ethernet");
    json_obj_open(&w);
    json_bool(&w, "connected", links.ethernet_connected);
    json_bool(&w, "enabled", links.ethernet_enabled);
    json_obj_close(&w);
    json_key(&w, "wifi");
    json_obj_open(&w);
    json_bool(&w, "connected", links.wifi_connected);
    json_bool(&w, "enabled", wifi_enabled);
    json_str(&w, "mode", wifi_enabled ? (links.ethernet_enabled ? "AUTO" : "WIRELESS")
                                      : (links.ethernet_enabled ? "CABLE" : "OFFLINE"));
    /* Anyone on the network can read this route: never name the Wi-Fi. */
    json_str(&w, "ssid", "");
    json_obj_close(&w);
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

void api_printer_ambient_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[32];
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_ambient(buf, sizeof(buf)),
        buf, "{\"message\":\"Ambient response too large\"}");
}

void api_printer_airmanager_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    char buf[256];
    deneb_printer_status_response_t status;

    backend_zmq_get_printer_status_response(&status);
    set_printer_response(
        resp,
        deneb_printer_status_response_format_um_airmanager(&status, buf,
                                                           sizeof(buf)),
        buf, "{\"message\":\"Air Manager response too large\"}");
}

/* ========== M7 Write Endpoints ========== */

void api_printer_bed_temp_put(const http_request_t *req, http_response_t *resp)
{
    set_heater_target(req, resp, DENEB_GCODE_HEATER_BED);
}

void api_printer_hotend_temp_put(const http_request_t *req, http_response_t *resp)
{
    set_heater_target(req, resp, DENEB_GCODE_HEATER_NOZZLE);
}

void api_printer_bed_preheat_put(const http_request_t *req, http_response_t *resp)
{
    /* Delegate to bed temp */
    api_printer_bed_temp_put(req, resp);
}

void api_printer_position_put(const http_request_t *req, http_response_t *resp)
{
    deneb_gcode_motion_plan_t plan;
    int rc;

    if (!position_allowed(resp)) return;

    rc = deneb_gcode_plan_motion_from_json(req->body, &plan);
    if (rc != DENEB_GCODE_MOTION_PLAN_OK) {
        set_motion_plan_error(resp, rc);
        return;
    }

    set_motion_result(resp, send_motion_plan(&plan));
}

void api_printer_position_post(const http_request_t *req, http_response_t *resp)
{
    deneb_manual_motion_plan_t plan;
    int rc;

    if (!position_allowed(resp)) return;

    rc = deneb_manual_motion_plan_request(req->body, &plan);
    if (rc != DENEB_MANUAL_MOTION_PLAN_OK) {
        resp->status_code = 400;
        api_http_set_body_str(resp,
                              deneb_manual_motion_plan_error_response(rc));
        return;
    }

    if (plan.kind == DENEB_MANUAL_MOTION_GCODE)
        rc = backend_zmq_send_gcode(plan.command);
    else if (plan.kind == DENEB_MANUAL_MOTION_MACRO)
        rc = backend_zmq_send_macro(plan.command);
    else
        rc = -1;

    set_motion_result(resp, rc);
}

static const char *light_space(const char *s)
{
    return s + strspn(s, " \t\r\n");
}

/* Decimal percentage, rounded to the nearest panel setting. Only zero
 * hue and saturation are representable on the white frame light. */
static int light_number(const char **cursor, int limit)
{
    const char *p = light_space(*cursor);
    size_t digits = strspn(p, "0123456789");
    if (!digits || digits > 3 || (*p == '0' && digits > 1))
        return -1;
    int value = 0;
    for (size_t i = 0; i < digits; ++i)
        value = value * 10 + (*p++ - '0');
    if (value > limit)
        return -1;
    if (*p == '.') {
        ++p;
        size_t decimals = strspn(p, "0123456789");
        if (!decimals || (value == limit && strspn(p, "0") != decimals))
            return -1;
        if (*p >= '5') ++value;
        p += decimals;
    }
    *cursor = light_space(p);
    return value;
}

static int light_level(const http_request_t *req, int scalar)
{
    if (req->body_len != (int)strlen(req->body) || req->is_multipart)
        return -1;
    const char *p = light_space(req->body);
    if (scalar) {
        int value = light_number(&p, 100);
        return *p ? -1 : value;
    }
    if (*p++ != '{') return -1;
    int brightness = -1;
    unsigned seen = 0;
    static const char *const keys[] = {"\"brightness\"", "\"hue\"", "\"saturation\""};
    for (;;) {
        p = light_space(p);
        unsigned i = 0;
        while (i < 3 && strncmp(p, keys[i], strlen(keys[i]))) ++i;
        if (i == 3 || (seen & (1u << i))) return -1;
        seen |= 1u << i;
        p = light_space(p + strlen(keys[i]));
        if (*p++ != ':') return -1;
        int value = light_number(&p, i ? 0 : 100);
        if (value < 0) return -1;
        if (!i) brightness = value;
        if (*p == '}') return *light_space(p + 1) ? -1 : brightness;
        if (*p++ != ',') return -1;
    }
}

static void set_light(const http_request_t *req, http_response_t *resp, int scalar)
{
    char command[32];
    const printer_state_t *state = backend_zmq_get_state();
    int level = light_level(req, scalar);
    if (!api_auth_is_setup_complete()) {
        resp->status_code = 403;
    } else if (level < 0 || deneb_gcode_format_frame_light(level, command, sizeof(command))) {
        resp->status_code = 400;
    } else if (!state->connected || state->has_error) {
        resp->status_code = 409;
    } else {
        int rc = backend_zmq_send_gcode(command);
        if (!rc) {
            resp->status_code = 204;
            return;
        }
        if (rc == DENEB_COMMAND_UNCONFIRMED) {
            resp->status_code = 503;
            api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
            return;
        }
        resp->status_code = 409;
    }
    api_http_set_body_str(resp, "{\"message\":\"Light request refused\",\"outcome\":\"rejected\"}");
}

void api_printer_led_put(const http_request_t *req, http_response_t *resp)
{
    set_light(req, resp, 0);
}

void api_printer_led_brightness_put(const http_request_t *req, http_response_t *resp)
{
    set_light(req, resp, 1);
}
