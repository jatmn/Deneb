/* SPDX-License-Identifier: MPL-2.0 */
#include "printer_status_response.h"

#include "controller_fault.h"
#include "json_string.h"
#include "pending_job_file.h"
#include "print_profile.h"
#include "print_state_rules.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

void deneb_printer_status_response_init(
    deneb_printer_status_response_t *status)
{
    if (!status)
        return;
    memset(status, 0, sizeof(*status));
    status->frame_light_pct = -1;
}

static const char *bool_text(int value)
{
    return value ? "true" : "false";
}

int deneb_printer_status_response_identity_complete(
    const char *firmware, const char *machine_type, int pcb_id_valid)
{
    return pcb_id_valid && firmware && firmware[0] &&
           machine_type && machine_type[0];
}

const char *deneb_printer_status_response_identity_state(
    const char *firmware, const char *machine_type, int pcb_id_valid)
{
    if (deneb_printer_status_response_identity_complete(firmware, machine_type,
                                                        pcb_id_valid))
        return DENEB_CONTROLLER_IDENTITY_COMPLETE;
    if (pcb_id_valid || (firmware && firmware[0]) ||
        (machine_type && machine_type[0]))
        return DENEB_CONTROLLER_IDENTITY_PARTIAL;
    return DENEB_CONTROLLER_IDENTITY_UNKNOWN;
}

static int bed_preheat_active(const deneb_printer_status_response_t *status)
{
    if (!status)
        return 0;
    return deneb_print_has_temp_targets(status->bed_temp_set, 0.0f);
}

static void resolve_filename(const deneb_printer_status_response_t *status,
                             char *out,
                             size_t out_sz)
{
    char pending_name[128];

    if (!out || out_sz == 0)
        return;
    out[0] = '\0';

    if (status && status->filename && status->filename[0])
        snprintf(out, out_sz, "%s", status->filename);
    else if (deneb_pending_job_file_default_display_name(
                 pending_name, sizeof(pending_name)) == 0 &&
             pending_name[0])
        snprintf(out, out_sz, "%s", pending_name);
}

static void format_nozzle_id(const deneb_printer_status_response_t *status,
                             char *out, size_t out_sz)
{
    deneb_json_escape_string(status->profile.nozzle_id ? status->profile.nozzle_id :
                             DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_ID, out, out_sz);
}

