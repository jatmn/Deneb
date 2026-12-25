/* SPDX-License-Identifier: MPL-2.0 */
#include "config.h"
#include "json_string.h"
#include "material_workflow.h"
#include "print_control.h"
#include "print_state_rules.h"
#include "service_context.h"
#include "status.h"
#include "status_state.h"
#include <inttypes.h>

#include <stdio.h>
#include <string.h>

void deneb_status_init(deneb_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->state = DENEB_PRINT_STATE_IDLE;
    status->frame_light_pct = -1;
    strcpy(status->file, DENEB_PRINT_NONE_VALUE);
    deneb_error_clear(&status->error);
}

const char *deneb_status_state_name(deneb_print_state_t state)
{
    switch (state) {
        case DENEB_PRINT_STATE_MANUAL_HEATING: return DENEB_PRINT_REQ_MANUAL_HEATING;
        case DENEB_PRINT_STATE_PREPARING: return DENEB_PRINT_REQ_PREPARE;
        case DENEB_PRINT_STATE_PRINTING: return DENEB_PRINT_REQ_PRINTING;
        case DENEB_PRINT_STATE_PAUSING: return DENEB_PRINT_REQ_PAUSING;
        case DENEB_PRINT_STATE_PAUSED: return DENEB_PRINT_REQ_PAUSED;
        case DENEB_PRINT_STATE_ABORTING: return DENEB_PRINT_REQ_ABORTING;
        case DENEB_PRINT_STATE_COMPLETE: return DENEB_PRINT_REQ_COMPLETE;
        case DENEB_PRINT_STATE_ERROR: return DENEB_PRINT_REQ_ERROR;
        case DENEB_PRINT_STATE_IDLE:
        default: return DENEB_PRINT_REQ_IDLE;
    }
}

int deneb_status_has_active_print(const deneb_status_t *status)
{
    if (!status || deneb_print_req_is_manual_stopping(status->req))
        return 0;

    return deneb_print_control_phase_active(
        deneb_print_control_phase_from_state(status->state));
}

uint64_t deneb_status_file_refusal_id(const deneb_status_t *s)
{
    if (!s || s->fault || s->error.code != DENEB_ERROR_COMMAND ||
        (s->state != DENEB_PRINT_STATE_IDLE && s->state != DENEB_PRINT_STATE_COMPLETE) ||
        (s->req[0] && strcmp(s->req, deneb_status_state_name(s->state))) ||
        s->head_t_set != 0 || s->bed_t_set != 0 ||
        s->manual_state == DENEB_MANUAL_RUNNING || s->manual_state == DENEB_MANUAL_CANCELLING ||
        s->manual_state == DENEB_MANUAL_ERROR)
        return 0;
    return s->error.file_refusal_id;
}

static const char *safe_file(const char *file)
{
    return file && file[0] ? file : DENEB_PRINT_NONE_VALUE;
}

/* Check the original controller values before rounding them for display. */
bool deneb_status_material_sample_ready(const deneb_status_t *s)
{
    if (!s || (s->state != DENEB_PRINT_STATE_MANUAL_HEATING &&
               s->state != DENEB_PRINT_STATE_PAUSED) ||
        s->material_sample_ms <= 0 || s->head_report_target != s->head_t_set ||
        !deneb_material_temperature_ready(s->head_t_cur, s->head_t_set) ||
        s->head_t_set != (int)s->head_t_set)
        return false;
    long long now = deneb_service_context_monotonic_ms();
    return now >= s->material_sample_ms && now - s->material_sample_ms < DENEB_STATUS_STALE_MS;
}

/* Never drop telemetry to make room for an optional time. */
static int append_sample(char *out, size_t out_sz, int n, const char *key, long long ms)
{
    char sample[48];
    int added = snprintf(sample, sizeof(sample), ",\"%s\":\"%lld\"}", key, ms);
    if (added > 0 && (size_t)added < sizeof(sample) && (size_t)added <= out_sz - (size_t)n) {
        memcpy(out + n - 1, sample, (size_t)added + 1);
        n += added - 1;
    }
    return n;
}

int deneb_status_serialize_payload(const deneb_status_t *status, char *out, size_t out_sz)
{
    char file[256];
    char uuid[128];
    char source[80];
    char cloud_job_id[192];
    char req[80];
    char firmware[128];
    char machine_type[48];
    char error_detail[256];
    char flow_last_response[192];
    int n;

    if (!status || !out || out_sz == 0)
        return -1;

    deneb_json_escape_string(safe_file(status->file), file, sizeof(file));
    deneb_json_escape_string(status->uuid, uuid, sizeof(uuid));
    deneb_json_escape_string(status->source, source, sizeof(source));
    deneb_json_escape_string(status->cloud_job_id, cloud_job_id,
                             sizeof(cloud_job_id));
    deneb_json_escape_string(status->req[0] ? status->req : deneb_status_state_name(status->state),
                             req, sizeof(req));
    /* Identity comes only from M115. Unreported fields stay empty. */
    deneb_json_escape_string(status->firmware, firmware,
                             sizeof(firmware));
    deneb_json_escape_string(status->machine_type, machine_type,
                             sizeof(machine_type));
    deneb_json_escape_string(status->error.detail, error_detail, sizeof(error_detail));
    deneb_json_escape_string(status->flow_last_response, flow_last_response,
                             sizeof(flow_last_response));

    n = snprintf(out, out_sz,
                 "{\"file\":\"%s\",\"name\":\"%s\",\"headTset\":%.1f,"
                 "\"headTcur\":%.1f,\"bedTset\":%.1f,\"bedTcur\":%.1f,"
                 "%s%s%s%s\"topcapIsPresent\":%s,\"topcapTemperature\":%.1f,"
                 "\"X\":%.3f,\"Y\":%.3f,\"Z\":%.3f,\"E\":%.3f,"
                 "\"homeDistanceX\":%.3f,\"homeDistanceY\":%.3f,"
                 "\"homeDistanceZ\":%.3f,\"homeDistanceValid\":%s,"
                 "\"flowInflight\":%u,\"flowSent\":%u,\"flowAck\":%u,"
                 "\"flowResend\":%u,\"flowReject\":%u,"
                 "\"flowLastResponse\":\"%s\","
                 "\"jobQueueDepth\":%u,\"jobLineNumber\":%u,"
                 "\"commandLatencyMs\":%u,\"plannerStarvationCount\":%u,"
                 "\"positionReportCount\":%u,\"manualId\":\"%" PRIu64 "\",\"manualState\":%d,"
                 "\"finishDrainTicks\":%u,\"finishStableReports\":%u,"
                 "\"denebState\":\"%s\",\"denebActive\":%s,"
                 "\"denebStopAllowed\":%s,"
                 "\"denebErrorKey\":\"%s\",\"denebErrorCategory\":\"%s\","
                 "\"denebErrorDetail\":\"%s\","
                 "\"firmware\":\"%s\",\"machineType\":\"%s\",\"pcbId\":%d,"
                 "\"pcbIdValid\":%s,"
                 "\"uuid\":\"%s\",\"source\":\"%s\",\"cloud_job_id\":\"%s\","
                 "\"Ttot\":%d,"
                 "\"Tleft\":%d,\"req\":\"%s\",\"received_faults\":%s}",
                 file, file,
                 status->head_t_set, status->head_t_cur,
                 status->bed_t_set, status->bed_t_cur,
                 /* Either sensor can report first. A zero reading is valid
                  * only once that sensor has actually reported. */
                 !status->head_report_count ? "\"headMissing\":true," : "",
                 !status->bed_report_count ? "\"bedMissing\":true," : "",
                 /* Omit the flag until recovery can distinguish clear from unreadable. */
                 status->print_interrupted ? "\"printInterrupted\":true," :
                 status->print_interrupted_known ? "\"printInterrupted\":false," : "",
                 status->error.policy_refused &&
                 (status->error.code == DENEB_ERROR_COMMAND || status->error.code == DENEB_ERROR_STORAGE) &&
                 !status->fault && !status->head_t_set && !status->bed_t_set &&
                 (status->state == DENEB_PRINT_STATE_IDLE || status->state == DENEB_PRINT_STATE_COMPLETE)
                     ? "\"policyRefused\":true," : "",
                 status->topcap_present ? "true" : "false",
                 status->topcap_t_cur,
                 status->x, status->y, status->z, status->e,
                 status->home_x, status->home_y, status->home_z,
                 status->home_distance_valid ? "true" : "false",
                 status->flow_inflight, status->flow_sent, status->flow_ack,
                 status->flow_resend, status->flow_reject,
                 flow_last_response,
                 status->job_queue_depth, status->job_line_number,
                 status->command_latency_ms, status->planner_starvation_count,
                 status->position_report_count, status->manual_id, status->manual_state,
                 status->finish_drain_ticks, status->finish_stable_reports,
                 deneb_print_control_phase_name(
                     deneb_print_control_phase_from_state(status->state)),
                 deneb_status_has_active_print(status) ? "true" : "false",
                 (status->manual_state == DENEB_MANUAL_RUNNING ||
                  deneb_print_control_phase_stop_allowed(
                     deneb_print_control_phase_from_state(status->state))) ? "true" : "false",
                 status->error.key ? status->error.key : DENEB_PRINT_NONE_VALUE,
                 status->error.category ? status->error.category : DENEB_PRINT_NONE_VALUE,
                 error_detail,
                 firmware, machine_type, status->pcb_id,
                 status->pcb_id_valid ? "true" : "false",
                 uuid, source, cloud_job_id,
                 status->time_total, status->time_left,
                 req, status->fault ? "[1]" : "[]");

    if (n < 0 || (size_t)n >= out_sz)
        return -1;
    if (deneb_status_material_sample_ready(status))
        n = append_sample(out, out_sz, n, "materialSampleMs", status->material_sample_ms);
    if (status->manual_state == DENEB_MANUAL_RUNNING && status->material_phase &&
        out_sz - (size_t)n >= sizeof(",\"materialPhase\":2")) {
        int added = snprintf(out + n - 1, out_sz - (size_t)n + 1,
                             ",\"materialPhase\":%d}", (int)status->material_phase);
        if (added < 0)
            return -1;
        n += added - 1;
    }
    if (status->plate_id && !status->fault &&
        (status->state == DENEB_PRINT_STATE_IDLE || status->state == DENEB_PRINT_STATE_COMPLETE)) {
        int added = snprintf(out + n - 1, out_sz - (size_t)n + 1,
                             ",\"plateId\":\"%" PRIu64 "\"}", status->plate_id);
        if (added < 0 || (size_t)added > out_sz - (size_t)n)
            return -1;
        n += added - 1;
        /* Optional. Never lose the occupancy flag for lack of room. */
        if (deneb_print_is_job_uuid(status->plate_job_uuid) &&
            out_sz - (size_t)n >= sizeof(",\"plateJobUuid\":\"\"") + 36) {
            added = snprintf(out + n - 1, out_sz - (size_t)n + 1,
                             ",\"plateJobUuid\":\"%s\"}", status->plate_job_uuid);
            if (added < 0)
                return -1;
            n += added - 1;
        }
    }
    /* Never displace the core status from an already full frame. */
    static const char stopped[] = ",\"resumeNeedsStop\":true}";
    if (status->state == DENEB_PRINT_STATE_PAUSED && status->resume_needs_stop &&
        out_sz - (size_t)n >= sizeof(stopped) - 1) {
        memcpy(out + n - 1, stopped, sizeof(stopped));
        n += (int)sizeof(stopped) - 2;
    }
    if (status->state == DENEB_PRINT_STATE_PAUSED && status->change_target &&
        out_sz - (size_t)n >= sizeof(",\"changeTarget\":260,\"needsLoad\":true")) {
        int added = snprintf(out + n - 1, out_sz - (size_t)n + 1, ",\"changeTarget\":%d%s}",
                             status->change_target, status->needs_load ? ",\"needsLoad\":true" : "");
        if (added < 0)
            return -1;
        n += added - 1;
    }
    if (status->frame_light_pct >= 0 && status->frame_light_pct <= 100 &&
        out_sz - (size_t)n >= sizeof(",\"frameLightPct\":100")) {
        int added = snprintf(out + n - 1, out_sz - (size_t)n + 1,
                             ",\"frameLightPct\":%d}", status->frame_light_pct);
        if (added < 0)
            return -1;
        n += added - 1;
    }
    uint64_t refusal = deneb_status_file_refusal_id(status);
    if (refusal) {
        char field[48];
        int added = snprintf(field, sizeof(field), ",\"fileRefusalId\":\"%" PRIu64 "\"}", refusal);
        if (added > 0 && (size_t)added < sizeof(field) && (size_t)added <= out_sz - (size_t)n) {
            memcpy(out + n - 1, field, (size_t)added + 1);
            n += added - 1;
        }
    }
    /* Keep existing telemetry and advisories ahead of optional job details. */
    if (deneb_status_has_active_print(status) && status->state != DENEB_PRINT_STATE_ABORTING) {
        const struct { const char *key, *value; } fields[] = {
            {"jobWarning", status->job_warning},
            {"jobMaterial", status->job_material},
        };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            if (!fields[i].value[0])
                continue;
            char escaped[2 * sizeof(status->job_warning)];
            deneb_json_escape_string(fields[i].value, escaped, sizeof(escaped));
            if (out_sz - (size_t)n < sizeof(",\"\":\"\"") + strlen(fields[i].key) + strlen(escaped))
                break;
            int added = snprintf(out + n - 1, out_sz - (size_t)n + 1,
                                 ",\"%s\":\"%s\"}", fields[i].key, escaped);
            if (added < 0)
                return -1;
            n += added - 1;
        }
    }
    if (status->heat_off_id)
        n = append_sample(out, out_sz, n, "heatOffId", (long long)status->heat_off_id);
    if (status->print_interrupted && status->notice_sample_ms > 0)
        n = append_sample(out, out_sz, n, "noticeSampleMs", status->notice_sample_ms);
    /* A full frame keeps every older field and drops the ID. Clients treat a
     * missing ID as unknown, never as a different run. */
    if (status->job_run) {
        char field[48];
        int added = snprintf(field, sizeof(field), ",\"jobRun\":\"%" PRIu64 "\"}", status->job_run);
        if (added > 0 && (size_t)added < sizeof(field) && (size_t)added <= out_sz - (size_t)n) {
            memcpy(out + n - 1, field, (size_t)added + 1);
            n += added - 1;
        }
    }
    /* Optional and last. Without it Pause is offered, then refused. */
    static const char no_pause[] = ",\"pauseUnavailable\":true}";
    if (status->pause_unavailable &&
        out_sz - (size_t)n >= sizeof(no_pause) - 1) {
        memcpy(out + n - 1, no_pause, sizeof(no_pause));
        n += (int)sizeof(no_pause) - 2;
    }
    return n;
}

int deneb_status_serialize_frame(const deneb_status_t *status, char *out, size_t out_sz)
{
    static const char prefix[] = DENEB_PRINTSVC_STATUS_TOPIC "<";
    const size_t prefix_len = sizeof(prefix) - 1;
    int payload_len;

    if (!status || !out || out_sz <= prefix_len)
        return -1;

    memcpy(out, prefix, prefix_len);
    payload_len = deneb_status_serialize_payload(status, out + prefix_len,
                                                 out_sz - prefix_len);
    if (payload_len < 0)
        return -1;

    return (int)prefix_len + payload_len;
}