int deneb_printer_status_response_format_status(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char safe_status[64];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    deneb_json_escape_string(status->status_label ? status->status_label : "",
                             safe_status, sizeof(safe_status));
    n = snprintf(out, out_sz, "\"%s\"", safe_status);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_temperature(
    const deneb_printer_status_response_t *status,
    int bed,
    char *out,
    size_t out_sz)
{
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    /* The routes that use this have no connected field of their own. */
    int missing = !status->connected ||
                  (bed ? status->bed_temp_missing : status->nozzle_temp_missing);
    n = snprintf(out, out_sz, "{\"current\":%.1f,\"target\":%.1f%s}",
                 bed ? status->bed_temp_cur : status->nozzle_temp_cur,
                 bed ? status->bed_temp_set : status->nozzle_temp_set,
                 !missing ? "" : bed ? ",\"bed_temp_missing\":true" :
                                       ",\"nozzle_temp_missing\":true");
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_bed(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char temperature[160];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;
    if (deneb_printer_status_response_format_um_temperature(
            status, 1, temperature, sizeof(temperature)) < 0)
        return -1;

    n = snprintf(out, out_sz,
                 "{\"temperature\":%s,"
                 "\"type\":\"glass\",\"pre_heat\":{\"active\":%s}}",
                 temperature, bool_text(bed_preheat_active(status)));
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_bed_preheat(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz, "{\"active\":%s}",
                 bool_text(bed_preheat_active(status)));
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_position(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz, "{\"x\":%.1f,\"y\":%.1f,\"z\":%.1f}",
                 status->pos_x, status->pos_y, status->pos_z);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_feeder(char *out, size_t out_sz)
{
    int n;

    if (!out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz,
                 "{\"acceleration\":3000.0,\"jerk\":5.0,"
                 "\"max_speed\":45.0}");
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_material(const char *guid,
                                                     char *out,
                                                     size_t out_sz)
{
    int n;

    if (!out || out_sz == 0)
        return -1;

    if (!deneb_print_is_cluster_guid(guid))
        guid = "";
    n = snprintf(out, out_sz,
                 "{\"GUID\":\"%s\",\"guid\":\"%s\",\"length_remaining\":-1}",
                 guid, guid);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_led(int level, char *out, size_t out_sz)
{
    int n;

    if (!out || out_sz == 0 || level < 0 || level > 100)
        return -1;

    n = snprintf(out, out_sz,
                 "{\"hue\":0.0,\"saturation\":0.0,\"brightness\":%d.0}", level);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_led_brightness(int level, char *out,
                                                          size_t out_sz)
{
    int n;

    if (!out || out_sz == 0 || level < 0 || level > 100)
        return -1;

    n = snprintf(out, out_sz, "%d", level);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_led_hue(char *out, size_t out_sz)
{
    int n;

    if (!out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz, "0");
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_led_saturation(char *out,
                                                           size_t out_sz)
{
    return deneb_printer_status_response_format_um_led_hue(out, out_sz);
}

int deneb_printer_status_response_format_um_ambient(char *out, size_t out_sz)
{
    int n;

    if (!out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz, "{\"current\":0.0}");
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_airmanager(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    const char *airmanager_status;
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    airmanager_status = status->topcap_present ? "connected" : "not_connected";
    n = snprintf(out, out_sz,
                 "{\"firmware_version\":\"\",\"filter_age\":0,"
                 "\"filter_max_age\":0,\"filter_status\":\"none\","
                 "\"status\":\"%s\",\"fan_speed\":0,"
                 "\"temperature\":{\"current\":%.1f}}",
                 airmanager_status, status->topcap_temp_cur);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_hotend(
    const deneb_printer_status_response_t *status,
    int include_offset,
    char *out,
    size_t out_sz)
{
    char id[64];
    char temperature[160];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;
    if (deneb_printer_status_response_format_um_temperature(
            status, 0, temperature, sizeof(temperature)) < 0)
        return -1;

    format_nozzle_id(status, id, sizeof(id));
    if (include_offset) {
        n = snprintf(out, out_sz,
                     "{\"id\":\"%s\",\"serial\":\"\","
                     "\"temperature\":%s,"
                     "\"offset\":{\"x\":0.0,\"y\":0.0,\"z\":0.0,"
                     "\"state\":\"valid\"}}",
                     id, temperature);
    } else {
        n = snprintf(out, out_sz,
                     "{\"id\":\"%s\",\"serial\":\"\","
                     "\"temperature\":%s}",
                     id, temperature);
    }
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_extruder(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char hotend[256];
    char material[DENEB_PRINTER_MATERIAL_CAP];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;
    if (deneb_printer_status_response_format_um_hotend(
            status, 0, hotend, sizeof(hotend)) < 0)
        return -1;
    if (deneb_printer_status_response_format_um_material(
            status->profile.material_guid, material, sizeof(material)) < 0)
        return -1;

    n = snprintf(out, out_sz,
                 "{\"active_material\":%s,"
                 "\"feeder\":{\"acceleration\":3000.0,\"jerk\":5.0,"
                 "\"max_speed\":45.0},"
                 "\"hotend\":%s}",
                 material, hotend);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_extruders(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char extruder[512];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;
    if (deneb_printer_status_response_format_um_extruder(
            status, extruder, sizeof(extruder)) < 0)
        return -1;

    n = snprintf(out, out_sz, "[%s]", extruder);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_head(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz,
                 "{\"acceleration\":3000,"
                 "\"position\":{\"x\":%.1f,\"y\":%.1f,\"z\":%.1f},"
                 "\"fan\":0,"
                 "\"jerk\":{\"x\":20.0,\"y\":20.0,\"z\":1.0},"
                 "\"max_speed\":{\"x\":300.0,\"y\":300.0,\"z\":40.0}}",
                 status->pos_x, status->pos_y, status->pos_z);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

int deneb_printer_status_response_format_um_heads(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char head[512];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;
    if (deneb_printer_status_response_format_um_head(
            status, head, sizeof(head)) < 0)
        return -1;

    n = snprintf(out, out_sz, "[%s]", head);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return n;
}

void deneb_printer_status_response_fault_help(const char *key, const char *category,
                                              const char *detail, char *out, size_t cap)
{
    const deneb_controller_fault_t *ref = deneb_controller_fault(key, detail);
    snprintf(out, cap, "%s%s%s,\"error_advice\":\"%s\"",
             ref ? ",\"error_code\":\"" : "", ref ? ref->code : "", ref ? "\"" : "",
             deneb_fault_advice(key, category, detail) + strlen("error."));
}

size_t deneb_printer_status_response_add_warning(char *out, size_t cap, size_t len,
                                                const char *warning)
{
    char escaped[256];
    if (!warning || !*warning || strlen(warning) >= sizeof(escaped) / 2 ||
        !out || !len || len >= cap || out[len - 1] != '}')
        return len;
    deneb_json_escape_string(warning, escaped, sizeof(escaped));
    if (cap - len < sizeof(",\"job_warning\":\"\"") + strlen(escaped))
        return len;
    int added = snprintf(out + len - 1, cap - len + 1, ",\"job_warning\":\"%s\"}", escaped);
    if (added < 1 || (size_t)added >= cap - len + 1) {
        memcpy(out + len - 1, "}", 2);
        return len;
    }
    return len + (size_t)added - 1;
}

int deneb_printer_status_response_format_um_root(
    const deneb_printer_status_response_t *status,
    char *out,
    size_t out_sz)
{
    char filename_raw[128];
    char nozzle_id_buf[64];
    char material[DENEB_PRINTER_MATERIAL_CAP];
    char filename[256];
    char status_label[64];
    char firmware[128];
    char machine_type[48];
    char refusal[48] = "";
    char run[40] = "";
    char error_key[64];
    char error_category[64];
    char error_detail[256];
    char fault_help[DENEB_FAULT_HELP_CAP] = "";
    char flow_last_response[256];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    resolve_filename(status, filename_raw, sizeof(filename_raw));
    format_nozzle_id(status, nozzle_id_buf, sizeof(nozzle_id_buf));
    if (deneb_printer_status_response_format_um_material(
            status->profile.material_guid, material, sizeof(material)) < 0)
        return -1;
    deneb_json_escape_string(filename_raw, filename, sizeof(filename));
    deneb_json_escape_string(status->status_label ? status->status_label : "",
                             status_label, sizeof(status_label));
    if (status->connected && status->has_error && status->file_refusal_id)
        snprintf(refusal, sizeof(refusal), "\"file_refusal_id\":\"%" PRIu64 "\",",
                 status->file_refusal_id);
    if (status->connected && status->job_run)
        snprintf(run, sizeof(run), "\"job_run\":\"%" PRIu64 "\",", status->job_run);
    deneb_json_escape_string(status->firmware ? status->firmware : "",
                             firmware, sizeof(firmware));
    deneb_json_escape_string(status->machine_type ? status->machine_type : "",
                             machine_type, sizeof(machine_type));
    deneb_json_escape_string(status->error_key ? status->error_key : "",
                             error_key, sizeof(error_key));
    deneb_json_escape_string(status->error_category ?
                             status->error_category : "",
                             error_category, sizeof(error_category));
    deneb_json_escape_string(status->error_detail ? status->error_detail : "",
                             error_detail, sizeof(error_detail));
    if (status->has_error)
        deneb_printer_status_response_fault_help(
            status->error_key ? status->error_key : "",
            status->error_category ? status->error_category : "",
            status->error_detail ? status->error_detail : "", fault_help, sizeof(fault_help));
    deneb_json_escape_string(status->flow_last_response ?
                             status->flow_last_response : "",
                             flow_last_response, sizeof(flow_last_response));

    n = snprintf(
        out, out_sz,
        "{"
        "\"bed\":{\"temperature\":{\"current\":%.1f,\"target\":%.1f},"
        "\"type\":\"glass\",\"pre_heat\":{\"active\":%s}},"
        "\"history_revision\":%u,"
        "\"topcap\":{\"present\":%s,\"temperature\":{\"current\":%.1f}},"
        "%s%s\"firmware\":\"%s\",\"machine_type\":\"%s\","
        "\"pcb_id\":%d,\"pcb_id_valid\":%s,"
        "\"controller_identity\":\"%s\","
        "\"heads\":[{\"acceleration\":3000,"
        "\"extruders\":[{\"active_material\":%s,"
        "\"feeder\":{\"acceleration\":3000.0,\"jerk\":5.0,"
        "\"max_speed\":45.0},"
        "\"hotend\":{\"id\":\"%s\",\"serial\":\"\","
        "\"temperature\":{\"current\":%.1f,\"target\":%.1f},"
        "\"offset\":{\"x\":0.0,\"y\":0.0,\"z\":0.0,\"state\":\"valid\"},"
        "\"statistics\":{\"last_material_guid\":\"\","
        "\"material_extruded\":0,\"max_temperature_exposed\":0,"
        "\"time_spent_hot\":0}}}],"
        "\"position\":{\"x\":%.1f,\"y\":%.1f,\"z\":%.1f},"
        "\"fan\":0,"
        "\"jerk\":{\"x\":20.0,\"y\":20.0,\"z\":1.0},"
        "\"max_speed\":{\"x\":300.0,\"y\":300.0,\"z\":40.0}}],"
        "\"frame_light_pct\":%d,"
        "\"status\":\"%s\",\"connected\":%s,\"is_printing\":%s,"
        "\"is_paused\":%s,%s\"has_error\":%s,\"progress\":%.1f,%s%s"
        "\"native_active\":%s,\"native_stop_allowed\":%s,"
        "\"manual_action_allowed\":%s,\"plate_waiting\":%s,\"print_start_allowed\":%s,"
        "\"time_total\":%d,\"time_left\":%d,\"filename\":\"%s\","
        "\"diagnostics\":{\"error_key\":\"%s\","
        "\"error_category\":\"%s\",\"error_detail\":\"%s\"%s,"
        "\"flow_last_response\":\"%s\",\"flow_inflight\":%d,"
        "\"flow_sent\":%d,\"flow_ack\":%d,\"flow_resend\":%d,"
        "\"flow_reject\":%d,\"job_line_number\":%d}"
        "}",
        status->bed_temp_cur, status->bed_temp_set,
        bool_text(bed_preheat_active(status)),
        status->history_revision,
        bool_text(status->topcap_present), status->topcap_temp_cur,
        refusal, run, firmware, machine_type, status->pcb_id,
        bool_text(status->pcb_id_valid),
        deneb_printer_status_response_identity_state(
            status->firmware, status->machine_type, status->pcb_id_valid),
        material, nozzle_id_buf,
        status->nozzle_temp_cur, status->nozzle_temp_set, status->pos_x,
        status->pos_y, status->pos_z, status->frame_light_pct, status_label,
        bool_text(status->connected), bool_text(status->is_printing),
        bool_text(status->is_paused),
        status->connected && status->is_paused && status->resume_needs_stop ?
            "\"resume_needs_stop\":true," :
        status->connected && status->pause_unavailable ? "\"pause_unavailable\":true," : "",
        bool_text(status->has_error),
        status->progress,
        status->nozzle_temp_missing ? "\"nozzle_temp_missing\":true," : "",
        status->bed_temp_missing ? "\"bed_temp_missing\":true," : "",
        bool_text(status->has_native_active && status->native_active),
        bool_text(status->has_native_stop_allowed &&
                  status->native_stop_allowed),
        bool_text(status->manual_action_allowed), bool_text(status->plate_waiting),
        bool_text(status->print_start_allowed),
        status->time_total, status->time_left, filename,
        error_key, error_category, error_detail, fault_help, flow_last_response,
        status->flow_inflight, status->flow_sent, status->flow_ack,
        status->flow_resend, status->flow_reject,
        status->job_line_number);
    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    return (int)deneb_printer_status_response_add_warning(out, out_sz, (size_t)n,
                                                         status->job_warning);
}
