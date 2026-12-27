/* SPDX-License-Identifier: MPL-2.0 */
#include "buildplate_level.h"
#include "command.h"
#include "command_audit.h"
#include "command_dispatch.h"
#include "command_format.h"
#include "command_reply.h"
#include "config.h"
#include "crc.h"
#include "diagnostics_export.h"
#include "diagnostics_log.h"
#include "error_map.h"
#include "flow_control.h"
#include "frame_light.h"
#include "gcode_control.h"
#include "gcode_command.h"
#include "heater_wait.h"
#include "ipc_zmq.h"
#include "json_field.h"
#include "json_file.h"
#include "json_string.h"
#include "job_control.h"
#include "job_check.h"
#include "job_lifecycle.h"
#include "job_streamer.h"
#include "background_action.h"
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include "macro_control.h"
#include "macro_registry.h"
#include "macro_runner.h"
#include "manual_motion.h"
#include "material_catalog.h"
#include "material_workflow.h"
#include "marlin_packet.h"
#include "motion_firmware.h"
#include "motion_observer.h"
#include "motion_policy.h"
#include "motion_runtime.h"
#include "motion_send_error.h"
#include "motion_sender.h"
#include "pause_resume.h"
#include "pause_resume_control.h"
#include "pending_job.h"
#include "pending_job_dispatch.h"
#include "pending_job_file.h"
#include "pending_job_registration.h"
#include "print_action_dispatch.h"
#include "printer_identity.h"
#include "printer_status_response.h"
#include "print_history.h"
#include "print_job_file.h"
#include "print_job_summary.h"
#include "print_macros.h"
#include "print_control.h"
#include "print_backend_route.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "print_string.h"
#include "runtime_diagnostics.h"
#include "settings_store.h"
#include "sha256.h"
#include "service.h"
#include "service_command.h"
#include "service_context.h"
#include "status.h"
#include "status_payload.h"
#include "status_state.h"
#include "status_parser.h"
#include "system_language.h"

#include <assert.h>
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static long long test_monotonic_ms = -1;

long long __real_deneb_service_context_monotonic_ms(void);

long long __wrap_deneb_service_context_monotonic_ms(void)
{
    return test_monotonic_ms >= 0 ? test_monotonic_ms :
                                   __real_deneb_service_context_monotonic_ms();
}

static void write_build_volume_fixture(const char *path,
                                       const char *bounds_metadata);

/* These synchronous controller fixtures start at the admission decision.
 * Let a delayed host worker finish. test_reviewed_job covers the live
 * service polls, including Stop while a storage read is blocked. */
int __real_deneb_job_check_begin(deneb_print_service_t *, const deneb_command_t *, deneb_job_check_result_t *);
int __wrap_deneb_job_check_begin(deneb_print_service_t *svc, const deneb_command_t *cmd,
                                 deneb_job_check_result_t *result)
{
    int rc = __real_deneb_job_check_begin(svc, cmd, result);
    while (rc > 0) {
        usleep(1000);
        rc = deneb_job_check_poll(svc, result);
    }
    return rc;
}

static unsigned int gcode_stream_close_calls;
void __real_deneb_gcode_stream_close(deneb_gcode_stream_t *stream);

void __wrap_deneb_gcode_stream_close(deneb_gcode_stream_t *stream)
{
    gcode_stream_close_calls++;
    __real_deneb_gcode_stream_close(stream);
}

static int buffer_contains_bytes(const uint8_t *buf, size_t len,
                                 const char *needle)
{
    size_t needle_len;

    if (!buf || !needle)
        return 0;
    needle_len = strlen(needle);
    if (needle_len == 0 || needle_len > len)
        return 0;

    for (size_t i = 0; i + needle_len <= len; i++) {
        if (memcmp(buf + i, needle, needle_len) == 0)
            return 1;
    }
    return 0;
}

static void test_command_parse(void)
{
    deneb_command_t cmd;

    assert(deneb_command_parse("JOB<{\"file\":\"/mnt/sda1/cube.gcode\",\"source\":\"USB\",\"uuid\":\"abc\"}", &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_JOB);
    assert(strcmp(cmd.file, "/mnt/sda1/cube.gcode") == 0);
    assert(strcmp(cmd.source, "USB") == 0);
    assert(strcmp(cmd.uuid, "abc") == 0);
    assert(deneb_command_parse("JOB<{\"file\":\"/tmp/a.gcode\",\"bedTset\":60,\"headTset\":210}", &cmd) == 0);
    assert(cmd.bed_target == 60.0f);
    assert(cmd.head_target == 210.0f);

    assert(deneb_command_parse("GCODE<[\"M105\",\"G28 X Y\"]", &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_GCODE);
    assert(cmd.gcode_count == 2);
    assert(strcmp(cmd.gcode[1], "G28 X Y") == 0);

    assert(deneb_command_parse("BOGUS<{}", &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_UNKNOWN);
    assert(strcmp(cmd.verb, "BOGUS") == 0);
    assert(deneb_command_parse("BOGUS", &cmd) < 0);
}

static void test_command_format_round_trip(void)
{
    deneb_command_t cmd;
    char frame[1024];
    char path[256];
    const char *gcodes[] = {"M105", "G1 X10 Y20"};

    assert(deneb_command_format_gcode(gcodes, 2, frame, sizeof(frame)) > 0);
    assert(strcmp(frame, "GCODE<[\"M105\",\"G1 X10 Y20\"]") == 0);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_GCODE);
    assert(cmd.gcode_count == 2);
    assert(strcmp(cmd.gcode[0], "M105") == 0);
    assert(strcmp(cmd.gcode[1], "G1 X10 Y20") == 0);

    assert(deneb_command_format_macro(DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD,
                                      frame, sizeof(frame)) > 0);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_MACRO);
    assert(strcmp(cmd.macro, DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD) == 0);

    deneb_print_job_start_plan_t start_plan = {
        .path = "/home/3D/cube.gcode", .source = "Cura", .uuid = "uuid-1",
        .cloud_job_id = "cloud-job-1", .bed_target = 60.0f, .nozzle_target = 210.0f
    };
    assert(deneb_command_format_job(&start_plan, frame, sizeof(frame)) > 0);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_JOB);
    assert(strcmp(cmd.file, "/home/3D/cube.gcode") == 0);
    assert(strcmp(cmd.source, "Cura") == 0);
    assert(strcmp(cmd.uuid, "uuid-1") == 0);
    assert(strcmp(cmd.cloud_job_id, "cloud-job-1") == 0);
    assert(cmd.bed_target == 60.0f);
    assert(cmd.head_target == 210.0f);
    assert(!cmd.attempt.high);
    start_plan.uuid = "86ab818f-15e4-42e8-9dc7-16e18d2c2880";
    start_plan.tracker = 123;
    start_plan.attempt = (deneb_start_attempt_t){UINT64_C(0x123456789abcdef0), 42};
    assert(deneb_command_format_job(&start_plan, frame, sizeof(frame)) > 0);
    assert(!deneb_command_parse(frame, &cmd));
    assert(cmd.tracker == start_plan.tracker && cmd.attempt.high == start_plan.attempt.high &&
           cmd.attempt.low == start_plan.attempt.low);
    char *stamp = strstr(frame, "0000007b123456789abcdef0000000000000002a");
    assert(stamp);
    stamp[0] = '8';
    assert(deneb_command_parse(frame, &cmd) < 0);
    memset(stamp, '0', 40);
    assert(deneb_command_parse(frame, &cmd) < 0);
    stamp[8] = '1';
    stamp[39] = 'x';
    assert(deneb_command_parse(frame, &cmd) < 0);
    assert(deneb_command_extract_job_path("{\"path\":\"/home/3D/path.gcode\"}",
                                          path, sizeof(path)) == 0);
    assert(strcmp(path, "/home/3D/path.gcode") == 0);
    assert(deneb_command_extract_job_path("{\"path\":\"none\",\"file\":\"/home/3D/file.gcode\"}",
                                          path, sizeof(path)) == 0);
    assert(strcmp(path, "/home/3D/file.gcode") == 0);
    assert(deneb_command_extract_job_path("{\"file\":\"none\"}",
                                          path, sizeof(path)) != 0);

    assert(deneb_command_format_action(DENEB_COMMAND_VERB_ABORT, frame, sizeof(frame)) > 0);
    assert(strcmp(frame, "ABORT<{}") == 0);
    {
        deneb_command_frame_plan_t plan;

        assert(deneb_command_plan_frame(DENEB_COMMAND_VERB_ABORT, "{}",
                                        frame, sizeof(frame), &plan) > 0);
        assert(strcmp(frame, "ABORT<{}") == 0);
        assert(plan.len == (int)strlen(frame));
        assert(!plan.has_job_path);

        assert(deneb_command_plan_frame(DENEB_COMMAND_VERB_PAUSE, NULL,
                                        frame, sizeof(frame), NULL) > 0);
        assert(strcmp(frame, "PAUSE<{}") == 0);

        assert(deneb_command_plan_frame(
                   DENEB_COMMAND_VERB_GCODE, "[\"M105\"]", frame,
                   sizeof(frame), &plan) > 0);
        assert(strcmp(frame, "GCODE<[\"M105\"]") == 0);
        assert(!plan.has_job_path);

        assert(deneb_command_plan_frame(
                   DENEB_COMMAND_VERB_JOB,
                   "{\"path\":\"/home/3D/planned.gcode\"}", frame,
                   sizeof(frame), &plan) > 0);
        assert(strcmp(frame, "JOB<{\"path\":\"/home/3D/planned.gcode\"}") == 0);
        assert(plan.has_job_path);
        assert(strcmp(plan.job_path, "/home/3D/planned.gcode") == 0);

        assert(deneb_command_plan_frame(NULL, "{}", frame,
                                        sizeof(frame), &plan) < 0);
        assert(plan.len < 0);
    }
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_PAUSE, NULL,
                                    frame, sizeof(frame)) > 0);
    assert(strcmp(frame, "PAUSE<{}") == 0);
    assert(deneb_command_format_raw(DENEB_COMMAND_VERB_JOB,
                                    "{\"file\":\"cube.gcode\"}",
                                    frame, sizeof(frame)) > 0);
    assert(strcmp(frame, "JOB<{\"file\":\"cube.gcode\"}") == 0);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_JOB);
    assert(strcmp(cmd.file, "cube.gcode") == 0);
    assert(deneb_command_format_action(DENEB_COMMAND_VERB_ABORT, frame, sizeof(frame)) > 0);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(cmd.type == DENEB_COMMAND_ABORT);
}

static void test_command_reply_helpers(void)
{
    char reply[256];

    assert(deneb_command_reply_ok(reply, sizeof(reply), "job accepted") == 0);
    assert(strcmp(reply, "{\"status\":\"ok\",\"message\":\"job accepted\"}") == 0);

    assert(deneb_command_reply_error(reply, sizeof(reply),
                                     "bad \"quoted\" path") == 0);
    assert(strcmp(reply,
                  "{\"status\":\"error\",\"message\":\"bad \\\"quoted\\\" path\"}") == 0);

    assert(deneb_command_reply_json(reply, 8, "ok", "too long") < 0);
}

static void test_command_dispatch_policy(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];

    deneb_print_service_init(&svc);
    assert(deneb_command_dispatch_handle(NULL, &cmd, reply, sizeof(reply)) < 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) == 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<", reply, sizeof(reply)) < 0);
    assert(deneb_command_parse("CHECK_IDLE<{\"format\":false}", &cmd) < 0);
    assert(deneb_command_parse("CHECK_IDLE<{\"format\":true}x", &cmd) < 0);
    svc.status.fault = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    svc.status.fault = 0;
    svc.finish_cleanup_pending = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    svc.finish_cleanup_pending = 0;

    /* The request was correct at the Web snapshot but another job is now
     * running. Exercise the final identity check through the real parser. */
    const char *verbs[] = {"PAUSE", "RESUME", "ABORT"};
    const char *id = "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
    deneb_job_lifecycle_start(&svc.status, "next.gcode", "Cura",
        "22222222-2222-4333-8aaa-bbbbbbbbbbbb", NULL, 0, 0);
    svc.job_active = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    for (size_t i = 0; i < sizeof(verbs) / sizeof(verbs[0]); ++i) {
        char frame[96];
        snprintf(frame, sizeof(frame), "%s<{\"uuid\":\"%s\"}", verbs[i], id);
        assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
        assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
        assert(svc.job_active && !svc.abort_cleanup_pending && !deneb_flow_inflight(&svc.flow));
    }
    assert(deneb_command_parse("ABORT<{\"uuid\":\"\"}", &cmd) < 0);
    assert(deneb_command_parse("ABORT<{\"uuid\":\"00000000-0000-0000-0000-000000000000\"}", &cmd) < 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc,
        "ABORT<{\"uuid\":\"22222222-2222-4333-8aaa-bbbbbbbbbbbb\"}", reply, sizeof(reply)) == 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == 0);

    /* A Stop meant for a USB job leaves an upload that replaced it alone. */
    static const char usb_stop[] = "ABORT<{\"uuid\":\"" DENEB_PRINT_DEFAULT_JOB_UUID "\"}";
    assert(deneb_command_parse("ABORT<{\"uuid\":\"deneb-current-jobs\"}", &cmd) < 0);
    deneb_print_service_init(&svc);
    deneb_job_lifecycle_start(&svc.status, "next.gcode", "Cura", id, NULL, 0, 0);
    svc.job_active = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, usb_stop, reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE && svc.job_active);
    deneb_print_service_init(&svc);
    deneb_job_lifecycle_start(&svc.status, "usb.gcode", "USB", DENEB_PRINT_DEFAULT_JOB_UUID, NULL, 0, 0);
    svc.job_active = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, usb_stop, reply, sizeof(reply)) == 0);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M105\",\"G28 X Y\"]", &cmd) == 0);
    assert(deneb_command_dispatch_handle(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "\"status\":\"ok\"") != NULL);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);

    assert(deneb_command_parse("PAUSE<{}", &cmd) == 0);
    assert(deneb_command_dispatch_handle(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no active print to pause") != NULL);

    assert(deneb_command_parse("JOB<{}", &cmd) == 0);
    assert(deneb_command_dispatch_handle(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "missing job file") != NULL);
}

static void drain_manual_queue(deneb_print_service_t *svc)
{
    for (int i = 0; i < 128 && svc->gcode_queue_active; ++i) {
        deneb_flow_clear_inflight(&svc->flow);
        assert(deneb_gcode_control_poll(svc) >= 0);
    }
    assert(!svc->gcode_queue_active);
}

static void assert_standalone_heat(const deneb_status_t *status)
{
    deneb_backend_status_state_t state;
    char retained[128] = "", payload[1536];
    assert(status->state == DENEB_PRINT_STATE_MANUAL_HEATING);
    assert(!deneb_status_has_active_print(status));
    assert(deneb_status_serialize_payload(status, payload, sizeof(payload)) > 0);
    assert(strstr(payload, "\"denebState\":\"heating\""));
    deneb_status_state_init(&state);
    assert(deneb_status_state_apply_json(&state, NULL, payload, retained,
                                          sizeof(retained), NULL, 42) == 0);
    assert(state.connected && !state.is_printing && !state.is_paused);
    assert(state.has_native_active && !state.native_active);
    assert(state.has_native_stop_allowed && state.native_stop_allowed);
    assert(deneb_status_state_manual_busy(&state));
    /* A new target may follow, but not while a queue of commands runs. */
    assert(deneb_status_state_heater_allowed(&state) == (state.manual_state != DENEB_MANUAL_RUNNING));
    assert(!deneb_status_state_has_print_context(&state));
    assert(!strcmp(deneb_print_status_label_with_req(
        state.connected, state.has_error, state.is_paused, state.is_printing,
        state.current_req, state.native_active), "heating"));
    assert(deneb_print_display_state_with_req(
        state.connected, state.has_error, state.is_paused, state.is_printing,
        0, 0, state.time_total, state.current_req) == DENEB_PRINT_DISPLAY_STATE_HEATING);
}

static void test_standalone_heat(void)
{
    deneb_print_service_t svc;
    char reply[256];
    deneb_print_service_init(&svc);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M104 S50\"]", reply, sizeof(reply)) == 0);
    assert_standalone_heat(&svc.status);
    const char *job = "JOB<{\"file\":\"/tmp/manual-heating.gcode\"}";
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "stop manual heating") && !svc.job_active);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}", reply, sizeof(reply)) < 0);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M104 S0\"]", reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_status_parse_marlin_line(&svc.status, "T0:25/0 B25/40@0") == DENEB_PARSE_TEMPERATURE);
    /* The observed bed target blocks admission before status refresh, too. */
    assert(deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "stop manual heating") && !svc.job_active);
    deneb_gcode_control_refresh_manual_status(&svc);
    assert_standalone_heat(&svc.status);
    svc.status.bed_t_set = 0;
    assert(deneb_printsvc_ipc_handle_frame(&svc, job, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "stop manual heating") && !svc.job_active);

    /* A completed job can leave timing metadata behind. */
    deneb_job_lifecycle_complete(&svc.status);
    svc.status.time_total = 120;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M140 S40\"]", reply, sizeof(reply)) == 0);
    assert_standalone_heat(&svc.status);
    assert(svc.status.time_total == 0 && svc.status.time_left == 0);

    /* An active print retains its preheat and streaming states. */
    deneb_print_service_init(&svc);
    svc.job_active = 1;
    deneb_job_lifecycle_start(&svc.status, "sample.gcode", NULL, NULL, NULL, 40, 50);
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING && deneb_status_has_active_print(&svc.status));
    deneb_job_lifecycle_streaming(&svc.status);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M140 S35\"]", reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING && deneb_status_has_active_print(&svc.status));
    assert(!deneb_print_req_is_manual_heating(svc.status.req));
}

static void test_frame_light_status(void)
{
    deneb_print_service_t svc;
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    assert(state.frame_light_pct == -1);
    char payload[1536], retained[128] = "", line[32], frame[64], reply[128];
    deneb_print_service_init(&svc);
    int initial = deneb_status_serialize_payload(&svc.status, payload, sizeof(payload));
    assert(initial > 0 && !strstr(payload, "frameLightPct"));
    for (int i = 0; i <= 100; ++i) {
        deneb_print_service_init(&svc);
        assert(deneb_gcode_format_frame_light(i, line, sizeof(line)) == 0);
        snprintf(frame, sizeof(frame), "GCODE<[\"%s\"]", line);
        assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) == 0);
        assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
        assert(strstr(payload, "\"frameLightPct\":"));
        assert(deneb_status_state_apply_json(&state, NULL, payload, retained,
                                             sizeof(retained), NULL, 42) == 0);
        assert(state.frame_light_pct == i);
    }
    /* No earlier target survives a new snapshot without a usable report. */
    const char *absent[] = {"{}", "{\"frameLightPct\":-1}", "{\"frameLightPct\":101}",
                            "{\"frameLightPct\":\"bad\"}"};
    for (size_t i = 0; i < sizeof(absent) / sizeof(absent[0]); i++) {
        state.frame_light_pct = 50;
        assert(deneb_status_state_apply_json(&state, NULL, absent[i], retained,
                                             sizeof(retained), NULL, 43) == 0);
        assert(state.frame_light_pct == -1);
    }
    deneb_status_init(&svc.status);
    deneb_gcode_note_sent(&svc.status, "m142 W128 ; frame");
    assert(svc.status.frame_light_pct == 50);
    /* A small buffer must still carry the complete core status. */
    assert(deneb_status_serialize_payload(&svc.status, payload, (size_t)initial + 1) == initial);
    assert(!strstr(payload, "frameLightPct") && payload[initial - 1] == '}');
    deneb_gcode_note_sent(&svc.status, "M104 S170");
    assert(svc.status.frame_light_pct == 50 && svc.status.head_t_set == 170);
    deneb_gcode_note_sent(&svc.status, "M142 w256");
    assert(svc.status.frame_light_pct == -1);
    deneb_gcode_note_sent(&svc.status, "M142 w0");
    assert(svc.status.frame_light_pct == 0);
    deneb_gcode_note_sent(&svc.status, "M142 w20.5");
    assert(svc.status.frame_light_pct == -1);
    /* Targets follow what the controller makes of the numbers. */
    deneb_gcode_note_sent(&svc.status, "N7 M1400e-1 S6e1");
    deneb_gcode_note_sent(&svc.status, "M104e-1 S250");
    deneb_gcode_note_sent(&svc.status, "M104 T1 S250");
    deneb_gcode_note_sent(&svc.status, "m104 S250");
    assert(svc.status.bed_t_set == 60 && svc.status.head_t_set == 170);
    deneb_gcode_note_sent(&svc.status, "M104 S");
    assert(svc.status.head_t_set == 0);
}

/* The heater limit and the range check both read a line through this. */
static void test_line_reading(void)
{
    static const struct { const char *line; char letter; unsigned code; char word; int there; float value; } row[] = {
        {"G1 X10", 'G', 1, 'X', 1, 10}, {"G01X10Y5", 'G', 1, 'Y', 1, 5}, {"N7 G1 X10*12", 'G', 1, 'X', 1, 10},
        {"N12G0Z-3.5", 'G', 0, 'Z', 1, -3.5f}, {"X5 G1", 'G', 1, 'X', 1, 5}, {"M104 S200 G1", 'G', 1, 'S', 1, 200},
        {"G1e1 X1", 'G', 1, 'X', 1, 1}, {"G1.9 X1", 'G', 1, 'X', 1, 1}, {"G+1 X1", 'G', 1, 'X', 1, 1},
        {"G 28 X", 'G', 28, 'X', 1, 0}, {"G0x1C X", 'G', 0, 'X', 1, 0}, {"g1 X10", 0, 0, 'X', 1, 10},
        {"G1 x10", 'G', 1, 'X', 0, 0}, {"G1 X1 X2", 'G', 1, 'X', 1, 1}, {"G1 X5 ;Y2", 'G', 1, 'Y', 1, 2},
        {"M104 S200", 'M', 104, 'S', 1, 200}, {"M0104 S+2e2", 'M', 104, 'S', 1, 200}, {"M 104 S 200", 'M', 104, 'S', 1, 200},
        {"M104.0S.5", 'M', 104, 'S', 1, .5f}, {"M104.9 S", 'M', 104, 'S', 1, 0}, {"M+104", 'M', 104, 'S', 0, 0},
        {"M104e-1 S1", 'M', 10, 'S', 1, 1}, {"M1400E-1 S1", 'M', 140, 'S', 1, 1}, {"M6564E1 S1", 'M', 104, 'S', 1, 1},
        {"M65640 S0x20", 'M', 104, 'S', 1, 0}, {"M0x68 S-0X2", 'M', 0, 'S', 1, 0}, {"M1e99", 'M', 0, 'S', 0, 0},
        {"m104 S1", 0, 0, 'S', 1, 1}, {"T0 S1", 0, 0, 'S', 1, 1}, {"", 0, 0, 'S', 0, 0}
    };
    for (size_t i = 0; i < sizeof(row) / sizeof(row[0]); ++i) {
        deneb_gcode_opcode_t op = deneb_gcode_opcode(row[i].line);
        float value = 0;
        bool there = deneb_gcode_word(row[i].line, row[i].word, &value);
        if (op.letter != row[i].letter || op.code != row[i].code ||
            there != row[i].there || value != row[i].value) {
            fprintf(stderr, "%s: %d %u, %c %d %g\n", row[i].line, op.letter, op.code,
                    row[i].word, there, value);
            abort();
        }
    }
}

static void test_gcode_control_policy(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];
    char payload[1536];

    deneb_print_service_init(&svc);
    svc.manual_position.ready = true;
    assert(deneb_command_parse("GCODE<[\"M105\",\"G28 X Y\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(strstr(reply, "\"status\":\"ok\"") != NULL);
    assert(deneb_flow_inflight(&svc.flow) == 2);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M140 S40\",\"M104 S50\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(strstr(reply, "\"status\":\"ok\"") != NULL);
    assert(svc.status.bed_t_set == 40.0f);
    assert(svc.status.head_t_set == 50.0f);
    assert_standalone_heat(&svc.status);
    assert(deneb_status_serialize_payload(&svc.status, payload,
                                          sizeof(payload)) > 0);
    assert(strstr(payload, "\"denebActive\":false") != NULL);
    assert(strstr(payload, "\"denebStopAllowed\":true") != NULL);

    drain_manual_queue(&svc);
    assert_standalone_heat(&svc.status);
    assert(deneb_command_parse("GCODE<[\"M140 S0\",\"M104 S0\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(svc.status.bed_t_set == 0.0f);
    assert(svc.status.head_t_set == 0.0f);
    drain_manual_queue(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(deneb_status_serialize_payload(&svc.status, payload,
                                          sizeof(payload)) > 0);
    assert(strstr(payload, "\"denebActive\":false") != NULL);
    assert(strstr(payload, "\"denebStopAllowed\":false") != NULL);

    svc.status.state = DENEB_PRINT_STATE_PREPARING;
    snprintf(svc.status.req, sizeof(svc.status.req), "%s",
             DENEB_PRINT_REQ_PREHEATING);
    svc.status.bed_t_set = 0.0f;
    svc.status.head_t_set = 0.0f;
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.req, DENEB_PRINT_REQ_IDLE) == 0);

    svc.status.state = DENEB_PRINT_STATE_PREPARING;
    snprintf(svc.status.req, sizeof(svc.status.req), "%s",
             DENEB_PRINT_REQ_PREHEATING);
    svc.heater_wait.active = 1;
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    svc.heater_wait.active = 0;

    svc.status.state = DENEB_PRINT_STATE_COMPLETE;
    snprintf(svc.status.req, sizeof(svc.status.req), "%s",
             DENEB_PRINT_REQ_COMPLETE);
    deneb_gcode_control_refresh_manual_status(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
    assert(strcmp(svc.status.req, DENEB_PRINT_REQ_COMPLETE) == 0);

    deneb_print_service_init(&svc);
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    assert(deneb_command_parse("GCODE<[\"M140 S0\",\"M104 S0\",\"M105\",\"M105\",\"M105\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(svc.gcode_queue_active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    deneb_flow_clear_inflight(&svc.flow);
    drain_manual_queue(&svc);
    assert(!svc.gcode_queue_active);
    assert(svc.status.bed_t_set == 0.0f);
    assert(svc.status.head_t_set == 0.0f);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);

    deneb_print_service_init(&svc);
    svc.manual_position.ready = true;
    assert(deneb_command_parse("GCODE<[\"M190 S55\",\"G1 X2\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(svc.gcode_queue_active);
    assert_standalone_heat(&svc.status);
    assert(svc.status.bed_t_set == 55.0f);
    assert(deneb_command_parse("GCODE<[\"M140 S0\"]", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(svc.status.bed_t_set == 55.0f && svc.heater_wait.active);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(deneb_command_parse("ABORT<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply,
                                              sizeof(reply)) < 0);
    assert(!svc.gcode_queue_active);
    assert(svc.gcode_queue_count == 0);
    assert(svc.status.bed_t_set == 55.0f);
    assert(svc.status.fault && svc.status.manual_state == DENEB_MANUAL_ERROR);
    assert(!svc.abort_cleanup_pending && deneb_flow_inflight(&svc.flow) == 0);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M117 hello\",\"M190 S55\",\"M109 S205\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(strstr(reply, "\"status\":\"ok\"") != NULL);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(svc.gcode_queue_active);
    assert(svc.status.bed_t_set == 55.0f);
    assert(svc.heater_wait.active);
    assert(svc.heater_wait.wait_bed);
    assert(!svc.heater_wait.wait_head);
    assert(deneb_gcode_control_poll(&svc) == 0);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    svc.status.bed_t_cur = 55.0f;
    assert(deneb_gcode_control_poll(&svc) == 0);
    assert(deneb_flow_inflight(&svc.flow) == 2);
    assert(svc.status.head_t_set == 205.0f);
    assert(svc.heater_wait.active);
    assert(!svc.heater_wait.wait_bed);
    assert(svc.heater_wait.wait_head);
    assert_standalone_heat(&svc.status);
    svc.status.head_t_cur = 205.0f;
    drain_manual_queue(&svc);
    assert_standalone_heat(&svc.status);
    assert(!svc.gcode_queue_active);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M190 S55\",\"G1 X2\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) >= 0);
    assert(svc.gcode_queue_active);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(svc.gcode_queue_index == 1);
    assert(deneb_gcode_control_poll(&svc) == 0);
    assert(svc.gcode_queue_index == 1);
    svc.status.bed_t_cur = 55.0f;
    drain_manual_queue(&svc);
    assert(!svc.gcode_queue_active);
    assert(deneb_flow_inflight(&svc.flow) == 0);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M105\"]", &cmd) == 0);
    svc.serial_ready = 1;
    svc.serial.fd = -1;
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_gcode_control_poll(&svc) < 0);
    assert(svc.status.error.code == DENEB_ERROR_SERIAL);
}

static void acknowledge_pause_drain(deneb_print_service_t *svc)
{
    assert(deneb_pause_resume_control_poll(svc) == 0);
    assert(!svc->pause_position_probe_sent);
    assert(deneb_flow_has_pending_barrier(&svc->flow));
    assert(deneb_flow_handle_response(&svc->flow, "ok", NULL) == 1);
    assert(deneb_pause_resume_control_poll(svc) == 0);
    assert(!svc->pause_position_probe_sent);
    assert(deneb_flow_inflight(&svc->flow) == 1);
    assert(deneb_flow_handle_response(&svc->flow, "ok", NULL) == 1);
}

static void test_pause_resume_control_policy(void)
{
    deneb_print_service_t svc;
    char reply[256];

    deneb_print_service_init(&svc);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no active print to pause") != NULL);

    svc.status.state = DENEB_PRINT_STATE_PREPARING;
    svc.heater_wait.active = 1;
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) < 0);
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) < 0);
    svc.job_active = 1;
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "invalid pause snapshot") != NULL);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);

    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    svc.job_had_nozzle_target = true;
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(svc.pause_position_probe_pending);
    assert(!svc.pause_position_probe_sent);
    assert(!svc.paused_position_valid);

    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    svc.status.position_report_count = 1;
    svc.status.x = 120.0f;
    svc.status.y = 80.0f;
    svc.status.z = 12.0f;
    svc.status.e = 4.2f;
    svc.status.r0 = -3.0f;
    svc.status.head_t_set = 210.0f;
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(svc.pause_position_probe_pending);
    assert(!svc.pause_position_probe_sent);
    assert(!svc.paused_position_valid);
    acknowledge_pause_drain(&svc);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.pause_position_probe_sent);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.pause_position_probe_pending);
    assert(svc.pause_position_probe_sent);
    assert(!svc.paused_position_valid);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "pause/resume already pending") != NULL);
    svc.status.head_t_set = 0.0f;
    svc.status.position_report_count = 2;
    svc.flow.moves_made = true;
    svc.status.x = 121.0f;
    svc.status.y = 81.0f;
    assert(deneb_pause_resume_control_poll(&svc) == 1);
    assert(!svc.pause_position_probe_pending);
    assert(svc.paused_position_valid);
    assert(svc.paused_x == 121.0f);
    assert(svc.paused_y == 81.0f);
    assert(svc.paused_nozzle_setpoint == 210.0f);
    assert(!svc.status.resume_needs_stop);
    assert(!deneb_pause_resume_control_busy(&svc));
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) == 0);
    assert(svc.resume_policy_pending);
    assert(strcmp(svc.resume_policy.commands[0], "M104 S210") == 0);
    assert(strcmp(svc.resume_policy.commands[1], "M105") == 0);
    assert(svc.status.head_t_set == 210.0f);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.resume_policy_index == 1);
    assert(svc.heater_wait.active);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.resume_policy_index == 1);

    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    svc.paused_position_valid = 1;
    svc.status.position_report_count = 1;
    svc.status.x = svc.paused_x = 120.0f;
    svc.status.y = svc.paused_y = 80.0f;
    svc.status.z = svc.paused_z = 12.0f;
    const float rejected[] = {0.0f, NAN, -1.0f, DENEB_GCODE_MAX_NOZZLE_TEMP_C + 1};
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        svc.paused_nozzle_setpoint = rejected[i];
        assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) < 0);
        assert(strstr(reply, "no valid saved nozzle target"));
        assert(!svc.resume_policy_pending && !svc.heater_wait.active);
        assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
        assert(svc.flow.sent_count == 0 && svc.paused_position_valid);
    }
    svc.status.x += 1;
    assert(deneb_pause_resume_control_poll(&svc) < 0);
    assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
}

static int command_audit_fake_handler(void *ctx, const deneb_command_t *cmd,
                                      char *reply, size_t reply_sz)
{
    deneb_print_service_t *svc = (deneb_print_service_t *)ctx;

    assert(svc != NULL);
    assert(cmd != NULL);
    assert(reply != NULL);
    assert(reply_sz > 0);
    svc->job_active = 1;
    svc->job_stream.line_number = 77;
    snprintf(reply, reply_sz, "{\"status\":\"ok\",\"message\":\"audited\"}");
    return 0;
}

static void test_command_audit_policy(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];

    assert(deneb_command_audit_elapsed_ms(100, 90) == 0);
    assert(deneb_command_audit_elapsed_ms(100, 60150) == 60000);
    assert(deneb_command_audit_elapsed_ms(100, 250) == 150);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("PAUSE<{}", &cmd) == 0);
    assert(deneb_command_audit_run(NULL, &cmd, reply, sizeof(reply),
                                   command_audit_fake_handler, &svc) < 0);
    assert(deneb_command_audit_run(&svc, &cmd, reply, sizeof(reply),
                                   NULL, &svc) < 0);
    assert(deneb_command_audit_run(&svc, &cmd, reply, sizeof(reply),
                                   command_audit_fake_handler, &svc) == 0);
    assert(strstr(reply, "audited") != NULL);
    assert(svc.status.job_queue_depth == 1);
    assert(svc.status.job_line_number == 77);
}

static void expect_missing_readings(const deneb_status_t *status, bool nozzle, bool bed)
{
    char frame[1536];
    deneb_status_payload_t payload;
    assert(deneb_status_serialize_frame(status, frame, sizeof(frame)) > 0);
    assert(!strncmp(frame, "10001<", 6));
    assert(deneb_status_payload_parse(frame + 6, &payload) == 0);
    assert(payload.nozzle_temp_missing == nozzle && payload.bed_temp_missing == bed);
    assert(payload.nozzle_temp_cur == status->head_t_cur && payload.bed_temp_cur == status->bed_t_cur);
}

static void test_first_temperature_reports(void)
{
    deneb_status_t status;
    deneb_status_init(&status);
    assert(!status.fault);
    expect_missing_readings(&status, true, true);
    assert(deneb_status_parse_marlin_line(&status, "ok T:0 /0") == DENEB_PARSE_TEMPERATURE);
    expect_missing_readings(&status, false, true);
    assert(deneb_status_parse_marlin_line(&status, "B:21 /0") == DENEB_PARSE_TEMPERATURE);
    expect_missing_readings(&status, false, false);

    deneb_status_init(&status);
    expect_missing_readings(&status, true, true);
    assert(deneb_status_parse_marlin_line(&status, "ok B:0 /0") == DENEB_PARSE_TEMPERATURE);
    expect_missing_readings(&status, true, false);
    status.fault = true;
    expect_missing_readings(&status, true, false);
}

static void test_status_frame(void)
{
    deneb_status_t status;
    char frame[1536];

    deneb_status_init(&status);
    status.flow_inflight = 2;
    status.flow_sent = 3;
    status.flow_ack = 1;
    status.flow_resend = 4;
    status.flow_reject = 5;
    status.job_queue_depth = 1;
    status.command_latency_ms = 9;
    status.planner_starvation_count = 7;
    status.position_report_count = 8;
    status.finish_drain_ticks = 9;
    status.finish_stable_reports = 3;
    snprintf(status.flow_last_response, sizeof(status.flow_last_response),
             "Resend: \"7\"");
    snprintf(status.file, sizeof(status.file), "cube\"one.gcode");
    snprintf(status.source, sizeof(status.source), "USB\\front");
    snprintf(status.firmware, sizeof(status.firmware), "Apr 30 2020 12:57:04");
    snprintf(status.machine_type, sizeof(status.machine_type), "E2");
    status.pcb_id = 4;
    status.pcb_id_valid = true;
    status.topcap_present = true;
    status.topcap_t_cur = 32.5f;
    status.error = deneb_error_make(DENEB_ERROR_THERMAL, "heater \"fault\"");
    assert(deneb_status_serialize_frame(&status, frame, sizeof(frame)) > 0);
    assert(strncmp(frame, "10001<", 6) == 0);
    assert(strstr(frame, "\"file\":\"cube\\\"one.gcode\"") != NULL);
    assert(strstr(frame, "\"source\":\"USB\\\\front\"") != NULL);
    assert(strstr(frame, "\"flowInflight\":2") != NULL);
    assert(strstr(frame, "\"flowSent\":3") != NULL);
    assert(strstr(frame, "\"flowAck\":1") != NULL);
    assert(strstr(frame, "\"flowResend\":4") != NULL);
    assert(strstr(frame, "\"flowReject\":5") != NULL);
    assert(strstr(frame, "\"flowLastResponse\":\"Resend: \\\"7\\\"\"") != NULL);
    assert(strstr(frame, "\"jobQueueDepth\":1") != NULL);
    assert(strstr(frame, "\"commandLatencyMs\":9") != NULL);
    assert(strstr(frame, "\"plannerStarvationCount\":7") != NULL);
    assert(strstr(frame, "\"positionReportCount\":8") != NULL);
    assert(strstr(frame, "\"finishDrainTicks\":9") != NULL);
    assert(strstr(frame, "\"finishStableReports\":3") != NULL);
    assert(strstr(frame, "\"denebState\":\"idle\"") != NULL);
    assert(strstr(frame, "\"denebActive\":false") != NULL);
    assert(strstr(frame, "\"denebStopAllowed\":false") != NULL);
    assert(strstr(frame, "\"denebErrorKey\":\"thermal_fault\"") != NULL);
    assert(strstr(frame, "\"denebErrorCategory\":\"thermal\"") != NULL);
    assert(strstr(frame, "\"denebErrorDetail\":\"heater \\\"fault\\\"\"") != NULL);
    assert(strstr(frame, "\"firmware\":\"Apr 30 2020 12:57:04\"") != NULL);
    assert(strstr(frame, "\"machineType\":\"E2\"") != NULL);
    assert(strstr(frame, "\"pcbId\":4") != NULL);
    assert(strstr(frame, "\"pcbIdValid\":true") != NULL);
    assert(strstr(frame, "\"topcapIsPresent\":true") != NULL);
    assert(strstr(frame, "\"topcapTemperature\":32.5") != NULL);
}

static void test_error_mapping(void)
{
    deneb_error_t error;

    error = deneb_error_from_marlin_line("Error:Thermal runaway, system stopped");
    assert(error.code == DENEB_ERROR_THERMAL);
    assert(strcmp(error.key, "thermal_fault") == 0);
    assert(strcmp(error.category, "thermal") == 0);

    error = deneb_error_from_marlin_line("Error:Homing failed, endstop not hit");
    assert(error.code == DENEB_ERROR_ENDSTOP);
    assert(strcmp(error.category, "motion") == 0);

    error = deneb_error_from_marlin_line("Error:Line Number is not Last Line Number+1");
    assert(error.code == DENEB_ERROR_SERIAL);
    assert(deneb_error_line_is_recoverable_serial(
        "Error:Line Number is not Last Line Number+1"));
    assert(deneb_error_line_is_recoverable_serial("Error:Bad checksum"));
    assert(deneb_error_line_is_recoverable_serial(
        "Error:ProtoError:Sequence number is unexpected (received, expected): 0,1"));
    assert(!deneb_error_line_is_recoverable_serial("Error:Printer halted"));

    error = deneb_error_from_marlin_line("Error:Unknown command: M9999");
    assert(error.code == DENEB_ERROR_COMMAND);
}

static void test_print_control_contract(void)
{
    assert(deneb_print_control_phase_name(DENEB_PRINT_PHASE_PREPARING) != NULL);
    assert(strcmp(deneb_print_control_phase_name(DENEB_PRINT_PHASE_PREPARING), DENEB_PRINT_PHASE_NAME_PRE_PRINT) == 0);
    assert(strcmp(deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_PREPARING), DENEB_PRINT_REQ_PREPARE) == 0);
    assert(strcmp(deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_PRINTING), DENEB_COMMAND_VERB_JOB) == 0);
    assert(strcmp(deneb_print_control_action_command(DENEB_PRINT_ACTION_ABORT), DENEB_COMMAND_VERB_ABORT) == 0);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_IDLE) == DENEB_PRINT_STATE_IDLE);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_PREPARING) == DENEB_PRINT_STATE_PREPARING);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_PRINTING) == DENEB_PRINT_STATE_PRINTING);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_PAUSED) == DENEB_PRINT_STATE_PAUSED);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_ABORTING) == DENEB_PRINT_STATE_ABORTING);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_COMPLETE) == DENEB_PRINT_STATE_COMPLETE);
    assert(deneb_print_control_state_for_phase(DENEB_PRINT_PHASE_ERROR) == DENEB_PRINT_STATE_ERROR);
    assert(deneb_print_control_phase_active(DENEB_PRINT_PHASE_PREPARING));
    assert(deneb_print_control_phase_stop_allowed(DENEB_PRINT_PHASE_PREPARING));
    assert(deneb_print_control_phase_stop_allowed(DENEB_PRINT_PHASE_PRINTING));
    assert(!deneb_print_control_phase_stop_allowed(DENEB_PRINT_PHASE_IDLE));
    assert(!deneb_print_control_phase_stop_allowed(DENEB_PRINT_PHASE_COMPLETE));
}

static void test_pause_resume_policy(void)
{
    deneb_status_t status;

    deneb_status_init(&status);
    assert(deneb_pause_resume_pause(&status) < 0);
    assert(deneb_pause_resume_resume(&status) < 0);

    status.state = DENEB_PRINT_STATE_PREPARING;
    snprintf(status.req, sizeof(status.req), "%s",
             deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_PREPARING));
    assert(deneb_pause_resume_pause(&status) == 1);
    assert(status.state == DENEB_PRINT_STATE_PAUSED);
    assert(strcmp(status.req, DENEB_PRINT_REQ_PAUSED) == 0);
    assert(deneb_pause_resume_pause(&status) == 0);
    assert(deneb_pause_resume_resume(&status) == 1);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(strcmp(status.req, DENEB_PRINT_REQ_PREPARE) == 0);

    status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(status.req, sizeof(status.req), "%s",
             deneb_print_control_req_for_phase(DENEB_PRINT_PHASE_PRINTING));
    assert(deneb_pause_resume_pause(&status) == 1);
    assert(status.state == DENEB_PRINT_STATE_PAUSED);
    assert(deneb_pause_resume_resume(&status) == 1);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(strcmp(status.req, DENEB_PRINT_REQ_PREPARE) == 0);

    status.state = DENEB_PRINT_STATE_COMPLETE;
    assert(deneb_pause_resume_pause(&status) < 0);
    status.state = DENEB_PRINT_STATE_ERROR;
    assert(deneb_pause_resume_pause(&status) < 0);
}

static void test_job_lifecycle_policy(void)
{
    deneb_status_t status;
    deneb_backend_status_state_t state;
    char payload[1536], retained[128] = "", expected[48];

    deneb_status_init(&status);
    deneb_job_lifecycle_start(&status, "/tmp/cube.gcode", "", "uuid-1",
                              "cloud-job-1", 60.0f, 205.0f);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(strcmp(status.req, DENEB_PRINT_REQ_PREPARE) == 0);
    assert(strcmp(status.file, "/tmp/cube.gcode") == 0);
    assert(strcmp(status.source, DENEB_PRINT_USB_JOB_SOURCE) == 0);
    assert(strcmp(status.uuid, "uuid-1") == 0);
    assert(strcmp(status.cloud_job_id, "cloud-job-1") == 0);
    assert(status.bed_t_set == 60.0f);
    assert(status.head_t_set == 205.0f);
    /* Each run carries its own ID, so a client can tell a reprint of the
     * same file from the run it saw before a connection gap. */
    uint64_t run = status.job_run;
    assert(run);
    snprintf(expected, sizeof(expected), "\"jobRun\":\"%" PRIu64 "\"", run);
    assert(deneb_status_serialize_payload(&status, payload, sizeof(payload)) > 0);
    assert(strstr(payload, expected));
    deneb_status_state_init(&state);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                           sizeof(retained), NULL, 42));
    assert(state.job_run == run);

    deneb_job_lifecycle_streaming(&status);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);
    assert(strcmp(status.req, DENEB_COMMAND_VERB_JOB) == 0);

    deneb_job_lifecycle_complete(&status);
    assert(status.state == DENEB_PRINT_STATE_COMPLETE);
    assert(strcmp(status.req, DENEB_PRINT_REQ_COMPLETE) == 0);
    assert(strcmp(status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(status.source[0] == '\0');
    assert(status.uuid[0] == '\0');
    assert(status.cloud_job_id[0] == '\0');
    assert(status.bed_t_set == 0.0f);
    assert(status.head_t_set == 0.0f);
    assert(!status.job_run);
    assert(deneb_status_serialize_payload(&status, payload, sizeof(payload)) > 0);
    assert(!strstr(payload, "jobRun"));
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                           sizeof(retained), NULL, 43));
    assert(!state.job_run);

    deneb_job_lifecycle_start(&status, "/tmp/cube.gcode", "WEB_API", "",
                              "", 0.0f, 0.0f);
    assert(status.job_run && status.job_run != run);
    status.time_total = 120;
    status.time_left = 90;
    deneb_job_lifecycle_abort(&status);
    assert(status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(status.req, DENEB_PRINT_REQ_IDLE) == 0);
    assert(strcmp(status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(status.time_total == 0);
    assert(status.time_left == 0);

    deneb_job_lifecycle_error(&status,
                              deneb_error_make(DENEB_ERROR_STORAGE,
                                               "read failed"));
    assert(status.state == DENEB_PRINT_STATE_ERROR);
    assert(status.fault);
    assert(status.error.code == DENEB_ERROR_STORAGE);
}

static int flow_has_retained_slot_text(const deneb_flow_control_t *flow)
{
    if (!flow)
        return 0;
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (flow->slots[i].occupied || flow->slots[i].command[0] != '\0')
            return 1;
    }
    return 0;
}

static const char *flow_command_by_send_order(const deneb_flow_control_t *flow,
                                              unsigned int send_order)
{
    if (!flow)
        return NULL;
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (flow->slots[i].occupied &&
            flow->slots[i].send_order == send_order)
            return flow->slots[i].command;
    }
    return NULL;
}

static void drive_service_job_prepare(deneb_print_service_t *svc)
{
    assert(svc != NULL);
    for (int guard = 0; svc->job_prepare_stage != 0 && guard < 128; guard++) {
        if (svc->heater_wait.active) {
            if (svc->heater_wait.wait_bed)
                svc->status.bed_t_cur = svc->heater_wait.bed_target;
            if (svc->heater_wait.wait_head)
                svc->status.head_t_cur = svc->heater_wait.head_target;
        }
        deneb_flow_clear_inflight(&svc->flow);
        assert(deneb_print_service_poll_job(svc) >= 0);
    }
    assert(svc->job_prepare_stage == 0);
    deneb_flow_clear_inflight(&svc->flow);
}

/* An upload name can have all 127 bytes. Its folder must not cut it. */
static void test_job_name(void)
{
    char folder[] = "/tmp/deneb-job-name-XXXXXX";
    char name[128], path[192], frame[512], reply[256], status[4096], retained[128] = "";
    deneb_print_service_t svc;
    deneb_backend_status_state_t shown = {0};

    assert(mkdtemp(folder));
    assert(snprintf(name, sizeof(name), "Macro Lens %0110d.gcode", 1) == 127);
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    write_build_volume_fixture(path, "G1 X1\n");
    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\",\"source\":\"Cura\"}", path);
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) == 0);
    assert(!strcmp(svc.status.file, name) && !strcmp(svc.job_stream.path, path));
    assert(deneb_status_serialize_payload(&svc.status, status, sizeof(status)) > 0);
    assert(!deneb_status_state_apply_json(&shown, NULL, status, retained,
                                          sizeof(retained), NULL, 1));
    assert(!strcmp(shown.filename, name));
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(!unlink(path) && !rmdir(folder));
}

static void test_job_control_policy(void)
{

    const char *path = "/tmp/deneb-printsvc-job-control-test.gcode";
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];
    uint8_t packet[DENEB_PRINTSVC_MAX_GCODE_LINE + 64];
    size_t written = 0;
    uint8_t seq = 0;
    int pipefd[2] = {-1, -1};
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fputs("G1 X1\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("JOB<{}", &cmd) == 0);
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "missing job file") != NULL);

    svc.abort_requested = 1;
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no active print to abort") != NULL);
    assert(!svc.abort_requested);
    assert(deneb_flow_inflight(&svc.flow) == 0);

    write_build_volume_fixture(
        path,
        ";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
        ";PRINT.MAX.X:223.1\n;PRINT.MAX.Y:180\n;PRINT.MAX.Z:100\n");
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "build volume") != NULL);
    assert(strstr(reply, "X max 223 mm, got 223.1 mm"));
    assert(!svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);

    write_build_volume_fixture(
        path,
        ";PRINT.MIN.X:0\n;PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n");
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "incomplete") != NULL);
    assert(!svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("M190 S60\nG280\nG1 X10\n", f);
    fclose(f);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "job accepted") != NULL);
    assert(svc.job_active);
    assert(svc.job_stream.line_number == 0);
    assert(svc.job_prepare_stage == 1);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("G1 X1\n", f);
    fclose(f);
    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\",\"source\":\"Cura\",\"uuid\":\"job-1\","
             "\"bedTset\":60,\"headTset\":200}",
             path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    svc.status.bed_t_cur = 29.0f;
    svc.status.head_t_cur = 31.7f;
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "job accepted") != NULL);
    assert(svc.job_active);
    assert(!svc.abort_requested);
    assert(svc.heater_wait.active);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(!svc.status.fault);
    assert(svc.status.bed_t_cur == 29.0f);
    assert(svc.status.head_t_cur == 31.7f);
    assert(strcmp(svc.status.file, strrchr(path, '/') + 1) == 0);
    assert(strcmp(svc.status.source, "Cura") == 0);
    assert(strcmp(svc.status.uuid, "job-1") == 0);

    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "job already active") != NULL);

    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "abort accepted") != NULL);
    assert(!svc.job_active);
    assert(!svc.abort_requested);
    assert(!svc.heater_wait.active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(!svc.status.fault);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);

    deneb_flow_init(&svc.flow);
    for (int i = 0; i < 7; i++) {
        assert(deneb_flow_prepare_packet(&svc.flow, "M105", packet,
                                         sizeof(packet), &written, &seq) == 0);
    }
    assert(deneb_flow_inflight(&svc.flow) == 7);
    assert(seq == 6);
    svc.status.fault = true;
    svc.status.error = deneb_error_make(DENEB_ERROR_MARLIN_FAULT, "latched fault");
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(deneb_flow_inflight(&svc.flow) == 7);
    assert(svc.status.fault);
    assert(svc.status.error.code == DENEB_ERROR_MARLIN_FAULT);
    /* A separately recovered controller starts a new service context. */
    deneb_print_service_init(&svc);
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);

    deneb_flow_init(&svc.flow);
    for (int i = 0; i < DENEB_FLOW_WINDOW; i++) {
        assert(deneb_flow_prepare_packet(&svc.flow, "M105", packet,
                                         sizeof(packet), &written, &seq) == 0);
    }
    assert(deneb_flow_inflight(&svc.flow) == DENEB_FLOW_WINDOW);
    assert(seq == DENEB_FLOW_WINDOW - 1);
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    svc.job_active = 1;
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(!flow_has_retained_slot_text(&svc.flow));
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(deneb_flow_prepare_packet(&svc.flow, "M105", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(seq == DENEB_FLOW_WINDOW);

    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "serial.gcode");
    assert(pipe(pipefd) == 0);
    svc.serial.fd = pipefd[1];
    svc.serial_ready = 1;
    deneb_flow_init(&svc.flow);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "abort accepted") != NULL);
    assert(svc.abort_cleanup_pending);
    assert(!svc.abort_requested);
    assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
    assert(strcmp(svc.status.file, "serial.gcode") == 0);
    assert(deneb_job_control_poll_abort_cleanup(&svc) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
    for (size_t i = 0;
         i < svc.abort_cleanup_policy.count + 2 && svc.abort_cleanup_pending;
         i++) {
        deneb_flow_clear_inflight(&svc.flow);
        if (deneb_job_control_poll_abort_cleanup(&svc) == 1)
            break;
    }
    assert(!svc.abort_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(!flow_has_retained_slot_text(&svc.flow));
    assert(svc.job_stream.line_number == 0);
    close(pipefd[0]);
    close(pipefd[1]);
    svc.serial.fd = -1;
    svc.serial_ready = 0;

    deneb_print_service_init(&svc);
    svc.serial_ready = 0;
    svc.finish_cleanup_pending = 1;
    svc.job_active = 1;
    deneb_motion_policy_finish(&svc.finish_cleanup_policy);
    svc.finish_cleanup_index = 0;
    svc.flow.controller_free_space_known = 1;
    svc.flow.controller_free_space = 0;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "finish.gcode");
    assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
    assert(svc.finish_cleanup_pending);
    assert(svc.finish_cleanup_index == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    svc.flow.controller_free_space = 4;
    assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
    assert(svc.finish_cleanup_index > 0);
    while (svc.finish_cleanup_pending == DENEB_FINISH_COOL ||
           svc.finish_cleanup_index < svc.finish_cleanup_policy.count) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
    }
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_job_control_poll_finish_cleanup(&svc) == 1);
    assert(!svc.finish_cleanup_pending);
    assert(!svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(!flow_has_retained_slot_text(&svc.flow));
    assert(svc.job_stream.line_number == 0);

    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "stale.gcode");
    deneb_flow_init(&svc.flow);
    svc.serial_ready = 1;
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "abort accepted") != NULL);
    assert(deneb_job_control_poll_abort_cleanup(&svc) < 0);
    assert(!svc.abort_requested);
    assert(!svc.heater_wait.active);
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(svc.status.error.code == DENEB_ERROR_SERIAL);

    remove(path);
}

static void test_job_streamer_policy(void)
{
    const char *path = "/tmp/deneb-printsvc-job-streamer-test.gcode";
    deneb_status_t status;
    deneb_flow_control_t flow;
    deneb_gcode_stream_t stream;
    deneb_heater_wait_t wait;
    deneb_serial_transport_t serial;
    deneb_job_streamer_t streamer;
    int job_active = 1;
    int job_prepare_stage = 1;
    size_t job_prepare_index = 0;
    size_t job_startup_index = 0;
    int abort_requested = 0;
    int finish_cleanup_pending = 0;
    deneb_motion_policy_t finish_cleanup_policy;
    size_t finish_cleanup_index = 0;
    int serial_ready = 0;
    time_t job_started_at = 0;
    int job_elapsed_seconds = 0;
    int job_progress_started = 0;
    int job_original_time_total = 0;
    unsigned int starvation = 0;
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fputs(";LAYER:0\n", f);
    fputs("G1 X1\n", f);
    fclose(f);

    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    memset(&serial, 0, sizeof(serial));
    serial.fd = -1;

    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "streamer-uuid", "", 60.0f, 200.0f);
    status.time_total = 100;
    status.time_left = 100;
    deneb_heater_wait_start(&wait, status.bed_t_set, status.head_t_set, 1.0f);
    assert(deneb_gcode_stream_open(&stream, path) == 0);

    streamer.status = &status;
    streamer.flow = &flow;
    streamer.stream = &stream;
    streamer.heater_wait = &wait;
    streamer.serial = &serial;
    streamer.serial_ready = &serial_ready;
    streamer.job_active = &job_active;
    streamer.job_started_at = &job_started_at;
    streamer.job_elapsed_seconds = &job_elapsed_seconds;
    streamer.job_progress_started = &job_progress_started;
    streamer.job_original_time_total = &job_original_time_total;
    streamer.job_prepare_stage = &job_prepare_stage;
    streamer.job_prepare_index = &job_prepare_index;
    streamer.job_startup_index = &job_startup_index;
    streamer.abort_requested = &abort_requested;
    streamer.finish_cleanup_pending = &finish_cleanup_pending;
    streamer.finish_cleanup_policy = &finish_cleanup_policy;
    streamer.finish_cleanup_index = &finish_cleanup_index;
    streamer.planner_starvation_count = &starvation;

    assert(deneb_job_streamer_poll(NULL) < 0);
    job_active = 0;
    abort_requested = 1;
    wait.active = 1;
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(!abort_requested);
    assert(!wait.active);

    job_active = 1;
    job_prepare_stage = 1;
    job_prepare_index = 0;
    job_startup_index = 0;
    abort_requested = 0;
    deneb_heater_wait_start(&wait, status.bed_t_set, status.head_t_set, 1.0f);
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(stream.line_number == 0);
    assert(status.time_left == 100);
    assert(job_started_at == 0);
    assert(deneb_flow_inflight(&flow) == 1);

    for (int reset_home_and_park = 0; reset_home_and_park < 3; ++reset_home_and_park) {
        deneb_flow_clear_inflight(&flow);
        assert(deneb_job_streamer_poll(&streamer) == 1);
    }
    deneb_flow_clear_inflight(&flow);
    assert(deneb_job_streamer_poll(&streamer) == 0);
    status.bed_t_cur = 60.0f;
    status.head_t_cur = 200.0f;
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(deneb_flow_inflight(&flow) == 1);
    for (int guard = 0; job_prepare_stage != 0 && guard < 32; guard++) {
        deneb_flow_clear_inflight(&flow);
        assert(deneb_job_streamer_poll(&streamer) >= 0);
    }
    assert(job_prepare_stage == 0);
    deneb_flow_clear_inflight(&flow);
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);
    assert(stream.line_number == 2);
    assert(status.time_left == 100);
    assert(job_started_at > 0);
    assert(job_progress_started);
    assert(starvation == 1);
    assert(deneb_flow_inflight(&flow) == 1);

    status.state = DENEB_PRINT_STATE_PAUSED;
    job_started_at = time(NULL) - 10;
    job_elapsed_seconds = 0;
    status.time_left = 100;
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(job_started_at == 0);
    assert(job_elapsed_seconds >= 10);
    assert(status.time_left <= 90);
    assert(status.time_left > 0);
    status.state = DENEB_PRINT_STATE_PRINTING;
    job_started_at = time(NULL);
    job_progress_started = 1;
    deneb_flow_clear_inflight(&flow);

    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(job_active);
    assert(finish_cleanup_pending);
    assert(finish_cleanup_policy.count > 0);
    assert(finish_cleanup_index == 0);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);

    deneb_status_init(&status);
    deneb_flow_init(&flow);
    flow.controller_free_space_known = 1;
    flow.controller_free_space = 0;
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-backpressure", "", 0.0f, 0.0f);
    job_active = 1;
    job_prepare_stage = 0;
    job_prepare_index = 0;
    job_startup_index = 0;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    serial_ready = 0;
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(job_active);
    assert(!finish_cleanup_pending);
    assert(status.state != DENEB_PRINT_STATE_ERROR);
    assert(stream.line_number == 0);
    assert(deneb_flow_inflight(&flow) == 0);

    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-send-fault", "", 0.0f, 0.0f);
    job_active = 1;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    wait.active = 1;
    serial_ready = 1;
    assert(deneb_job_streamer_poll(&streamer) == -1);
    assert(!job_active);
    assert(!finish_cleanup_pending);
    assert(!wait.active);
    assert(status.state == DENEB_PRINT_STATE_ERROR);
    assert(status.error.code == DENEB_ERROR_SERIAL);
    assert(strstr(status.error.detail,
                  "job stream send failed: serial_write") != NULL);

    deneb_flow_init(&flow);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-abort", "", 0.0f, 0.0f);
    status.time_total = 120;
    status.time_left = 90;
    job_active = 1;
    abort_requested = 1;
    finish_cleanup_pending = 0;
    wait.active = 1;
    assert(deneb_job_streamer_poll(&streamer) == -2);
    assert(!job_active);
    assert(!abort_requested);
    assert(!finish_cleanup_pending);
    assert(!wait.active);
    assert(status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(status.time_total == 0);
    assert(status.time_left == 0);

    /* A USB job read from a removed drive fails on its open descriptor.
     * That sends nothing further and asks for the normal Stop. */
    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    int unreadable = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(unreadable >= 0 && dup2(unreadable, stream.fd) == stream.fd && !close(unreadable));
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-unplugged", "", 0.0f, 0.0f);
    job_active = 1;
    job_prepare_stage = 0;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    wait.active = 1;
    serial_ready = 1;
    unsigned int sent_before_unplug = flow.sent_count;
    assert(deneb_job_streamer_poll(&streamer) == -1);
    assert(abort_requested && job_active && !finish_cleanup_pending);
    assert(flow.sent_count == sent_before_unplug);
    assert(!status.fault && status.state != DENEB_PRINT_STATE_ERROR);
    assert(status.error.code == DENEB_ERROR_JOB_UNREADABLE);
    assert(!strcmp(status.error.detail, "job stream read failed"));
    assert(deneb_job_streamer_poll(&streamer) == -2);
    assert(!job_active && stream.fd < 0 && !wait.active);

    f = fopen(path, "wb");
    assert(f != NULL);
    fclose(f);
    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "finish-fault", "", 0.0f, 0.0f);
    job_active = 1;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    wait.active = 1;
    serial_ready = 1;
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(job_active);
    assert(finish_cleanup_pending);
    assert(finish_cleanup_policy.count > 0);
    assert(finish_cleanup_index == 0);
    assert(!wait.active);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("M190 S55\n", f);
    fputs(";LAYER:0\n", f);
    fputs("G1 X2\n", f);
    fclose(f);
    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-wait", "", 0.0f, 0.0f);
    status.bed_t_cur = 25.0f;
    status.time_total = 100;
    status.time_left = 100;
    job_original_time_total = 100;
    job_active = 1;
    job_started_at = 0;
    job_elapsed_seconds = 0;
    job_progress_started = 0;
    job_prepare_stage = 0;
    job_prepare_index = 0;
    job_startup_index = 0;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    serial_ready = 0;
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(wait.active);
    assert(wait.wait_bed);
    assert(!wait.wait_head);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(status.bed_t_set == 55.0f);
    assert(stream.line_number == 1);
    assert(deneb_flow_inflight(&flow) == 1);
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(stream.line_number == 1);
    assert(status.time_left == 100);
    assert(job_started_at == 0);
    status.bed_t_cur = 55.0f;
    assert(deneb_job_streamer_poll(&streamer) == 0);
    assert(!wait.active);
    assert(stream.line_number == 1);
    deneb_flow_clear_inflight(&flow);
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);
    assert(stream.line_number == 3);
    assert(status.time_left == 100);
    assert(job_started_at > 0);

    deneb_gcode_stream_close(&stream);
    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";LAYER:0\n", f);
    fputs("G1 X3\n", f);
    fputs(";TIME_ELAPSED:25.0\n", f);
    fputs("G1 X4\n", f);
    fclose(f);
    deneb_status_init(&status);
    deneb_flow_init(&flow);
    deneb_heater_wait_init(&wait);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    deneb_job_lifecycle_start(&status, path, DENEB_PRINT_USB_JOB_SOURCE,
                              "stream-time-estimator", "", 0.0f, 0.0f);
    status.time_total = 100;
    status.time_left = 100;
    job_active = 1;
    job_started_at = 0;
    job_elapsed_seconds = 0;
    job_progress_started = 0;
    job_original_time_total = 100;
    job_prepare_stage = 0;
    job_prepare_index = 0;
    job_startup_index = 0;
    abort_requested = 0;
    finish_cleanup_pending = 0;
    serial_ready = 0;
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(stream.line_number == 2);
    assert(status.time_total == 100);
    assert(status.time_left == 100);
    assert(job_progress_started);
    deneb_flow_clear_inflight(&flow);
    job_started_at = time(NULL) - 10;
    job_elapsed_seconds = 0;
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(stream.line_number == 4);
    deneb_flow_clear_inflight(&flow);
    assert(deneb_job_streamer_poll(&streamer) == 1);
    assert(stream.line_number == 4);
    assert(status.time_total <= 86);
    assert(status.time_total >= 84);
    assert(status.time_left <= 76);
    assert(status.time_left >= 74);

    remove(path);
}

static void test_gcode_stream_rewrite_policy(void)
{
    const char *path = "/tmp/deneb-printsvc-gcode-rewrite-test.gcode";
    deneb_gcode_stream_t stream;
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int wait_bed = 0;
    int wait_nozzle = 0;
    float target = 0.0f;
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fputs(";LAYER:0\n;TIME_ELAPSED:12.5\nM117 printing\nM190 S55\n", f);
    fputs("M109 S205\n", f);
    fputs("G280 S1\n", f);
    fclose(f);

    assert(deneb_gcode_stream_open(&stream, path) == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
    assert(strcmp(line, "M140 S55") == 0);
    assert(deneb_gcode_stream_last_wait(&stream, &wait_bed, &wait_nozzle,
                                        &target) == 1);
    assert(wait_bed && !wait_nozzle && target == 55.0f);
    assert(stream.last_layer_zero);
    assert(stream.last_time_elapsed_valid && stream.last_time_elapsed == 12.5f);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
    assert(strcmp(line, "M104 S205") == 0);
    assert(deneb_gcode_stream_last_wait(&stream, &wait_bed, &wait_nozzle,
                                        &target) == 1);
    assert(!wait_bed);
    assert(wait_nozzle);
    assert(target == 205.0f);
    assert(!stream.last_layer_zero && !stream.last_time_elapsed_valid);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
    assert(strcmp(line, "G92 E-16.5") == 0);
    assert(deneb_gcode_stream_last_wait(&stream, &wait_bed, &wait_nozzle,
                                        &target) == 0);
    assert(!wait_bed);
    assert(!wait_nozzle);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 0);
    deneb_gcode_stream_close(&stream);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("G280\n \tG1 X2 ; comment\nG1 X", f);
    for (size_t i = 0; i < DENEB_PRINTSVC_MAX_GCODE_LINE; i++)
        fputc('2', f);
    fputs("\nG280\n", f);
    fclose(f);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    static const char *const prime[] = {
        "G0 Z2 F9000", "G92 E0",
        "G1 E7.65 F75", "G1 E8.5 Z6 F150", "G0 Z6.1 F1.2", "G92 E0",
        "G1 E-6.5 F600", "G0 Z6.2 F2.4", "G91", "G0 Y10 F1200",
        "G90", "G0 Z2 F1200", "G0 F9000"
    };
    for (size_t i = 0; i < sizeof(prime) / sizeof(prime[0]); i++) {
        assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
        assert(strcmp(line, prime[i]) == 0);
        assert(stream.line_number == 1);
    }
    assert(stream.pending.count == 0);
    assert(stream.pending_index == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
    assert(strcmp(line, "G1 X2") == 0);
    assert(stream.line_number == 2);
    char long_line[DENEB_PRINTSVC_MAX_GCODE_LINE + 16];
    assert(deneb_gcode_stream_next(&stream, long_line, sizeof(long_line)) < 0);
    assert(stream.line_number == 3);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1);
    assert(strcmp(line, prime[0]) == 0);
    /* A short output must leave the next rewrite intact for an exact fit. */
    char next[sizeof("G92 E0")] = "intact";
    assert(deneb_gcode_stream_next(&stream, next, sizeof(next) - 1) < 0);
    assert(strcmp(next, "intact") == 0 && stream.pending_index == 1);
    assert(deneb_gcode_stream_next(&stream, next, sizeof(next)) == 1);
    assert(strcmp(next, prime[1]) == 0);

    /* Even a larger output must not let a command span two slots. */
    memset(stream.pending.commands[2], 'X', sizeof(stream.pending.commands[2]));
    memcpy(long_line, "intact", sizeof("intact"));
    assert(deneb_gcode_stream_next(&stream, long_line, sizeof(long_line)) < 0);
    assert(strcmp(long_line, "intact") == 0 && stream.pending_index == 2);
    deneb_gcode_stream_close(&stream);
    assert(stream.fd == -1);
    assert(stream.path[0] == '\0');
    assert(stream.line_number == 4);
    assert(stream.pending.count == 0);
    assert(stream.pending_index == 0);
    assert(stream.read_len == 0);
    assert(stream.read_pos == 0);
    assert(stream.read_buf[0] == '\0');

    static const char *const invalid[] = {
        "G10", "g11 F100", "N7G10*4", "n42 G0011", "G1 X2\rY7",
        "G1 0", "G1 1", "g01\t0", "N7G1 1*4", "n42 G0 10", "G 11", "G+010",
        "G65546", "N 7G10", "N7 1G11",
        "M302 S0", "N4m0302s0*7", "M3 02 S0", "M+302", "M65838",
        "M92 X40", "n3m0092Y40*4", "M92Z800", "M92 E180", "M920e-1 X40",
        "M290 P10", "n2m0401*4", "M405", "M406", "m407S0", "T0M401",
        "M29E1", "M4010E-1", "M4011e-1", "M04010E-1", "M4070E-1 S0", "M3020E-1",
        "G1 X1 G10", "G1X1g011", "G1X1m302s0", "T0 M302", "M109 S205 G11",
        "G1 X1 G1 0", "G1 X1 M105", "N7M117 G10", "G1 X1 (M302 S0)",
        "M3(comment)02 S0", "(note) G11"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        f = fopen(path, "wb");
        assert(f && fputs(invalid[i], f) >= 0 && fclose(f) == 0);
        assert(deneb_gcode_stream_open(&stream, path) == 0);
        assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) < 0);
        deneb_gcode_stream_close(&stream);
    }
    f = fopen(path, "wb");
    assert(f && fputs("N7G1X1*102\nN8G90*56\ng001\tX0\nG100\nM29 E1\nM201E500\nG1 X123456789", f) >= 0);
    assert(fclose(f) == 0);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "N7G1X1*102"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "N8G90*56"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "g001\tX0"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "G100"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "M29 E1"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "M201E500"));
    assert(deneb_gcode_stream_next(&stream, line, 10) < 0);
    deneb_gcode_stream_close(&stream);
    f = fopen(path, "wb");
    assert(f);
    fputs(";G10\r\nM117 50% (G10) M302\nM106S128 ; M302\nG1 X3 ; M302 G11 ", f);
    for (int i = 0; i < 1000; ++i) fputc('x', f);
    fputs("\r\nG1 X4", f);
    assert(fclose(f) == 0);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "M106S128"));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "G1 X3"));
    memset(line, 'z', sizeof(line));
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) == 1 && !strcmp(line, "G1 X4"));
    deneb_gcode_stream_close(&stream);
    f = fopen(path, "wb");
    assert(f && fwrite("G1\0 X", 1, 5, f) == 5 && fclose(f) == 0);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) < 0);
    deneb_gcode_stream_close(&stream);
    assert(deneb_gcode_stream_open(&stream, path) == 0);
    assert(close(stream.fd) == 0);
    assert(deneb_gcode_stream_next(&stream, line, sizeof(line)) < 0);
    stream.fd = -1;
    remove(path);
}

static void test_runtime_diagnostics_policy(void)
{
    deneb_status_t status;
    deneb_flow_control_t flow;
    uint8_t packet[DENEB_PRINTSVC_MAX_GCODE_LINE + 64];
    size_t written = 0;
    uint8_t seq = 0;
    uint8_t resend = 0;

    deneb_status_init(&status);
    deneb_flow_init(&flow);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    assert(deneb_flow_handle_response(&flow, "Resend: 0", &resend) == 2);
    assert(deneb_flow_handle_response(&flow, "Error:Bad checksum", &resend) == -1);

    deneb_runtime_diagnostics_refresh(&status, &flow, 1, 42, 3);
    assert(status.flow_inflight == 1);
    assert(status.flow_sent == 1);
    assert(status.flow_ack == 0);
    assert(status.flow_resend == 1);
    assert(status.flow_reject == 2);
    assert(status.job_queue_depth == 1);
    assert(status.job_line_number == 42);
    assert(status.planner_starvation_count == 3);

    deneb_runtime_diagnostics_refresh(&status, &flow, 0, 42, 4);
    assert(status.job_queue_depth == 0);
    assert(status.job_line_number == 0);
    assert(status.planner_starvation_count == 4);
}

static void format_sync_packet(char code, uint8_t sequence, uint8_t free_space,
                               char out[8])
{
    uint8_t crc;

    snprintf(out, 8, "%c%02X%02X00", code, sequence, free_space);
    crc = deneb_crc8((const uint8_t *)out, 5);
    snprintf(out + 5, 3, "%02X", crc);
}

/* What the controller sends for a packet with a number it does not expect. */
static int format_refusal(unsigned received, unsigned expected, char *out, size_t size)
{
    char reject[8];
    format_sync_packet('r', (uint8_t)expected, 5, reject);
    int length = snprintf(out, size, "\nProtoError:Sequence number is unexpected "
                          "(received, expected): %u,%u\n%s\n", received, expected, reject);
    assert(length > 0 && (size_t)length < size);
    return length;
}

static void test_motion_sender_policy(void)
{
    deneb_flow_control_t flow;
    deneb_serial_transport_t serial;
    deneb_motion_policy_t policy;
    uint8_t buf[256];
    int pipefd[2] = {-1, -1};
    ssize_t n;

    deneb_flow_init(&flow);
    memset(&serial, 0, sizeof(serial));
    serial.fd = -1;

    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, NULL) < 0);
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "") < 0);
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M105") == 0);
    assert(deneb_flow_inflight(&flow) == 1);
    assert(flow.sent_count == 1);
    assert(deneb_motion_sender_resend_sequence(
               &flow, &serial, 0, DENEB_FLOW_INITIAL_SEQUENCE) == 0);
    assert(deneb_motion_sender_resend_sequence(&flow, &serial, 0, 7) ==
           DENEB_MOTION_SEND_FLOW_FULL);
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 1, "M104 S0") ==
           DENEB_MOTION_SEND_SERIAL);
    assert(deneb_motion_send_error_code(DENEB_MOTION_SEND_SERIAL) ==
           DENEB_ERROR_SERIAL);
    assert(deneb_motion_send_error_code(DENEB_MOTION_SEND_FLOW_FULL) ==
           DENEB_ERROR_COMMAND);

    deneb_flow_init(&flow);
    deneb_motion_policy_abort(&policy, false);
    assert(deneb_motion_sender_apply_policy(&flow, &serial, 0, &policy) == 0);
    assert(flow.sent_count == policy.count);
    assert(deneb_flow_inflight(&flow) == policy.count);
    assert(deneb_motion_sender_apply_policy(&flow, &serial, 0, NULL) ==
           DENEB_MOTION_SEND_INVALID);

    deneb_flow_init(&flow);
    assert(deneb_motion_sender_apply_policy(&flow, &serial, 1, &policy) ==
           DENEB_MOTION_SEND_SERIAL);

    deneb_flow_init(&flow);
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++)
        assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M105") ==
               0);
    assert(deneb_motion_sender_apply_policy(&flow, &serial, 0, &policy) ==
           DENEB_MOTION_SEND_FLOW_FULL);

    deneb_flow_init(&flow);
    assert(pipe(pipefd) == 0);
    serial.fd = pipefd[1];
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M105") == 0);
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M114") == 0);
    assert(deneb_motion_sender_resend_pending(&flow, &serial, 1) == 0);
    n = read(pipefd[0], buf, sizeof(buf));
    assert(n > 16);
    assert(buf[0] == 0xff && buf[1] == 0xff);
    close(pipefd[0]);
    close(pipefd[1]);
    serial.fd = -1;
}

typedef struct {
    int abort_after_sends;
    int fail_wait;
    int fail_send;
    int fail_send_rc;
    int fail_poll;
    int fail_poll_rc;
    int fail_heater_wait;
    int sends;
    int polls;
    int heater_waits;
    int last_wait_bed;
    int last_wait_nozzle;
    float last_wait_target;
    char sent[4][DENEB_PRINTSVC_MAX_GCODE_LINE];
} macro_runner_fake_t;

static int macro_runner_fake_abort(void *ctx)
{
    macro_runner_fake_t *fake = (macro_runner_fake_t *)ctx;
    return fake->abort_after_sends >= 0 &&
           fake->sends >= fake->abort_after_sends;
}

static int macro_runner_fake_wait(void *ctx, long long timeout_ms)
{
    macro_runner_fake_t *fake = (macro_runner_fake_t *)ctx;
    assert(timeout_ms == DENEB_MACRO_RUNNER_WINDOW_TIMEOUT_MS);
    return fake->fail_wait ? -1 : 0;
}

static int macro_runner_fake_send(void *ctx, const char *line)
{
    macro_runner_fake_t *fake = (macro_runner_fake_t *)ctx;
    if (fake->fail_send)
        return fake->fail_send_rc ? fake->fail_send_rc : -1;
    if (fake->sends < 4)
        snprintf(fake->sent[fake->sends], sizeof(fake->sent[fake->sends]),
                 "%s", line);
    fake->sends++;
    return 0;
}

static int macro_runner_fake_poll(void *ctx)
{
    macro_runner_fake_t *fake = (macro_runner_fake_t *)ctx;
    fake->polls++;
    if (fake->fail_poll)
        return fake->fail_poll_rc ? fake->fail_poll_rc : -1;
    return 0;
}

static int macro_runner_fake_heater_wait(void *ctx, int wait_bed,
                                         int wait_nozzle, float target,
                                         long long timeout_ms)
{
    macro_runner_fake_t *fake = (macro_runner_fake_t *)ctx;
    assert(timeout_ms == DENEB_MACRO_RUNNER_HEATER_TIMEOUT_MS);
    fake->heater_waits++;
    fake->last_wait_bed = wait_bed;
    fake->last_wait_nozzle = wait_nozzle;
    fake->last_wait_target = target;
    return fake->fail_heater_wait ? -1 : 0;
}


static void test_native_reply_acceptance(void)
{
    char reply[256];
    assert(deneb_command_reply_ok(reply, sizeof(reply), "accepted") == 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == 0);
    assert(deneb_command_reply_result(reply, strlen(reply) - 1) == DENEB_COMMAND_UNCONFIRMED);
    assert(deneb_command_reply_error(reply, sizeof(reply), "job already active") == 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == -1);
    assert(deneb_command_reply_result(reply, strlen(reply) - 1) == DENEB_COMMAND_UNCONFIRMED);
    const char *valid = " { \"message\": \"escaped \\\"ok\\\"\", \"status\": \"ok\" }\n";
    assert(deneb_command_reply_result(valid, strlen(valid)) == 0);
    const char *bad[] = {
        "", "ok", "{}", "{\"status\":ok}", "{\"status\" \"ok\"}",
        "{\"message\":\"ok\"}", "{\"status\":\"ok\",}",
        "{\"status\":\"ok\"}garbage", "{\"status\":\"ok\",\"status\":\"error\"}",
        "{\"nested\":{\"status\":\"ok\"}}", "{\"status\":\"ok\",\"message\":\"bad\\q\"}"
    };
    assert(deneb_command_reply_result(NULL, 0) == DENEB_COMMAND_UNCONFIRMED);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        assert(deneb_command_reply_result(bad[i], strlen(bad[i])) == DENEB_COMMAND_UNCONFIRMED);
}

static void test_motion_observer_policy(void)
{
    deneb_status_t status;
    deneb_heater_wait_t wait;
    deneb_flow_control_t flow;
    uint8_t packet[DENEB_PRINTSVC_MAX_GCODE_LINE + 64];
    size_t written = 0;
    uint8_t seq = 0;
    uint8_t resend = 0;

    deneb_status_init(&status);
    deneb_heater_wait_init(&wait);
    deneb_flow_init(&flow);
    deneb_heater_wait_start(&wait, 60.0f, 200.0f, 1.0f);

    assert(deneb_motion_observer_handle_line(NULL, &wait, &flow, "ok",
                                             &resend) < 0);
    assert(deneb_motion_observer_handle_line(&status, &wait, &flow,
                                             "ok T:150.0 /200.0 B:55.0 /60.0",
                                             &resend) == 1);
    assert(wait.active);
    assert(status.head_t_cur == 150.0f);
    assert(status.head_t_set == 200.0f);
    assert(status.bed_t_cur == 55.0f);
    assert(status.bed_t_set == 60.0f);

    assert(deneb_motion_observer_handle_line(&status, &wait, &flow,
                                             "ok T:200.0 /200.0 B:60.0 /60.0",
                                             &resend) == 1);
    assert(!wait.active);

    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    assert(deneb_motion_observer_handle_line(&status, &wait, &flow,
                                             "Resend: 0", &resend) == 2);
    assert(resend == 0);
    assert(strcmp(status.flow_last_response, "Resend: 0") == 0);

    /* Only the request to resend counts. What comes before it has no checksum. */
    static const char *const reasons[] = {
        "Error:ProtoError:Sequence number is unexpected (received, expected): 0,7",
        "ProtoError:Payload size is too big for packet with sequence number: 0",
        "ProtoError:Payload byte not in acceptable (ASCII) range at position #3",
        "ProtoError:Checksum mismatch for packet with sequence number: 0",
        "ProtoError:Received packet could not be handled (buffer full), "
        "packet with sequence number: 0",
    };
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); ++i) {
        assert(deneb_motion_observer_handle_line(&status, &wait, &flow, reasons[i], &resend) == 0);
        assert(!status.fault && deneb_flow_inflight(&flow) == 1);
    }
    char refused[8];
    format_sync_packet('r', 7, 5, refused);
    assert(deneb_motion_observer_handle_line(&status, &wait, &flow, refused, &resend) == 3);
    assert(strcmp(status.flow_last_response, refused) == 0);

    /* A subordinate heat wait must never hide a controller fault. */
    deneb_heater_wait_start_head(&wait, 200.0f, 1.0f);
    status.head_t_cur = 20.0f;
    deneb_motion_observer_handle_line(&status, &wait, &flow,
                                     "Error:Thermal runaway", &resend);
    assert(status.fault);
    assert(status.state == DENEB_PRINT_STATE_ERROR);
    deneb_heater_wait_apply_status(&wait, &status);
    assert(status.state == DENEB_PRINT_STATE_ERROR);
}

static void test_serial_transport_buffers_partial_lines(void)
{
    deneb_serial_transport_t serial;
    int pipefd[2];
    char line[DENEB_PRINTSVC_SERIAL_LINE];
    static const char tail[] = "A6\r\n\nT:20\ntrailing";

    memset(&serial, 0, sizeof(serial));
    serial.fd = -1;
    assert(pipe(pipefd) == 0);
    assert(fcntl(pipefd[0], F_SETFL, O_NONBLOCK) == 0);
    assert(write(pipefd[1], "o00", 3) == 3);
    serial.fd = pipefd[0];
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    assert(write(pipefd[1], "05", 2) == 2);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    assert(write(pipefd[1], tail, sizeof(tail) - 1) == sizeof(tail) - 1);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 7);
    assert(strcmp(line, "o0005A6") == 0);
    int queued = -1;
    assert(ioctl(pipefd[0], FIONREAD, &queued) == 0);
    assert(queued == 0);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    assert(line[0] == '\0');
    assert(deneb_serial_read_line(&serial, line, 3) == 2);
    assert(strcmp(line, "T:") == 0);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    const char replies[] = "!\n MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"today\"\0junk\nok\n";
    assert(write(pipefd[1], replies, sizeof(replies) - 1) == sizeof(replies) - 1);
    close(pipefd[1]);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 9);
    assert(strcmp(line, "trailing!") == 0);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) < 0 && !line[0]);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 2 && !strcmp(line, "ok"));
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    assert(line[0] == '\0');
    deneb_serial_close(&serial);
}

static void test_serial_transport_preserves_replies_after_long_line(void)
{
    deneb_serial_transport_t serial = { .fd = -1 };
    int pipefd[2];
    char line[DENEB_PRINTSVC_SERIAL_LINE];
    static const char suffix[] = "tail\nok\n";
    char input[2 * DENEB_PRINTSVC_SERIAL_LINE + sizeof(suffix)];

    memset(input, 'a', sizeof(input));
    input[DENEB_PRINTSVC_SERIAL_LINE - 1] = '\n';
    input[DENEB_PRINTSVC_SERIAL_LINE] = '\r';
    memcpy(input + 2 * DENEB_PRINTSVC_SERIAL_LINE + 1,
           suffix, sizeof(suffix) - 1);

    assert(pipe(pipefd) == 0);
    assert(write(pipefd[1], input, sizeof(input)) == sizeof(input));
    close(pipefd[1]);
    serial.fd = pipefd[0];
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == sizeof(line) - 1);
    assert(memcmp(line, input, sizeof(line) - 1) == 0);
    assert(line[sizeof(line) - 1] == '\0');
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == -1);
    assert(line[0] == '\0');
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 4);
    assert(strcmp(line, "tail") == 0);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 2);
    assert(strcmp(line, "ok") == 0);
    assert(deneb_serial_read_line(&serial, line, sizeof(line)) == 0);
    deneb_serial_close(&serial);
}

static void test_serial_transport_retries_nonblocking_writes(void)
{
    deneb_serial_transport_t serial;
    int pipefd[2];
    uint8_t fill[4096];
    uint8_t payload[512];
    pid_t child;

    memset(&serial, 0, sizeof(serial));
    serial.fd = -1;
    memset(fill, 0x5a, sizeof(fill));
    memset(payload, 0xa5, sizeof(payload));

    assert(pipe(pipefd) == 0);
    assert(fcntl(pipefd[1], F_SETFL, O_NONBLOCK) == 0);
    while (write(pipefd[1], fill, sizeof(fill)) > 0) {
    }

    child = fork();
    assert(child >= 0);
    if (child == 0) {
        uint8_t drain[8192];
        close(pipefd[1]);
        assert(fcntl(pipefd[0], F_SETFL, O_NONBLOCK) == 0);
        usleep(50000);
        while (read(pipefd[0], drain, sizeof(drain)) > 0) {
        }
        close(pipefd[0]);
        _exit(0);
    }

    serial.fd = pipefd[1];
    assert(deneb_serial_write_all(&serial, payload, sizeof(payload)) == 0);
    close(pipefd[0]);
    close(pipefd[1]);
    serial.fd = -1;
    assert(waitpid(child, NULL, 0) == child);
}

static void test_motion_runtime_policy(void)
{
    deneb_status_t status;
    deneb_heater_wait_t wait;
    deneb_flow_control_t flow;
    deneb_serial_transport_t serial;
    deneb_motion_runtime_t runtime;
    int pipefd[2];
    int serial_ready = 0;

    deneb_status_init(&status);
    deneb_heater_wait_init(&wait);
    deneb_flow_init(&flow);
    memset(&serial, 0, sizeof(serial));
    serial.fd = -1;

    runtime.status = &status;
    runtime.heater_wait = &wait;
    runtime.flow = &flow;
    runtime.serial = &serial;
    runtime.serial_ready = &serial_ready;
    runtime.hold_position = 0;
    runtime.resume_probe = NULL;

    assert(deneb_motion_runtime_poll(NULL) < 0);
    assert(deneb_motion_runtime_poll(&runtime) == 0);
    serial_ready = 1;
    deneb_motion_runtime_close(&runtime);
    assert(serial_ready == 0);

    deneb_status_init(&status);
    status.state = DENEB_PRINT_STATE_PRINTING;
    deneb_flow_init(&flow);
    assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M105") == 0);
    assert(pipe(pipefd) == 0);
    assert(write(pipefd[1], "Resend: 0\n", 10) == 10);
    close(pipefd[1]);
    serial.fd = pipefd[0]; /* which cannot be written to */
    serial_ready = 1;
    test_monotonic_ms = 1000;
    assert(deneb_motion_runtime_poll(&runtime) == 1);
    assert(status.state == DENEB_PRINT_STATE_PRINTING);
    test_monotonic_ms += 30;
    assert(deneb_motion_runtime_poll(&runtime) < 0);
    test_monotonic_ms = -1;
    assert(status.state == DENEB_PRINT_STATE_ERROR);
    assert(status.error.code == DENEB_ERROR_SERIAL);
    close(pipefd[0]);
    serial.fd = -1;
    serial_ready = 0;

    deneb_status_init(&status);
    deneb_flow_init(&flow);
    assert(pipe(pipefd) == 0);
    assert(write(pipefd[1], "Resend: 7\n", 10) == 10);
    close(pipefd[1]);
    serial.fd = pipefd[0];
    serial_ready = 1;
    assert(deneb_motion_runtime_poll(&runtime) == 1);
    assert(status.state == DENEB_PRINT_STATE_IDLE);
    assert(!status.fault);
    close(pipefd[0]);
    serial.fd = -1;
    serial_ready = 0;

    /* No waiting packet has the number that the controller expects. Without any
     * work the service just goes on from there, but no job may skip a command. */
    static const deneb_print_state_t states[] = {
        DENEB_PRINT_STATE_COMPLETE, DENEB_PRINT_STATE_IDLE,
        DENEB_PRINT_STATE_PRINTING, DENEB_PRINT_STATE_ABORTING,
    };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        char refusal[128];
        int length = format_refusal(0, 7, refusal, sizeof(refusal));
        deneb_status_init(&status);
        status.state = states[i];
        if (i == 0)
            snprintf(status.req, sizeof(status.req), "%s", DENEB_PRINT_REQ_COMPLETE);
        deneb_flow_init(&flow);
        assert(deneb_motion_sender_send_gcode(&flow, &serial, 0, "M105") == 0);
        assert(deneb_flow_inflight(&flow) == 1);
        assert(pipe(pipefd) == 0);
        assert(write(pipefd[1], refusal, (size_t)length) == length);
        close(pipefd[1]);
        serial.fd = pipefd[0];
        serial_ready = 1;
        runtime.position_lost = 0;
        assert((deneb_motion_runtime_poll(&runtime) < 0) == (i >= 2));
        assert(status.state == (i < 2 ? states[i] : DENEB_PRINT_STATE_ERROR));
        assert(status.error.code == (i < 2 ? DENEB_ERROR_NONE : DENEB_ERROR_SERIAL));
        assert(runtime.position_lost && flow.next_sequence == 7);
        assert(deneb_flow_inflight(&flow) == 0);
        close(pipefd[0]);
        serial.fd = -1;
        serial_ready = 0;
    }
}

static void test_service_desync_ends_active_job(void)
{
    char refusal[128];
    const char *job_path = "/tmp/deneb-printsvc-desync-abort-test.gcode";
    deneb_print_service_t svc;
    FILE *serial_file;
    int serial_fd;

    deneb_print_service_init(&svc);
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "%s", job_path);
    svc.job_active = 1;
    svc.serial_ready = 1;
    assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 0,
                                          "G1 X1") == 0);
    assert(deneb_flow_inflight(&svc.flow) == 1);

    serial_file = tmpfile();
    assert(serial_file != NULL);
    format_refusal(0, 7, refusal, sizeof(refusal));
    assert(fputs(refusal, serial_file) >= 0);
    assert(fflush(serial_file) == 0);
    assert(lseek(fileno(serial_file), 0, SEEK_SET) == 0);
    serial_fd = dup(fileno(serial_file));
    assert(serial_fd >= 0);
    svc.serial.fd = serial_fd;

    /* G1 X1 is neither waiting under that number nor may it be left out. */
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(!svc.job_active && !svc.abort_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(!strcmp(svc.status.error.detail, "flow control sequence desync"));

    deneb_print_service_close(&svc);
    fclose(serial_file);
}

static void test_macro_runner_policy(void)
{
    const char *path = "/tmp/deneb-printsvc-macro-runner-test.gcode";
    deneb_macro_runner_io_t io;
    macro_runner_fake_t fake;
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    fputs(";comment\nG1 X1\n\nG1 X2\n", f);
    fclose(f);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    io.ctx = &fake;
    io.abort_requested = macro_runner_fake_abort;
    io.wait_for_window = macro_runner_fake_wait;
    io.send_gcode = macro_runner_fake_send;
    io.poll_motion = macro_runner_fake_poll;
    io.wait_for_heater = macro_runner_fake_heater_wait;
    assert(deneb_macro_runner_run_file(path, &io) == 0);
    assert(fake.sends == 2);
    assert(fake.polls == 2);
    assert(strcmp(fake.sent[0], "G1 X1") == 0);
    assert(strcmp(fake.sent[1], "G1 X2") == 0);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = 1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) == -2);
    assert(fake.sends == 1);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_wait = 1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) < 0);
    assert(fake.sends == 0);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_send = 1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) == -1);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_send = 1;
    fake.fail_send_rc = DENEB_MOTION_SEND_SERIAL;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) ==
           DENEB_MOTION_SEND_SERIAL);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_poll = 1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) == -1);
    assert(fake.sends == 1);
    assert(fake.polls == 1);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_poll = 1;
    fake.fail_poll_rc = DENEB_MOTION_SEND_SERIAL;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) ==
           DENEB_MOTION_SEND_SERIAL);
    assert(fake.sends == 1);
    assert(fake.polls == 1);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("M109 S205\nG1 X3\n", f);
    fclose(f);
    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) == 0);
    assert(fake.sends == 2);
    assert(fake.heater_waits == 1);
    assert(!fake.last_wait_bed);
    assert(fake.last_wait_nozzle);
    assert(fake.last_wait_target == 205.0f);
    assert(strcmp(fake.sent[0], "M104 S205") == 0);
    assert(strcmp(fake.sent[1], "G1 X3") == 0);

    memset(&fake, 0, sizeof(fake));
    fake.abort_after_sends = -1;
    fake.fail_heater_wait = 1;
    io.ctx = &fake;
    assert(deneb_macro_runner_run_file(path, &io) == -1);
    assert(fake.sends == 1);
    assert(fake.heater_waits == 1);
    assert(deneb_macro_runner_run_file(path, NULL) < 0);
    assert(deneb_macro_runner_run_macro("../bad.gcode", &io) < 0);
    remove(path);
}

static void test_macro_control_policy(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];

    deneb_print_service_init(&svc);
    memset(&cmd, 0, sizeof(cmd));
    snprintf(cmd.macro, sizeof(cmd.macro), "../bad.gcode");
    assert(deneb_macro_control_run(NULL, &cmd, reply, sizeof(reply)) < 0);
    assert(deneb_macro_control_run(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "macro failed") != NULL);
    assert(svc.status.error.code == DENEB_ERROR_COMMAND);

    snprintf(cmd.macro, sizeof(cmd.macro), "missing_macro.gcode");
    assert(deneb_macro_control_run(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "macro failed") != NULL);
}

typedef struct {
    int pause_count;
    int resume_count;
    int abort_count;
    int stop_count;
    int clear_count;
    int fail_kind;
    int stop_result;
} fake_print_action_dispatch_t;

static int fake_dispatch_pause(void *ctx)
{
    fake_print_action_dispatch_t *fake = ctx;
    fake->pause_count++;
    return fake->fail_kind == DENEB_PRINT_ACTION_PLAN_PAUSE ? -1 : 0;
}

static int fake_dispatch_resume(void *ctx)
{
    fake_print_action_dispatch_t *fake = ctx;
    fake->resume_count++;
    return fake->fail_kind == DENEB_PRINT_ACTION_PLAN_RESUME ? -1 : 0;
}

static int fake_dispatch_abort(void *ctx)
{
    fake_print_action_dispatch_t *fake = ctx;
    fake->abort_count++;
    return fake->fail_kind == DENEB_PRINT_ACTION_PLAN_ABORT ? -1 : 0;
}

static int fake_dispatch_stop(void *ctx)
{
    fake_print_action_dispatch_t *fake = ctx;
    fake->stop_count++;
    return fake->fail_kind == DENEB_PRINT_ACTION_PLAN_STOP ? -1 : fake->stop_result;
}

static int fake_dispatch_clear_pending(void *ctx)
{
    fake_print_action_dispatch_t *fake = ctx;
    fake->clear_count++;
    return fake->fail_kind == DENEB_PRINT_ACTION_PLAN_CLEAR_PENDING ? -1 : 0;
}

static void test_print_state_rules(void)
{
    deneb_print_observation_t obs = {0};
    deneb_print_stop_guard_t stop_guard;
    deneb_print_preheat_tracker_t preheat_tracker;
    deneb_print_action_plan_t action_plan;

    assert(deneb_print_req_is_print(DENEB_COMMAND_VERB_JOB));
    assert(deneb_print_req_is_print(DENEB_PRINT_REQ_PRINTING));
    assert(deneb_print_req_is_paused(DENEB_PRINT_REQ_PAUSED));
    assert(deneb_print_req_is_lifecycle(DENEB_PRINT_REQ_PREHEATING));
    assert(deneb_print_req_is_abort("BUSY_ABORTING"));
    assert(deneb_print_file_is_candidate("/home/3D/cube.gcode"));
    assert(deneb_print_file_is_candidate("/home/3D/job.ufp"));
    assert(deneb_print_file_is_candidate("LOCAL_JOB.GCODE"));
    assert(!deneb_print_file_is_candidate("/home/cygnus/marlindriver/gcode/"
                                          DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD));
    assert(!deneb_print_file_is_candidate("readme.txt"));
    assert(deneb_print_file_is_transient(DENEB_PRINT_MACRO_MOVE_BUILDPLATE_UP));
    assert(deneb_print_active_time(120, 60));
    assert(!deneb_print_active_time(120, 0));
    assert(deneb_print_temp_target_ready(0.0f, 0.0f, 1.0f));
    assert(deneb_print_temp_target_ready(198.2f, 200.0f, 2.0f));
    assert(!deneb_print_temp_target_ready(197.0f, 200.0f, 2.0f));
    assert(deneb_print_temp_targets_ready(59.2f, 60.0f, 199.3f, 200.0f));
    assert(deneb_print_temp_targets_ready(0.0f, 0.0f, 199.3f, 200.0f));
    assert(deneb_print_temp_targets_ready(59.2f, 60.0f, 0.0f, 0.0f));
    assert(!deneb_print_temp_targets_ready(0.0f, 0.0f, 0.0f, 0.0f));
    assert(!deneb_print_temp_targets_ready(59.2f, 60.0f, 190.0f, 200.0f));
    deneb_print_preheat_tracker_init(&preheat_tracker);
    assert(!preheat_tracker.targets_seen);
    assert(!preheat_tracker.targets_ready_seen);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              0.0f, 0.0f, 0.0f, 0.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_NONE);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              20.0f, 60.0f, 30.0f, 210.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_TARGETS_ACTIVE);
    assert(preheat_tracker.targets_seen);
    assert(!preheat_tracker.targets_ready_seen);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              40.0f, 60.0f, 150.0f, 210.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_NONE);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              59.0f, 60.0f, 209.0f, 210.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_TARGETS_READY);
    assert(preheat_tracker.targets_ready_seen);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              60.0f, 60.0f, 210.0f, 210.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_NONE);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              30.0f, 0.0f, 40.0f, 0.0f) ==
           DENEB_PRINT_PREHEAT_EVENT_RESET);
    assert(!preheat_tracker.targets_seen);
    assert(!preheat_tracker.targets_ready_seen);
    assert(deneb_print_preheat_tracker_update(&preheat_tracker,
                                              60.0f, 60.0f, 210.0f, 210.0f) ==
           (DENEB_PRINT_PREHEAT_EVENT_TARGETS_ACTIVE |
            DENEB_PRINT_PREHEAT_EVENT_TARGETS_READY));
    assert(DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C == 170.0f);
    assert(DENEB_PRINT_MATERIAL_READY_TOLERANCE_C == 2.0f);
    assert(!deneb_print_material_move_ready(210.0f, 160.0f));
    assert(!deneb_print_material_move_ready(207.0f, 210.0f));
    assert(deneb_print_material_move_ready(208.0f, 210.0f));
    assert(deneb_print_is_cluster_guid("506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9"));
    assert(deneb_print_is_cluster_guid("506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9"));
    assert(strcmp(deneb_print_cluster_job_uuid_or_default(
                      "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9"),
                  "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9") == 0);
    assert(!deneb_print_is_cluster_guid("target-guid"));
    assert(strcmp(deneb_print_cluster_job_uuid_or_default("target-guid"),
                  DENEB_PRINT_DEFAULT_CLUSTER_JOB_UUID) == 0);

    deneb_print_observation_init(&obs, DENEB_PRINT_REQ_PREHEATING, NULL,
                                 0, 0, 60.0f, 210.0f);
    assert(obs.req == DENEB_PRINT_REQ_PREHEATING);
    assert(obs.bed_target == 60.0f);
    assert(obs.nozzle_target == 210.0f);
    assert(deneb_print_observation_has_context(&obs));
    assert(!deneb_print_has_stoppable_context(&obs, 0, 0, 0));
    assert(deneb_print_has_preparing_context(&obs, 1));
    assert(deneb_print_has_stoppable_context(&obs, 0, 0, 1));
    {
        deneb_print_context_flags_t flags;

        deneb_print_context_flags_from_observation(&flags, &obs, 0, 0, 1);
        assert(flags.has_active_context);
        assert(flags.has_preparing_context);
        assert(flags.has_stoppable_context);

        deneb_print_context_flags_from_observation(&flags, &obs, 0, 0, 0);
        assert(flags.has_active_context);
        assert(!flags.has_preparing_context);
        assert(!flags.has_stoppable_context);

        deneb_print_context_flags_from_observation(&flags, NULL, 1, 1, 1);
        assert(!flags.has_active_context);
        assert(!flags.has_preparing_context);
        assert(!flags.has_stoppable_context);

        deneb_print_context_flags_from_fields(
            &flags, DENEB_PRINT_REQ_PREHEATING, "/home/3D/cube.gcode",
            0, 0, 60.0f, 210.0f, 0, 0, 1);
        assert(flags.has_active_context);
        assert(flags.has_preparing_context);
        assert(flags.has_stoppable_context);

        deneb_print_context_flags_from_fields(
            &flags, DENEB_PRINT_REQ_PREHEATING, NULL, 0, 0,
            60.0f, 210.0f, 0, 0, 0);
        assert(flags.has_active_context);
        assert(!flags.has_preparing_context);
        assert(!flags.has_stoppable_context);

        assert(deneb_print_fields_have_active_context(
            "", "/home/3D/cube.gcode", 0, 0, 0.0f, 0.0f, 0, 0, 1));
    }

    deneb_print_observation_init(&obs, "HOME", NULL, 0, 0, 0.0f, 0.0f);
    assert(!deneb_print_observation_has_context(&obs));
    assert(!deneb_print_has_stoppable_context(&obs, 0, 0, 0));
    assert(deneb_print_has_stoppable_context(&obs, 0, 0, 1));

    deneb_print_observation_init(&obs, "", NULL, 0, 0, 0.0f, 0.0f);
    obs.time_left = 0;
    assert(!deneb_print_has_active_context(&obs, 0, 0, 0));
    assert(deneb_print_has_active_context(&obs, 0, 0, 1));
    assert(!deneb_print_has_preparing_context(&obs, 0));

    obs.req = DENEB_COMMAND_VERB_ABORT;
    obs.file = "/home/3D/cube.gcode";
    obs.time_total = 120;
    obs.time_left = 100;
    assert(!deneb_print_observation_has_context(&obs));
    assert(!deneb_print_has_active_context(&obs, 1, 1, 1));
    assert(!deneb_print_has_preparing_context(&obs, 1));
    assert(!deneb_print_has_stoppable_context(&obs, 1, 1, 1));
    {
        deneb_print_context_flags_t flags;

        deneb_print_context_flags_from_observation(&flags, &obs, 1, 1, 1);
        assert(!flags.has_active_context);
        assert(!flags.has_preparing_context);
        assert(!flags.has_stoppable_context);

        deneb_print_context_flags_from_fields(
            &flags, DENEB_COMMAND_VERB_ABORT, "/home/3D/cube.gcode",
            120, 100, 60.0f, 210.0f, 1, 1, 1);
        assert(!flags.has_active_context);
        assert(!flags.has_preparing_context);
        assert(!flags.has_stoppable_context);
        assert(!deneb_print_fields_have_active_context(
            DENEB_COMMAND_VERB_ABORT, "/home/3D/cube.gcode",
            120, 100, 60.0f, 210.0f, 1, 1, 1));
    }

    obs.req = DENEB_COMMAND_VERB_JOB;
    obs.time_total = 120;
    obs.time_left = 80;
    assert(deneb_print_has_stoppable_context(&obs, 1, 0, 1));
    assert(deneb_print_has_stoppable_context(&obs, 0, 1, 0));

    assert(strcmp(deneb_print_status_label(0, 0, 0, 0), "offline") == 0);
    assert(strcmp(deneb_print_status_label(1, 0, 0, 0), "idle") == 0);
    assert(strcmp(deneb_print_status_label(1, 0, 0, 1), "printing") == 0);
    assert(strcmp(deneb_print_status_label(1, 0, 1, 1), "paused") == 0);
    assert(strcmp(deneb_print_status_label(1, 1, 1, 1), "error") == 0);
    assert(strcmp(deneb_print_status_label_with_req(
                      1, 0, 0, 1, DENEB_PRINT_REQ_PAUSING, 1),
                  "pausing") == 0);
    assert(strcmp(deneb_print_status_label_with_req(
                      1, 0, 0, 1, DENEB_COMMAND_VERB_ABORT, 1),
                  "aborting") == 0);
    assert(strcmp(deneb_print_status_label_with_req(
                      1, 0, 0, 0, DENEB_COMMAND_VERB_ABORT, 1),
                  "aborting") == 0);
    assert(strcmp(deneb_print_status_label_with_req(
                      1, 0, 0, 0, DENEB_COMMAND_VERB_ABORT, 0),
                  "idle") == 0);
    assert(strcmp(deneb_print_status_label_with_req(
                      1, 0, 0, 0, DENEB_PRINT_REQ_PREPARE, 1),
                  DENEB_PRINT_PHASE_NAME_PRE_PRINT) == 0);
    assert(strcmp(deneb_print_job_status_label(0, 0, 0), "finished") == 0);
    assert(strcmp(deneb_print_job_status_label(0, 1, 1), "paused") == 0);
    assert(strcmp(deneb_print_job_status_label(1, 1, 1), "error") == 0);
    assert(strcmp(deneb_print_job_state_or_none(0, 0, 0),
                  DENEB_PRINT_NONE_VALUE) == 0);
    assert(strcmp(deneb_print_job_state_or_none(0, 0, 1), "printing") == 0);
    assert(strcmp(deneb_print_job_state_or_none(0, 1, 1), "paused") == 0);
    assert(strcmp(deneb_print_job_state_or_none(1, 1, 1), "error") == 0);
    assert(strcmp(deneb_print_completion_state_label(0, 120, 0), "completed") == 0);
    assert(strcmp(deneb_print_completion_state_label(0, 120, -1), "completed") == 0);
    assert(strcmp(deneb_print_completion_state_label(0, 120, 30), "stopped") == 0);
    assert(strcmp(deneb_print_completion_state_label(1, 120, 0), "error") == 0);
    assert(strcmp(deneb_print_completion_state_label(0, 0, 0), "stopped") == 0);
    assert(strcmp(deneb_print_completion_state_label_with_req(
                      0, 0, 0, DENEB_PRINT_REQ_COMPLETE),
                  "completed") == 0);
    assert(strcmp(deneb_print_completion_state_label_with_req(
                      0, 0, 0, DENEB_PRINT_REQ_IDLE),
                  "stopped") == 0);
    assert(strcmp(deneb_print_completion_state_label_with_req(
                      1, 0, 0, DENEB_PRINT_REQ_COMPLETE),
                  "error") == 0);
    {
        int total = 120;
        int left = 180;
        float progress = 99.0f;
        deneb_print_normalize_timing(1, 0, &total, &left, &progress);
        assert(total == 120);
        assert(left == 120);
        assert(progress == 0.0f);

        left = 60;
        deneb_print_normalize_timing(1, 0, &total, &left, &progress);
        assert(progress == 50.0f);

        deneb_print_normalize_timing(0, 1, &total, &left, &progress);
        assert(total == 120);
        assert(left == 60);
        assert(progress == 50.0f);

        deneb_print_normalize_timing(0, 0, &total, &left, &progress);
        assert(total == 0);
        assert(left == 0);
        assert(progress == 0.0f);
    }
    assert(strcmp(deneb_print_job_name_or_default(""), DENEB_PRINT_DEFAULT_JOB_NAME) == 0);
    assert(strcmp(deneb_print_job_name_or_default(DENEB_PRINT_NONE_VALUE),
                  DENEB_PRINT_DEFAULT_JOB_NAME) == 0);
    assert(strcmp(deneb_print_job_name_or_default("cube.gcode"), "cube.gcode") == 0);
    assert(strcmp(deneb_print_job_uuid_or_default(""), DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
    assert(strcmp(deneb_print_job_uuid_or_default("job-1"), "job-1") == 0);
    assert(strcmp(deneb_print_job_source_or_default(""), DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(strcmp(deneb_print_job_source_or_default("USB"), "USB") == 0);
    assert(strcmp(DENEB_PRINT_USB_JOB_SOURCE, "USB") == 0);
    {
        deneb_print_job_start_plan_t plan;

        deneb_print_job_start_plan_init(&plan);
        assert(plan.path == NULL);
        assert(strcmp(plan.source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
        assert(strcmp(plan.uuid, DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
        assert(plan.bed_target == 0.0f);
        assert(plan.nozzle_target == 0.0f);

        assert(deneb_print_job_start_plan_file(
                   "/home/3D/cube.gcode", DENEB_PRINT_USB_JOB_SOURCE,
                   &plan) == 0);
        assert(strcmp(plan.path, "/home/3D/cube.gcode") == 0);
        assert(strcmp(plan.source, DENEB_PRINT_USB_JOB_SOURCE) == 0);
        assert(strcmp(plan.uuid, DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
        assert(plan.bed_target == 0.0f);
        assert(plan.nozzle_target == 0.0f);

        assert(deneb_print_job_start_plan_file(
                   "/home/3D/cura.gcode", "", &plan) == 0);
        assert(strcmp(plan.source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
        assert(deneb_print_job_start_plan_prepare(
                   "/home/3D/pending.gcode", DENEB_PRINT_WEB_API_JOB_SOURCE,
                   "pending-uuid", "cloud-job-2", 55.0f, 205.0f,
                   &plan) == 0);
        assert(strcmp(plan.path, "/home/3D/pending.gcode") == 0);
        assert(strcmp(plan.source, DENEB_PRINT_WEB_API_JOB_SOURCE) == 0);
        assert(strcmp(plan.uuid, "pending-uuid") == 0);
        assert(strcmp(plan.cloud_job_id, "cloud-job-2") == 0);
        assert(plan.bed_target == 55.0f);
        assert(plan.nozzle_target == 205.0f);
        assert(deneb_print_job_start_plan_file("", DENEB_PRINT_USB_JOB_SOURCE,
                                               &plan) < 0);
    }
    {
        char action[16];
        deneb_print_action_route_t action_route;
        assert(deneb_print_action_parse("\"Pause\"", action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_PAUSE_TEXT) == 0);
        assert(deneb_print_action_is_pause(action));
        assert(deneb_print_action_parse("{\"action\":\"Force\"}", action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_FORCE_TEXT) == 0);
        assert(deneb_print_action_is_resume_or_start(action));
        assert(deneb_print_action_is_force(action));
        assert(deneb_print_action_parse(" cancel ", action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_CANCEL_TEXT) == 0);
        assert(deneb_print_action_is_abort(action));
        assert(deneb_print_action_parse("{\"action\":\"stop\"}", action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_STOP_TEXT) == 0);
        assert(deneb_print_action_is_stop(action));
        assert(deneb_print_action_parse_or_pending_default(
                   "{\"action\":\"abort\"}", 1, action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_ABORT_TEXT) == 0);
        assert(deneb_print_action_parse_or_pending_default(
                   "{}", 1, action, sizeof(action)) == 0);
        assert(strcmp(action, DENEB_PRINT_ACTION_PRINT_TEXT) == 0);
        assert(deneb_print_action_parse_or_pending_default(
                   "{}", 0, action, sizeof(action)) != 0);
        assert(deneb_print_action_parse_or_pending_default(
                   "{}", 1, action, 3) != 0);
        assert(strcmp(deneb_print_action_parse_error_response(),
                      "{\"message\":\"Expected {\\\"action\\\":\\\"pause|print|abort\\\"}\"}") == 0);
        assert(strcmp(deneb_print_action_unknown_response(),
                      "{\"message\":\"Unknown print job action\"}") == 0);
        assert(strcmp(deneb_print_state_unknown_response(),
                      "{\"message\":\"Unknown state\"}") == 0);
        assert(deneb_print_action_is_resume_or_start(DENEB_PRINT_ACTION_PRINT_TEXT));
        assert(deneb_print_action_is_resume_or_start(DENEB_PRINT_ACTION_RESUME_TEXT));
        assert(deneb_print_action_is_resume_or_start(DENEB_PRINT_ACTION_CONTINUE_TEXT));
        assert(deneb_print_action_is_resume_or_start(DENEB_PRINT_ACTION_START_TEXT));
        assert(deneb_print_action_is_abort(DENEB_PRINT_ACTION_ABORT_TEXT));
        assert(deneb_print_action_plan(DENEB_PRINT_ACTION_PAUSE_TEXT,
                                       &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_PAUSE);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_PAUSE) == 0);
        assert(!action_plan.clear_pending_after_success);
        {
            fake_print_action_dispatch_t fake = {0};
            deneb_print_action_dispatch_ops_t ops = {
                &fake,
                fake_dispatch_pause,
                fake_dispatch_resume,
                fake_dispatch_abort,
                fake_dispatch_stop,
                fake_dispatch_clear_pending
            };
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.pause_count == 1);
            assert(fake.resume_count == 0);
            assert(fake.abort_count == 0);
            assert(fake.stop_count == 0);
            assert(fake.clear_count == 0);
        }
        assert(deneb_print_action_plan(DENEB_PRINT_ACTION_CONTINUE_TEXT,
                                       &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_RESUME);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_RESUME) == 0);
        {
            fake_print_action_dispatch_t fake = {0};
            deneb_print_action_dispatch_ops_t ops = {
                &fake,
                fake_dispatch_pause,
                fake_dispatch_resume,
                fake_dispatch_abort,
                fake_dispatch_stop,
                fake_dispatch_clear_pending
            };
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.resume_count == 1);
            assert(fake.clear_count == 0);
        }
        assert(deneb_print_action_plan(DENEB_PRINT_ACTION_CANCEL_TEXT,
                                       &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_ABORT);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
        assert(action_plan.clear_pending_after_success);
        {
            fake_print_action_dispatch_t fake = {0};
            deneb_print_action_dispatch_ops_t ops = {
                &fake,
                fake_dispatch_pause,
                fake_dispatch_resume,
                fake_dispatch_abort,
                fake_dispatch_stop,
                fake_dispatch_clear_pending
            };
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.abort_count == 1);
            assert(fake.clear_count == 1);
        }
        assert(deneb_print_action_plan(DENEB_PRINT_ACTION_STOP_TEXT,
                                       &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_STOP);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
        assert(action_plan.clear_pending_after_success);
        {
            fake_print_action_dispatch_t fake = {0};
            deneb_print_action_dispatch_ops_t ops = {
                &fake,
                fake_dispatch_pause,
                fake_dispatch_resume,
                fake_dispatch_abort,
                fake_dispatch_stop,
                fake_dispatch_clear_pending
            };
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.stop_count == 1);
            assert(fake.clear_count == 1);
            fake.fail_kind = DENEB_PRINT_ACTION_PLAN_CLEAR_PENDING;
            assert(deneb_print_action_dispatch(&action_plan, &ops) == DENEB_PRINT_ACTION_CLEANUP_FAILED);
            assert(fake.stop_count == 2 && fake.clear_count == 2);
            fake.fail_kind = DENEB_PRINT_ACTION_PLAN_STOP;
            assert(deneb_print_action_dispatch(&action_plan, &ops) != 0);
            assert(fake.clear_count == 2);
            /* Success, but nothing was stopped: a waiting job stays. */
            fake.fail_kind = DENEB_PRINT_ACTION_PLAN_NONE;
            fake.stop_result = DENEB_COMMAND_NOTHING_STOPPED;
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.stop_count == 4 && fake.clear_count == 2);
        }
        assert(deneb_print_action_plan("bogus", &action_plan) != 0);
        assert(deneb_print_action_dispatch(NULL, NULL) != 0);
        assert(deneb_print_pending_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_RESUME);
        assert(strcmp(action_plan.command, DENEB_PRINT_REQ_PREPARE) == 0);
        assert(strcmp(action_plan.failure_message,
                      "Failed to continue print") == 0);
        assert(!action_plan.clear_pending_after_success);
        assert(deneb_print_pending_action_plan(
                   DENEB_PRINT_ACTION_CANCEL_TEXT, &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_ABORT);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
        assert(strcmp(action_plan.failure_message,
                      "Failed to cancel print") == 0);
        assert(action_plan.clear_pending_after_success);
        assert(deneb_print_pending_action_plan("pause", &action_plan) != 0);
        assert(deneb_print_pending_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, NULL) != 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, 1, &action_plan,
                   &action_route) == 0);
        assert(action_route == DENEB_PRINT_ACTION_ROUTE_PENDING);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_RESUME);
        assert(strcmp(action_plan.command, DENEB_PRINT_REQ_PREPARE) == 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_CANCEL_TEXT, 1, &action_plan,
                   &action_route) == 0);
        assert(action_route == DENEB_PRINT_ACTION_ROUTE_PENDING);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_ABORT);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, 0, &action_plan,
                   &action_route) == 0);
        assert(action_route == DENEB_PRINT_ACTION_ROUTE_NORMAL);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_RESUME);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_RESUME) == 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_CANCEL_TEXT, 0, &action_plan,
                   &action_route) == 0);
        assert(action_route == DENEB_PRINT_ACTION_ROUTE_NORMAL);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_ABORT);
        assert(deneb_print_cluster_action_plan("bogus", 1, &action_plan,
                                               &action_route) != 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, 1, NULL,
                   &action_route) != 0);
        assert(deneb_print_cluster_action_plan(
                   DENEB_PRINT_ACTION_PRINT_TEXT, 1, &action_plan,
                   NULL) != 0);
        assert(deneb_print_delete_action_plan(1, &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_ABORT);
        assert(strcmp(action_plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
        assert(strcmp(action_plan.failure_message,
                      "Failed to abort print") == 0);
        assert(!action_plan.clear_pending_after_success);
        assert(deneb_print_delete_action_plan(0, &action_plan) == 0);
        assert(action_plan.kind == DENEB_PRINT_ACTION_PLAN_CLEAR_PENDING);
        assert(strcmp(action_plan.failure_message,
                      "Failed to clear pending print") == 0);
        assert(action_plan.clear_pending_after_success);
        {
            fake_print_action_dispatch_t fake = {0};
            deneb_print_action_dispatch_ops_t ops = {
                &fake,
                fake_dispatch_pause,
                fake_dispatch_resume,
                fake_dispatch_abort,
                fake_dispatch_stop,
                fake_dispatch_clear_pending
            };
            assert(deneb_print_action_dispatch(&action_plan, &ops) == 0);
            assert(fake.pause_count == 0);
            assert(fake.resume_count == 0);
            assert(fake.abort_count == 0);
            assert(fake.stop_count == 0);
            assert(fake.clear_count == 1);
        }
        assert(deneb_print_delete_action_plan(0, NULL) != 0);
        assert(deneb_print_action_parse("{}", action, sizeof(action)) != 0);
    }
    assert(deneb_print_job_is_active(1, 0, 0));
    assert(deneb_print_job_is_active(0, 1, 0));
    assert(deneb_print_job_is_active(0, 0, 1));
    assert(!deneb_print_job_is_active(0, 0, 0));
    assert(deneb_print_manual_action_allowed(1, 0, 0, 0));
    assert(!deneb_print_manual_action_allowed(0, 0, 0, 0));
    assert(!deneb_print_manual_action_allowed(1, 1, 0, 0));
    assert(!deneb_print_manual_action_allowed(1, 0, 1, 0));
    assert(!deneb_print_manual_action_allowed(1, 0, 0, 1));
    assert(deneb_print_start_allowed(1, 0, 0, 0));
    assert(!deneb_print_start_allowed(0, 0, 0, 0));
    assert(!deneb_print_start_allowed(1, 1, 0, 0));
    assert(!deneb_print_start_allowed(1, 0, 1, 0));
    assert(!deneb_print_start_allowed(1, 0, 0, 1));
    assert(deneb_print_display_state(0, 0, 0, 0, 0, 0, 0) ==
           DENEB_PRINT_DISPLAY_STATE_PREPARING);
    assert(deneb_print_display_state(1, 1, 0, 0, 0, 0, 0) ==
           DENEB_PRINT_DISPLAY_STATE_ERROR);
    assert(deneb_print_display_state(1, 0, 0, 0, 1, 0, 0) ==
           DENEB_PRINT_DISPLAY_STATE_COOLING);
    assert(deneb_print_display_state(1, 0, 1, 1, 0, 0, 0) ==
           DENEB_PRINT_DISPLAY_STATE_PAUSED);
    assert(deneb_print_display_state_with_req(
               1, 0, 0, 1, 0, 0, 0, DENEB_PRINT_REQ_PAUSING) ==
           DENEB_PRINT_DISPLAY_STATE_PAUSING);
    assert(deneb_print_display_state(1, 0, 0, 0, 0, 1, 0) ==
           DENEB_PRINT_DISPLAY_STATE_PREPARING);
    assert(deneb_print_display_state(1, 0, 0, 1, 0, 1, 120) ==
           DENEB_PRINT_DISPLAY_STATE_PRINTING);
    assert(deneb_print_display_state(1, 0, 0, 0, 0, 0, 0) ==
           DENEB_PRINT_DISPLAY_STATE_IDLE);
    assert(deneb_print_elapsed_seconds(120, 60) == 60);
    assert(deneb_print_elapsed_seconds(120, 0) == 120);
    assert(deneb_print_elapsed_seconds(120, -1) == 120);
    assert(deneb_print_elapsed_seconds(120, 121) == 0);
    assert(deneb_print_elapsed_seconds(0, 10) == 0);
    assert(deneb_print_progress_percent(120, 60) > 49.9f);
    assert(deneb_print_progress_percent(120, 60) < 50.1f);
    assert(deneb_print_progress_percent(120, 0) == 100.0f);
    assert(deneb_print_progress_percent(120, -1) == 100.0f);
    assert(deneb_print_progress_percent(120, 121) == 0.0f);
    assert(deneb_print_progress_percent(0, 10) == 0.0f);
    assert(deneb_print_progress_fraction(50.0f) > 0.49f);
    assert(deneb_print_progress_fraction(50.0f) < 0.51f);
    assert(deneb_print_progress_fraction(-1.0f) == 0.0f);
    assert(deneb_print_progress_fraction(101.0f) == 1.0f);

    deneb_print_stop_guard_init(&stop_guard, 3000);
    assert(deneb_print_stop_guard_begin(&stop_guard, 1000));
    assert(!deneb_print_stop_guard_begin(&stop_guard, 1500));
    assert(deneb_print_stop_guard_inflight(&stop_guard, 3999));
    assert(!deneb_print_stop_guard_begin(&stop_guard, 3999));
    assert(deneb_print_stop_guard_begin(&stop_guard, 4000));
    assert(deneb_print_stop_guard_inflight(&stop_guard, 6999));
    assert(!deneb_print_stop_guard_inflight(&stop_guard, 7000));
    assert(deneb_print_stop_guard_begin(&stop_guard, 7001));
    deneb_print_stop_guard_clear(&stop_guard);
    assert(!deneb_print_stop_guard_inflight(&stop_guard, 7002));
}

static void test_print_job_summary(void)
{
    deneb_print_job_summary_t summary;

    deneb_print_job_summary_init(&summary, "cube.gcode", "uuid-1", "Cura",
                                 0, 0, 1, 120, 90, 25.0f);
    assert(summary.active);
    assert(summary.started);
    assert(strcmp(summary.name, "cube.gcode") == 0);
    assert(strcmp(summary.uuid, "uuid-1") == 0);
    assert(strcmp(summary.source, "Cura") == 0);
    assert(strcmp(summary.state, "printing") == 0);
    assert(summary.time_total == 120);
    assert(summary.time_left == 90);
    assert(summary.time_elapsed == 30);
    assert(summary.progress_percent == 25.0f);
    assert(summary.progress_fraction == 0.25f);

    deneb_print_job_summary_init(&summary, "", "", "", 0, 0, 0, 0, 0, 0.0f);
    assert(!summary.active);
    assert(!summary.started);
    assert(strcmp(summary.name, DENEB_PRINT_DEFAULT_JOB_NAME) == 0);
    assert(strcmp(summary.uuid, DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
    assert(strcmp(summary.source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(strcmp(summary.state, DENEB_PRINT_NONE_VALUE) == 0);

    deneb_print_job_summary_init_queued(&summary, "queued.gcode");
    assert(summary.active);
    assert(!summary.started);
    assert(strcmp(summary.name, "queued.gcode") == 0);
    assert(strcmp(summary.uuid, DENEB_PRINT_STOCK_API_JOB_UUID) == 0);
    assert(strcmp(summary.source, DENEB_PRINT_WEB_API_JOB_SOURCE) == 0);
    assert(strcmp(summary.state, DENEB_PRINT_PHASE_NAME_PRE_PRINT) == 0);
    assert(summary.time_elapsed == 0);
    assert(summary.progress_fraction == 0.0f);

    {
        char json[512];
        assert(deneb_print_job_summary_format_queued_response(
                   "Print job accepted", "queued\"job.gcode", NULL,
                   json, sizeof(json)) > 0);
        assert(strstr(json, "\"message\":\"Print job accepted\"") != NULL);
        assert(strstr(json, "\"name\":\"queued\\\"job.gcode\"") != NULL);
        assert(strstr(json, "\"uuid\":\"0\"") != NULL);
        assert(strstr(json, "\"source\":\"WEB_API\"") != NULL);
        assert(strstr(json, "\"state\":\"pre_print\"") != NULL);
        assert(strstr(json, "\"progress\":0.0") != NULL);
        assert(strstr(json, "\"time_elapsed\":0") != NULL);
        assert(strstr(json, "\"time_total\":0") != NULL);
    }

    deneb_print_job_summary_init(&summary, "cube\"one.gcode", "uuid-1",
                                 "Cura", 0, 0, 1, 120, 90, 25.0f);
    {
        char json[2048];

        assert(deneb_print_job_summary_format_um_response(
                   &summary, json, sizeof(json)) > 0);
        assert(strstr(json, "\"name\":\"cube\\\"one.gcode\"") != NULL);
        assert(strstr(json, "\"uuid\":\"uuid-1\"") != NULL);
        assert(strstr(json, "\"source\":\"Cura\"") != NULL);
        assert(strstr(json, "\"state\":\"printing\"") != NULL);
        assert(strstr(json, "\"progress\":0.2") != NULL);
        assert(strstr(json, "\"time_elapsed\":30") != NULL);
        assert(strstr(json, "\"time_total\":120") != NULL);
        assert(strstr(json, "\"datetime_started\":\"\"") != NULL);
        assert(strstr(json, "\"datetime_finished\":\"\"") != NULL);

        assert(deneb_print_job_summary_format_string_field(
                   &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_NAME,
                   json, sizeof(json)) > 0);
        assert(strcmp(json, "\"cube\\\"one.gcode\"") == 0);
        assert(deneb_print_job_summary_format_string_field(
                   &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_UUID,
                   json, sizeof(json)) > 0);
        assert(strcmp(json, "\"uuid-1\"") == 0);
        assert(deneb_print_job_summary_format_string_field(
                   &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_SOURCE,
                   json, sizeof(json)) > 0);
        assert(strcmp(json, "\"Cura\"") == 0);
        assert(deneb_print_job_summary_format_string_field(
                   &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_STATE,
                   json, sizeof(json)) > 0);
        assert(strcmp(json, "\"printing\"") == 0);
        assert(deneb_print_job_summary_format_string_field(
                   &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_DATETIME_STARTED,
                   json, sizeof(json)) > 0);
        assert(strcmp(json, "\"\"") == 0);
        assert(deneb_print_job_summary_format_progress_fraction(
                   &summary, json, sizeof(json)) > 0);
        assert(strcmp(json, "0.2") == 0);
        assert(deneb_print_job_summary_format_time_elapsed(
                   &summary, json, sizeof(json)) > 0);
        assert(strcmp(json, "30") == 0);
        assert(deneb_print_job_summary_format_time_total(
                   &summary, json, sizeof(json)) > 0);
        assert(strcmp(json, "120") == 0);
        assert(deneb_print_job_summary_format_string_field(
                   &summary, (deneb_print_job_summary_string_field_t)99,
                   json, sizeof(json)) != 0);

        assert(deneb_print_job_summary_format_deneb_current_response(
                   &summary, json, sizeof(json)) > 0);
        assert(strstr(json, "\"name\":\"cube\\\"one.gcode\"") != NULL);
        assert(strstr(json, "\"uuid\":\"uuid-1\"") != NULL);
        assert(strstr(json, "\"source\":\"Cura\"") != NULL);
        assert(strstr(json, "\"state\":\"printing\"") != NULL);
        assert(strstr(json, "\"progress\":25.0") != NULL);
        assert(strstr(json, "\"time_total\":120") != NULL);
        assert(strstr(json, "\"time_elapsed\":30") != NULL);
        assert(strstr(json, "\"time_left\":90") != NULL);

        assert(deneb_print_job_summary_format_cluster_active_response(
                   &summary, "printer-1", "12345", json,
                   sizeof(json)) > 0);
        assert(strstr(json, "\"created_at\":\"12345\"") != NULL);
        assert(strstr(json, "\"force\":false") != NULL);
        assert(strstr(json, "\"name\":\"cube\\\"one.gcode\"") != NULL);
        assert(strstr(json, "\"started\":true") != NULL);
        assert(strstr(json, "\"status\":\"printing\"") != NULL);
        assert(strstr(json, "\"time_total\":120") != NULL);
        assert(strstr(json, "\"time_elapsed\":30") != NULL);
        assert(strstr(json, "\"cloud_job_id\"") == NULL);
        assert(strstr(json, "\"configuration\":[{\"extruder_index\":0") != NULL);
        assert(strstr(json, "\"print_core_id\":\"0.4 mm\"") != NULL);
        assert(strstr(json, "\"material\":{\"guid\":\"506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9\"") != NULL);
        assert(strstr(json, "\"printer_uuid\":\"printer-1\"") != NULL);
        assert(strstr(json, "\"assigned_to\":\"printer-1\"") != NULL);
        assert(strstr(json, "\"owner\"") == NULL);
        assert(strstr(json, "\"build_plate\"") == NULL);
        assert(strstr(json, "\"compatible_machine_families\"") == NULL);
        assert(strstr(json, "\"impediments_to_printing\"") == NULL);
        summary.cloud_job_id = "cloud-job-123";
        assert(deneb_print_job_summary_format_cluster_active_response(
                   &summary, "printer-1", "12345", json,
                   sizeof(json)) > 0);
        assert(strstr(json, "\"cloud_job_id\":\"cloud-job-123\"") != NULL);

        summary.active = 0;
        assert(deneb_print_job_summary_format_um_response(
                   &summary, json, sizeof(json)) != 0);
        assert(deneb_print_job_summary_format_deneb_current_response(
                   &summary, json, sizeof(json)) != 0);
        assert(deneb_print_job_summary_format_cluster_active_response(
                   &summary, "printer-1", "12345", json,
                   sizeof(json)) != 0);
    }
}

static void test_printer_status_response(void)
{
    deneb_printer_status_response_t status;
    char json[4096];

    deneb_printer_status_response_init(&status);
    status.nozzle_temp_cur = 201.25f;
    status.nozzle_temp_set = 210.0f;
    status.bed_temp_cur = 57.75f;
    status.bed_temp_set = 60.0f;
    status.pos_x = 12.0f;
    status.pos_y = 34.0f;
    status.pos_z = 5.5f;
    status.connected = 1;
    status.is_printing = 1;
    status.is_paused = 0;
    status.has_error = 0;
    status.native_active = 1;
    status.native_stop_allowed = 1;
    status.has_native_active = 1;
    status.has_native_stop_allowed = 1;
    status.topcap_present = 1;
    status.topcap_temp_cur = 33.25f;
    status.firmware = "Apr 30 2020 12:57:04";
    status.machine_type = "E2";
    status.pcb_id = 4;
    status.pcb_id_valid = 1;
    status.progress = 42.5f;
    status.time_total = 1200;
    status.time_left = 690;
    status.filename = "cube\"one.gcode";
    status.status_label = "printing";
    status.error_key = "serial_fault";
    status.error_category = "serial";
    status.error_detail = "flow \"desync\"";
    status.flow_last_response = "Error:ProtoError";
    status.flow_inflight = 3;
    status.flow_sent = 55;
    status.flow_ack = 52;
    status.flow_resend = 1;
    status.flow_reject = 2;
    status.job_line_number = 54;

    assert(deneb_printer_status_response_format_status(
               &status, json, sizeof(json)) > 0);
    assert(strcmp(json, "\"printing\"") == 0);

    assert(deneb_printer_status_response_format_um_root(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"bed\":{\"temperature\":{\"current\":57.8") != NULL);
    assert(strstr(json, "\"target\":60.0") != NULL);
    assert(strstr(json, "\"pre_heat\":{\"active\":true}") != NULL);
    assert(strstr(json, "\"topcap\":{\"present\":true") != NULL);
    assert(strstr(json, "\"temperature\":{\"current\":33.2}") != NULL);
    assert(strstr(json, "\"firmware\":\"Apr 30 2020 12:57:04\"") != NULL);
    assert(strstr(json, "\"machine_type\":\"E2\"") != NULL);
    assert(strstr(json, "\"pcb_id\":4") != NULL);
    assert(strstr(json, "\"pcb_id_valid\":true") != NULL);
    assert(strstr(json, "\"controller_identity\":\"complete\"") != NULL);
    assert(strstr(json, "\"heads\":[{\"acceleration\":3000") != NULL);
    assert(strstr(json, "\"hotend\":{\"id\":\"0.4 mm\"") != NULL);
    assert(strstr(json, "\"current\":201.2") != NULL);
    assert(strstr(json, "\"position\":{\"x\":12.0,\"y\":34.0,\"z\":5.5}") != NULL);
    assert(strstr(json, "\"status\":\"printing\"") != NULL);
    assert(strstr(json, "\"connected\":true") != NULL);
    assert(strstr(json, "\"is_printing\":true") != NULL);
    assert(strstr(json, "\"is_paused\":false") != NULL);
    assert(strstr(json, "\"has_error\":false") != NULL);
    assert(strstr(json, "\"native_active\":true") != NULL);
    assert(strstr(json, "\"native_stop_allowed\":true") != NULL);
    assert(strstr(json, "\"manual_action_allowed\":false") != NULL);
    assert(strstr(json, "\"progress\":42.5") != NULL);
    assert(strstr(json, "\"time_total\":1200") != NULL);
    assert(strstr(json, "\"time_left\":690") != NULL);
    assert(strstr(json, "\"filename\":\"cube\\\"one.gcode\"") != NULL);
    assert(strstr(json, "\"diagnostics\":{\"error_key\":\"serial_fault\"") != NULL);
    assert(strstr(json, "\"error_detail\":\"flow \\\"desync\\\"\"") != NULL);
    assert(strstr(json, "\"flow_last_response\":\"Error:ProtoError\"") != NULL);
    assert(strstr(json, "\"flow_inflight\":3") != NULL);
    assert(strstr(json, "\"flow_sent\":55") != NULL);
    assert(strstr(json, "\"flow_ack\":52") != NULL);
    assert(strstr(json, "\"flow_resend\":1") != NULL);
    assert(strstr(json, "\"flow_reject\":2") != NULL);
    assert(strstr(json, "\"job_line_number\":54") != NULL);

    assert(deneb_printer_status_response_format_um_bed(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"temperature\":{\"current\":57.8") != NULL);
    assert(strstr(json, "\"type\":\"glass\"") != NULL);
    assert(strstr(json, "\"pre_heat\":{\"active\":true}") != NULL);
    assert(deneb_printer_status_response_format_um_bed_preheat(
               &status, json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"active\":true}") == 0);
    status.bed_temp_set = 0.0f;
    assert(deneb_printer_status_response_format_um_bed(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"pre_heat\":{\"active\":false}") != NULL);
    assert(deneb_printer_status_response_format_um_bed_preheat(
               &status, json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"active\":false}") == 0);
    status.bed_temp_set = 60.0f;
    assert(deneb_printer_status_response_format_um_temperature(
               &status, 1, json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"current\":57.8,\"target\":60.0}") == 0);
    assert(deneb_printer_status_response_format_um_position(
               &status, json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"x\":12.0,\"y\":34.0,\"z\":5.5}") == 0);
    assert(deneb_printer_status_response_format_um_head(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"acceleration\":3000") != NULL);
    assert(strstr(json, "\"jerk\":{\"x\":20.0,\"y\":20.0,\"z\":1.0}") != NULL);
    assert(deneb_printer_status_response_format_um_heads(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "[{\"acceleration\":3000") == json);
    assert(deneb_printer_status_response_format_um_feeder(
               json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"acceleration\":3000.0,\"jerk\":5.0,"
                        "\"max_speed\":45.0}") == 0);
    assert(deneb_printer_status_response_format_um_hotend(
               &status, 1, json, sizeof(json)) > 0);
    assert(strstr(json, "\"id\":\"0.4 mm\"") != NULL);
    assert(strstr(json, "\"offset\":{\"x\":0.0,\"y\":0.0,\"z\":0.0,"
                        "\"state\":\"valid\"}") != NULL);
    assert(deneb_printer_status_response_format_um_hotend(
               &status, 0, json, sizeof(json)) > 0);
    assert(strstr(json, "\"offset\"") == NULL);
    assert(deneb_printer_status_response_format_um_extruder(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"active_material\"") != NULL);
    assert(strstr(json, "\"hotend\":{\"id\":\"0.4 mm\"") != NULL);
    assert(deneb_printer_status_response_format_um_extruders(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "[{\"active_material\"") == json);
    const char *guid = "AABBCCDD-0123-4567-89AB-0123456789AB";
    char material[DENEB_PRINTER_MATERIAL_CAP];
    int size = deneb_printer_status_response_format_um_material(
        guid, material, sizeof(material));
    assert(size > 0 && (size_t)size == strlen(material));
    assert(strcmp(material, "{\"GUID\":\"AABBCCDD-0123-4567-89AB-0123456789AB\","
                            "\"guid\":\"AABBCCDD-0123-4567-89AB-0123456789AB\","
                            "\"length_remaining\":-1}") == 0);
    assert(deneb_printer_status_response_format_um_material(
               guid, material, (size_t)size) < 0);
    assert(deneb_printer_status_response_format_um_material(
               guid, material, (size_t)size + 1) == size);
    assert(deneb_printer_status_response_format_um_material(
               "bad\"guid", json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"GUID\":\"\",\"guid\":\"\","
                        "\"length_remaining\":-1}") == 0);
    assert(deneb_printer_status_response_format_um_led(
               35, json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"hue\":0.0,\"saturation\":0.0,"
                        "\"brightness\":35.0}") == 0);
    assert(deneb_printer_status_response_format_um_led_brightness(
               0, json, sizeof(json)) > 0);
    assert(strcmp(json, "0") == 0);
    assert(deneb_printer_status_response_format_um_led(-1, json, sizeof(json)) < 0);
    assert(deneb_printer_status_response_format_um_led_brightness(101, json, sizeof(json)) < 0);
    assert(deneb_printer_status_response_format_um_led_hue(
               json, sizeof(json)) > 0);
    assert(strcmp(json, "0") == 0);
    assert(deneb_printer_status_response_format_um_led_saturation(
               json, sizeof(json)) > 0);
    assert(strcmp(json, "0") == 0);
    assert(deneb_printer_status_response_format_um_ambient(
               json, sizeof(json)) > 0);
    assert(strcmp(json, "{\"current\":0.0}") == 0);
    status.topcap_present = 1;
    assert(deneb_printer_status_response_format_um_airmanager(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"status\":\"connected\"") != NULL);
    assert(strstr(json, "\"temperature\":{\"current\":33.2}") != NULL);
    status.topcap_present = 0;
    assert(deneb_printer_status_response_format_um_airmanager(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"status\":\"not_connected\"") != NULL);

    status.filename = "";
    status.status_label = "idle\"quoted";
    assert(deneb_printer_status_response_format_status(
               &status, json, sizeof(json)) > 0);
    assert(strcmp(json, "\"idle\\\"quoted\"") == 0);
    assert(deneb_printer_status_response_format_um_root(
               &status, json, sizeof(json)) > 0);
    assert(strstr(json, "\"status\":\"idle\\\"quoted\"") != NULL);

    assert(deneb_printer_status_response_format_um_root(
               NULL, json, sizeof(json)) != 0);
}

static void test_json_field_helpers(void)
{
    const char *json =
        "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
        "\"Ttot\":120,\"headTset\":210.5,\"escaped\":\"cube\\\"name\"}";
    char value[64];

    assert(deneb_json_get_value(json, "file", value, sizeof(value)) == 0);
    assert(strcmp(value, "/home/3D/cube.gcode") == 0);
    assert(deneb_json_get_value(json, "escaped", value, sizeof(value)) == 0);
    assert(strcmp(value, "cube\"name") == 0);
    assert(deneb_json_get_int(json, "Ttot", 0) == 120);
    assert(deneb_json_get_float(json, "headTset", 0.0f) > 210.4f);
    assert(deneb_json_field_present(json, "req"));
    assert(!deneb_json_field_present(json, "missing"));
    {
        float parsed = 0.0f;
        int flag = 0;
        assert(deneb_json_get_float_value(json, "headTset", &parsed) == 0);
        assert(parsed > 210.4f);
        assert(deneb_json_get_float_value("{\"x\":\"bad\"}", "x", &parsed) != 0);
        assert(deneb_json_get_int_value("{\"deneb_tracker\":42}",
                                        "deneb_tracker", &flag) == 0);
        assert(flag == 42);
        assert(deneb_json_get_int_value("{\"deneb_tracker\":\"42x\"}",
                                        "deneb_tracker", &flag) != 0);
        assert(deneb_json_get_bool_value("{\"auth_required\":true}",
                                         "auth_required", &flag) == 0);
        assert(flag == 1);
        assert(deneb_json_get_bool_value("{\"auth_required\":false}",
                                         "auth_required", &flag) == 0);
        assert(flag == 0);
        assert(deneb_json_get_bool_value("{\"auth_required\":\"later\"}",
                                         "auth_required", &flag) != 0);
        assert(deneb_json_get_truthy_value("{\"topcapIsPresent\":\"yes\"}",
                                           "topcapIsPresent", &flag) == 0);
        assert(flag == 1);
        assert(deneb_json_get_truthy_value("{\"topcapIsPresent\":\"t\"}",
                                           "topcapIsPresent", &flag) == 0);
        assert(flag == 1);
        assert(deneb_json_get_truthy_value("{\"topcapIsPresent\":1}",
                                           "topcapIsPresent", &flag) == 0);
        assert(flag == 1);
        assert(deneb_json_get_truthy_value("{\"topcapIsPresent\":\"no\"}",
                                           "topcapIsPresent", &flag) == 0);
        assert(flag == 0);
    }
    assert(deneb_json_get_value(json, "missing", value, sizeof(value)) != 0);
    assert(deneb_json_get_int(json, "missing", 7) == 7);
}

static void test_status_payload_filename_resolution(void)
{
    deneb_status_payload_t payload;
    deneb_status_filename_context_t curr = {0};
    deneb_status_filename_context_t prev = {0};
    char retained[128] = "";
    char out[128] = "";

    assert(deneb_status_payload_parse(
        "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
        "\"Ttot\":120,\"Tleft\":90}",
        &payload) == 0);
    curr = deneb_status_filename_context_from_fields(
        payload.req, "", payload.uuid, payload.time_total, payload.time_left,
        payload.bed_temp_set, payload.nozzle_temp_set, payload.is_printing,
        payload.is_paused);
    assert(curr.req == payload.req);
    assert(curr.filename && curr.filename[0] == '\0');
    assert(curr.time_total == 120);
    assert(curr.time_left == 90);
    assert(deneb_status_filename_context_from_fields(
               NULL, NULL, NULL, 0, 0, 0.0f, 0.0f, 0, 0).req == NULL);
    deneb_status_payload_resolve_filename(&payload, &curr, &prev,
                                          retained, sizeof(retained),
                                          out, sizeof(out));
    assert(strcmp(out, "cube.gcode") == 0);
    assert(strcmp(retained, "cube.gcode") == 0);

    assert(deneb_status_payload_parse(
        "{\"file\":\"/home/cygnus/marlindriver/gcode/"
        DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD
        "\",\"req\":\"PREHEATING\",\"headTset\":200,\"bedTset\":60}",
        &payload) == 0);
    prev.req = DENEB_COMMAND_VERB_JOB;
    prev.filename = "cube.gcode";
    prev.uuid = "";
    prev.time_total = 120;
    prev.time_left = 90;
    prev.is_printing = 1;
    curr = deneb_status_filename_context_from_fields(
        payload.req, "", payload.uuid, payload.time_total, payload.time_left,
        payload.bed_temp_set, payload.nozzle_temp_set, payload.is_printing,
        payload.is_paused);
    deneb_status_payload_resolve_filename(&payload, &curr, &prev,
                                          retained, sizeof(retained),
                                          out, sizeof(out));
    assert(strcmp(out, "cube.gcode") == 0);

    out[0] = '\0';
    deneb_status_payload_resolve_filename_value(
        "/home/cygnus/marlindriver/gcode/"
        DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD,
        1, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "cube.gcode") == 0);

    assert(deneb_status_payload_parse(
        "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"ABORT\"}",
        &payload) == 0);
    curr = deneb_status_filename_context_from_fields(
        payload.req, "cube.gcode", "", 120, 90, 0.0f, 0.0f, 0, 0);
    deneb_status_payload_resolve_filename(&payload, &curr, &prev,
                                          retained, sizeof(retained),
                                          out, sizeof(out));
    assert(out[0] == '\0');
    assert(retained[0] == '\0');

    /* A report after the end cannot bring the name back. */
    prev = curr;
    deneb_status_payload_resolve_filename(&payload, &curr, &prev,
                                          retained, sizeof(retained),
                                          out, sizeof(out));
    assert(out[0] == '\0');
}

static void test_media_filename(void)
{
    deneb_backend_status_state_t state = {0};
    char retained[128] = "";
    assert(!deneb_status_state_apply_json(&state, NULL,
        "{\"file\":\"" DENEB_PRINT_JOB_USB_SCAN_DIR "/Lenses/Macro Lens.GCODE\","
        "\"source\":\"USB\",\"denebActive\":true,\"req\":\"PREPARE\",\"headTset\":210}",
        retained, sizeof(retained), NULL, 1));
    assert(!strcmp(state.filename, "Macro Lens.GCODE"));
    assert(state.is_printing && state.time_total == 0);
    assert(deneb_status_state_has_print_name(&state, NULL));
    deneb_print_context_flags_t flags = deneb_status_state_context_flags(
        &state, deneb_status_state_has_print_name(&state, state.filename));
    assert(deneb_print_display_state_with_req(
        state.connected, state.has_error, state.is_paused, state.is_printing, 0,
        flags.has_preparing_context, state.time_total, state.current_req) ==
        DENEB_PRINT_DISPLAY_STATE_PREPARING);

    deneb_backend_status_state_t prev = state;
    state.filename[0] = '\0';
    assert(deneb_status_state_has_print_name(&state, prev.filename));
    assert(!deneb_status_state_has_print_name(&state, "/internal/unknown_macro.gcode"));
    state.has_native_active = false;
    assert(!deneb_status_state_has_print_name(&state, DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD));
    assert(!deneb_status_state_has_print_name(&state, prev.filename));

    /* The panel can recover the previous name without a retained buffer. */
    assert(!deneb_status_state_apply_json(&state, &prev,
        "{\"source\":\"USB\",\"denebActive\":true}", NULL, 0, NULL, 2));
    assert(!strcmp(state.filename, prev.filename));
    assert(!deneb_status_state_apply_json(&state, &prev,
        "{\"file\":\"None\",\"source\":\"USB\",\"denebActive\":true}", NULL, 0, NULL, 3));
    assert(!strcmp(state.filename, prev.filename));

    const char *reports[] = {
        "{\"file\":\"unknown_macro.gcode\",\"source\":\"USB\",\"req\":\"PREHEATING\"}",
        "{\"file\":\"" DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD "\",\"source\":\"USB\",\"req\":\"PREHEATING\"}",
        "{\"file\":\"/home/cygnus/marlindriver/gcode/internal_macro.gcode\","
        "\"source\":\"USB\",\"denebActive\":true}"
    };
    for (size_t i = 0; i < sizeof(reports) / sizeof(*reports); ++i) {
        assert(!deneb_status_state_apply_json(&state, NULL, reports[i],
            retained, sizeof(retained), NULL, 1));
        assert(!strcmp(state.filename, "Macro Lens.GCODE"));
    }

    /* An upload names its owner as the source. */
    assert(!deneb_status_state_apply_json(&state, NULL,
        "{\"file\":\"another_macro.gcode\",\"source\":\"operator@workstation\",\"denebActive\":true}",
        retained, sizeof(retained), NULL, 1));
    assert(!strcmp(state.filename, "another_macro.gcode"));
}

static void test_status_payload_pending_file_opens(void)
{
    deneb_status_filename_context_t curr = {0};
    deneb_status_filename_context_t prev = {0};
    deneb_pending_job_t pending;
    struct inotify_event event;
    char retained[128] = "";
    char out[128];

    deneb_pending_job_init(&pending, "/home/3D/first.gcode");
    pending.tracker = 42;
    pending.material_change_required = 1;
    assert(deneb_pending_job_write_default(&pending) == 0);

    int monitor = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    assert(monitor >= 0);
    /* The close separates successive opens so inotify cannot coalesce them. */
    assert(inotify_add_watch(monitor, DENEB_PENDING_JOB_PATH,
                             IN_OPEN | IN_CLOSE_NOWRITE) >= 0);

    deneb_status_payload_resolve_filename_value(
        "/home/3D/printing.gcode", 1, &curr, &prev,
        retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "printing.gcode") == 0);
    assert(read(monitor, &event, sizeof(event)) == -1 && errno == EAGAIN);

    retained[0] = '\0';
    deneb_status_payload_resolve_filename_value(
        NULL, 0, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(out[0] == '\0');
    assert(read(monitor, &event, sizeof(event)) == -1 && errno == EAGAIN);

    curr.req = DENEB_PRINT_REQ_PREPARE;
    prev.filename = "previous.gcode";
    snprintf(retained, sizeof(retained), "%s", "retained.gcode");
    deneb_status_payload_resolve_filename_value(
        DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD, 1, &curr, &prev,
        retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "first.gcode") == 0);
    assert(strcmp(retained, "retained.gcode") == 0);
    assert(read(monitor, &event, sizeof(event)) == (ssize_t)sizeof(event));
    assert(event.mask == IN_OPEN);
    assert(read(monitor, &event, sizeof(event)) == (ssize_t)sizeof(event));
    assert(event.mask == IN_CLOSE_NOWRITE);
    assert(read(monitor, &event, sizeof(event)) == -1 && errno == EAGAIN);
    assert(close(monitor) == 0);

    deneb_status_payload_resolve_filename_value(
        "Macro Lens.GCODE", 1, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "first.gcode") == 0);
    assert(strcmp(retained, "retained.gcode") == 0);

    deneb_pending_job_init(&pending, "/home/3D/replacement.gcode");
    pending.tracker = 43;
    assert(deneb_pending_job_write_default(&pending) == 0);
    deneb_status_payload_resolve_filename_value(
        NULL, 0, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "replacement.gcode") == 0);
    assert(deneb_pending_job_file_clear_default() == 0);

    deneb_status_payload_resolve_filename_value(
        NULL, 0, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "retained.gcode") == 0);
    retained[0] = '\0';
    deneb_status_payload_resolve_filename_value(
        NULL, 0, &curr, &prev, retained, sizeof(retained), out, sizeof(out));
    assert(strcmp(out, "previous.gcode") == 0);
}

static void test_gcode_command_helpers(void)
{
    char value[96];

    assert(strcmp(DENEB_GCODE_RELATIVE_MODE, "G91") == 0);
    assert(strcmp(DENEB_GCODE_ABSOLUTE_MODE, "G90") == 0);
    assert(strcmp(DENEB_GCODE_HOME_Z, "G28 Z") == 0);
    assert(strcmp(DENEB_GCODE_FAN_OFF, "M106 S0") == 0);
    assert(strcmp(DENEB_GCODE_RESET_EXTRUDER, "G92 E0") == 0);
    assert(strcmp(DENEB_GCODE_STOP_MATERIAL, "M401") == 0);
    assert(DENEB_GCODE_MAX_JOG_DISTANCE_MM == 50.0f);
    assert(deneb_gcode_normalize_motion_axis('x') == 'X');
    assert(deneb_gcode_axis_is_motion_axis('z'));
    assert(!deneb_gcode_axis_is_motion_axis('e'));
    assert(deneb_gcode_valid_jog_distance(1.0f));
    assert(deneb_gcode_valid_jog_distance(-50.0f));
    assert(!deneb_gcode_valid_jog_distance(0.5f));
    assert(!deneb_gcode_valid_jog_distance(51.0f));
    assert(!deneb_gcode_valid_jog_distance(1.5f));
    assert(deneb_gcode_valid_position_value('x', DENEB_GCODE_MAX_POSITION_X_MM));
    assert(!deneb_gcode_valid_position_value('X', DENEB_GCODE_MAX_POSITION_X_MM + 1.0f));
    assert(deneb_gcode_valid_position_value('Y', DENEB_GCODE_MAX_POSITION_Y_MM));
    assert(deneb_gcode_valid_position_value('Z', DENEB_GCODE_MAX_POSITION_Z_MM));
    assert(!deneb_gcode_valid_position_value('E', 1.0f));
    assert(deneb_gcode_valid_move_speed(DENEB_GCODE_DEFAULT_MOVE_SPEED_MM_S));
    assert(!deneb_gcode_valid_move_speed(0.0f));
    assert(!deneb_gcode_valid_move_speed(0.000001f)); /* F0 */
    assert(deneb_gcode_valid_move_speed(0.0001f));
    assert(!deneb_gcode_valid_move_speed(DENEB_GCODE_MAX_MOVE_SPEED_MM_S + 1.0f));
    assert(DENEB_GCODE_MAX_NOZZLE_TEMP_C == 260.0f);
    assert(DENEB_GCODE_MAX_BED_TEMP_C == 110.0f);

    assert(deneb_gcode_format_jog('X', 10.0f, value, sizeof(value)) == 0);
    assert(strcmp(value, "G1 X10 F3000") == 0);
    assert(deneb_gcode_format_jog('Y', -1.0f, value, sizeof(value)) == 0);
    assert(strcmp(value, "G1 Y-1 F3000") == 0);
    assert(deneb_gcode_format_jog('E', 1.0f, value, sizeof(value)) != 0);
    {
        deneb_gcode_jog_sequence_t seq;
        assert(deneb_gcode_build_jog_sequence('x', 5.0f, &seq) == 0);
        assert(strcmp(seq.lines[0], DENEB_GCODE_RELATIVE_MODE) == 0);
        assert(strcmp(seq.lines[1], "G1 X5 F3000") == 0);
        assert(strcmp(seq.lines[2], DENEB_GCODE_ABSOLUTE_MODE) == 0);
        assert(deneb_gcode_build_jog_sequence('E', 5.0f, &seq) != 0);
        assert(deneb_gcode_build_jog_sequence('X', 5.0f, NULL) != 0);
    }
    assert(deneb_gcode_format_extrude(360.0f, 60.0f, value,
                                      sizeof(value)) == 0);
    assert(strcmp(value, "G1 E360 F60") == 0);
    assert(deneb_gcode_format_extrude(-360.0f, 300.0f, value,
                                      sizeof(value)) == 0);
    assert(strcmp(value, "G1 E-360 F300") == 0);
    {
        deneb_gcode_material_move_sequence_t seq;
        assert(DENEB_GCODE_MATERIAL_UNLOAD_DISTANCE_MM == 360.0f);
        assert(DENEB_GCODE_MATERIAL_LOAD_FEEDRATE_MM_MIN == 60.0f);
        assert(DENEB_GCODE_MATERIAL_UNLOAD_FEEDRATE_MM_MIN == 300.0f);
        assert(DENEB_GCODE_MATERIAL_MOVE_MARGIN_MS == 2000U);
        assert(deneb_gcode_build_material_move_sequence(0, 1, &seq) == 0);
        assert(strcmp(seq.lines[0], DENEB_GCODE_RESET_EXTRUDER) == 0);
        assert(strcmp(seq.lines[1], "G1 E180 F60") == 0);
        assert(seq.duration_ms == 182000U);
        assert(deneb_gcode_build_material_move_sequence(1, 2, &seq) == 0);
        assert(strcmp(seq.lines[0], DENEB_GCODE_RESET_EXTRUDER) == 0);
        assert(strcmp(seq.lines[1], "G1 E-360 F300") == 0);
        assert(seq.duration_ms == 74000U);
        assert(deneb_gcode_build_material_move_sequence(0, 1, NULL) != 0);
    }

    assert(deneb_gcode_format_absolute_position(1, 12.0f, 1, 34.5f,
                                                0, 0.0f, 150.0f,
                                                value, sizeof(value)) == 0);
    assert(strcmp(value, "G1 X12 Y34.5 F9000") == 0);
    assert(deneb_gcode_format_absolute_position(0, 0.0f, 0, 0.0f,
                                                0, 0.0f, 150.0f,
                                                value, sizeof(value)) != 0);
    /* Steps of 0.001 mm, as short as they can be, and never an exponent. */
    static const struct { float value; const char *text; } numbers[] = {
        {105.25f, "105.25"}, {123.456f, "123.456"}, {200, "200"}, {-100.004f, "-100.004"},
        {0.001f, "0.001"}, {0.00001f, "0"}, {-0.0001f, "0"}, {-0.0f, "0"}, {99.9999f, "100"},
        {1e6f, "1000000"}
    };
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        char want[64];
        float n = numbers[i].value;
        snprintf(want, sizeof(want), "G1 X%s F3000", numbers[i].text);
        assert(!deneb_gcode_format_jog('X', n, value, sizeof(value)) && !strcmp(value, want));
        snprintf(want, sizeof(want), "G1 E%s F%s", numbers[i].text, numbers[i].text);
        assert(!deneb_gcode_format_extrude(n, n, value, sizeof(value)) && !strcmp(value, want));
        assert(deneb_gcode_format_extrude(n, n, value, strlen(want)) != 0);
        snprintf(want, sizeof(want), "G1 X%s Y%s Z%s F750", numbers[i].text, numbers[i].text,
                 numbers[i].text);
        assert(!deneb_gcode_format_absolute_position(1, n, 1, n, 1, n, 12.5f, value,
                                                     sizeof(value)) && !strcmp(value, want));
    }
    assert(deneb_gcode_format_jog('X', NAN, value, sizeof(value)) != 0);
    assert(deneb_gcode_format_jog('X', INFINITY, value, sizeof(value)) != 0);
    {
        deneb_gcode_motion_plan_t plan;

        assert(deneb_gcode_plan_motion_from_json(
                   "{\"axis\":\"x\",\"distance\":5}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_OK);
        assert(plan.kind == DENEB_GCODE_MOTION_PLAN_JOG);
        assert(strcmp(plan.jog.lines[0], DENEB_GCODE_RELATIVE_MODE) == 0);
        assert(strcmp(plan.jog.lines[1], "G1 X5 F3000") == 0);
        assert(strcmp(plan.jog.lines[2], DENEB_GCODE_ABSOLUTE_MODE) == 0);

        assert(deneb_gcode_plan_motion_from_json(
                   "{\"x\":12,\"y\":34.5,\"speed\":150}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_OK);
        assert(plan.kind == DENEB_GCODE_MOTION_PLAN_ABSOLUTE_POSITION);
        assert(strcmp(plan.absolute_lines[0], DENEB_GCODE_ABSOLUTE_MODE) == 0);
        assert(strcmp(plan.absolute_lines[1], "G1 X12 Y34.5 F9000") == 0);

        assert(deneb_gcode_plan_motion_from_json(
                   "{\"axis\":\"E\",\"distance\":5}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_JOG_SHAPE);
        assert(deneb_gcode_plan_motion_from_json(
                   "{\"axis\":\"X\",\"distance\":1.5}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_JOG_DISTANCE);
        assert(deneb_gcode_plan_motion_from_json(
                   "{\"x\":\"bad\"}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_X);
        assert(deneb_gcode_plan_motion_from_json(
                   "{\"x\":999}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_VOLUME);
        assert(deneb_gcode_plan_motion_from_json(
                   "{\"x\":1,\"speed\":0}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_SPEED);
        assert(deneb_gcode_plan_motion_from_json("{}", &plan) ==
               DENEB_GCODE_MOTION_PLAN_ERR_EXPECTED);
        assert(deneb_gcode_plan_motion_from_json("{\"x\":1}", NULL) ==
               DENEB_GCODE_MOTION_PLAN_ERR_EXPECTED);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_JOG_SHAPE),
                      "{\"message\":\"Expected {\\\"axis\\\":\\\"X|Y|Z\\\",\\\"distance\\\":number}\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_JOG_DISTANCE),
                      "{\"message\":\"Distance must be a whole number from 1 to 50 mm\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_X),
                      "{\"message\":\"Invalid x position\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_Y),
                      "{\"message\":\"Invalid y position\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_Z),
                      "{\"message\":\"Invalid z position\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_VOLUME),
                      "{\"message\":\"Position is outside the printable volume\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_SPEED),
                      "{\"message\":\"Invalid movement speed\"}") == 0);
        assert(strcmp(deneb_gcode_motion_plan_error_response(
                          DENEB_GCODE_MOTION_PLAN_ERR_EXPECTED),
                      "{\"message\":\"Expected jog {\\\"axis\\\":\\\"X|Y|Z\\\",\\\"distance\\\":number} or position {\\\"x\\\":number,\\\"y\\\":number,\\\"z\\\":number}\"}") == 0);
    }

    assert(deneb_gcode_format_nozzle_target(210.0f, value, sizeof(value)) == 0);
    assert(strcmp(value, "M104 S210") == 0);
    assert(deneb_gcode_format_bed_target(60.0f, value, sizeof(value)) == 0);
    assert(strcmp(value, "M140 S60") == 0);
    assert(deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_NOZZLE,
                                            205.0f, value,
                                            sizeof(value)) == 0);
    assert(strcmp(value, "M104 S205") == 0);
    assert(deneb_gcode_format_heater_target(DENEB_GCODE_HEATER_BED,
                                            55.0f, value,
                                            sizeof(value)) == 0);
    assert(strcmp(value, "M140 S55") == 0);
    assert(deneb_gcode_format_heater_target((deneb_gcode_heater_t)99,
                                            55.0f, value,
                                            sizeof(value)) != 0);
    {
        float temp = -1.0f;

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_NOZZLE, "{\"temperature\":215}",
                   &temp, value, sizeof(value)) == 0);
        assert(temp == 215.0f);
        assert(strcmp(value, "M104 S215") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{\"target\":40}",
                   &temp, value, sizeof(value)) == 0);
        assert(temp == 40.0f);
        assert(strcmp(value, "M140 S40") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_NOZZLE, "{\"temperature\":999}",
                   &temp, value, sizeof(value)) == 0);
        assert(temp == DENEB_GCODE_MAX_NOZZLE_TEMP_C);
        assert(strcmp(value, "M104 S260") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{\"target\":999}",
                   &temp, value, sizeof(value)) == 0);
        assert(temp == DENEB_GCODE_MAX_BED_TEMP_C);
        assert(strcmp(value, "M140 S110") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{\"temperature\":-10}",
                   &temp, value, sizeof(value)) == 0);
        assert(temp == 0.0f);
        assert(strcmp(value, "M140 S0") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{}", &temp, value,
                   sizeof(value)) == 0);
        assert(temp == 0.0f);
        assert(strcmp(value, "M140 S0") == 0);

        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{\"temperature\":\"hot\"}",
                   &temp, value, sizeof(value)) != 0);
        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_BED, "{\"target\":\"hot\"}",
                   &temp, value, sizeof(value)) != 0);
        assert(deneb_gcode_plan_temperature_target_from_json(
                   (deneb_gcode_heater_t)99, "{\"temperature\":1}",
                   &temp, value, sizeof(value)) != 0);
        assert(deneb_gcode_plan_temperature_target_from_json(
                   DENEB_GCODE_HEATER_NOZZLE, "{\"temperature\":1}",
                   NULL, value, sizeof(value)) != 0);
        assert(strcmp(deneb_gcode_temperature_target_error_response(),
                      "{\"message\":\"Invalid temperature\"}") == 0);
    }
    assert(deneb_gcode_format_nozzle_off(value, sizeof(value)) == 0);
    assert(strcmp(value, "M104 S0") == 0);
    assert(deneb_gcode_format_bed_off(value, sizeof(value)) == 0);
    assert(strcmp(value, "M140 S0") == 0);
    {
        deneb_gcode_cooldown_sequence_t seq;
        assert(deneb_gcode_build_cooldown_sequence(&seq) == 0);
        assert(strcmp(seq.lines[0], "M104 S0") == 0);
        assert(strcmp(seq.lines[1], "M140 S0") == 0);
        assert(strcmp(seq.lines[2], DENEB_GCODE_FAN_OFF) == 0);
        assert(deneb_gcode_build_cooldown_sequence(NULL) != 0);
    }
    assert(deneb_gcode_frame_light_brightness_to_pwm(-5) == 0);
    assert(deneb_gcode_frame_light_brightness_to_pwm(100) == 255);
    assert(deneb_gcode_frame_light_brightness_to_pwm(50) == 128);
    assert(deneb_gcode_format_frame_light(50, value, sizeof(value)) == 0);
    assert(strcmp(value, "M142 w128") == 0);
    assert(deneb_gcode_format_frame_light(150, value, sizeof(value)) == 0);
    assert(strcmp(value, "M142 w255") == 0);
    assert(DENEB_GCODE_AIR_MANAGER_FAN_MAX_PWM == 255);
    assert(deneb_gcode_format_air_manager_fan(1, value, sizeof(value)) == 0);
    assert(strcmp(value, "M12030 S255") == 0);
    assert(deneb_gcode_format_air_manager_fan(0, value, sizeof(value)) == 0);
    assert(strcmp(value, "M12030 S0") == 0);
    assert(deneb_gcode_format_air_manager_fan(1, NULL, 0) != 0);
}

static void test_frame_light_helpers(void)
{
    deneb_frame_light_state_t state;
    char command[320];

    assert(DENEB_FRAME_LIGHT_DEFAULT_BRIGHTNESS == 100);
    assert(strcmp(DENEB_FRAME_LIGHT_LEGACY_UCI_KEY,
                  "ultimaker.option.framelight") == 0);
    assert(strcmp(DENEB_FRAME_LIGHT_ENABLED_UCI_KEY,
                  "deneb.frame_light.enabled") == 0);
    assert(strcmp(DENEB_FRAME_LIGHT_BRIGHTNESS_UCI_KEY,
                  "deneb.frame_light.brightness") == 0);

    assert(deneb_frame_light_clamp_brightness(-1) == 0);
    assert(deneb_frame_light_clamp_brightness(101) == 100);
    assert(deneb_frame_light_clamp_brightness(42) == 42);

    deneb_frame_light_state_init(&state);
    assert(state.enabled && deneb_frame_light_output_brightness(&state) == 100);

    /* Nothing saved means on. A saved off stays off. */
    state = (deneb_frame_light_state_t){0};
    deneb_frame_light_state_from_values(-1, -1, -1, &state);
    assert(state.enabled && deneb_frame_light_output_brightness(&state) == 100);
    deneb_frame_light_state_from_values(-1, 60, 0, &state);
    assert(!state.enabled && deneb_frame_light_output_brightness(&state) == 0);
    deneb_frame_light_state_from_values(0, -1, -1, &state);
    assert(!state.enabled && deneb_frame_light_output_brightness(&state) == 0);

    deneb_frame_light_state_from_values(75, -1, -1, &state);
    assert(state.enabled);
    assert(state.brightness == 75);
    assert(deneb_frame_light_output_brightness(&state) == 75);

    deneb_frame_light_state_from_values(75, 40, 0, &state);
    assert(!state.enabled);
    assert(state.brightness == 40);
    assert(deneb_frame_light_output_brightness(&state) == 0);

    deneb_frame_light_state_from_values(-1, 0, 1, &state);
    assert(state.enabled);
    assert(state.brightness == DENEB_FRAME_LIGHT_DEFAULT_BRIGHTNESS);
    assert(deneb_frame_light_format_save_command(&state, command,
                                                 sizeof(command)) == 0);
    assert(strstr(command, "deneb.frame_light.enabled='1'") != NULL);
    assert(strstr(command, "deneb.frame_light.brightness='100'") != NULL);
#ifdef DENEB_IMAGE_STORAGE
    assert(!strstr(command, "ultimaker") && strstr(command, "&& uci -q commit deneb"));
#else
    assert(strstr(command, "ultimaker.option.framelight='100'") != NULL);
#endif

    state.enabled = 0;
    state.brightness = 37;
    assert(deneb_frame_light_format_save_command(&state, command,
                                                 sizeof(command)) == 0);
    assert(strstr(command, "deneb.frame_light.enabled='0'") != NULL);
    assert(strstr(command, "deneb.frame_light.brightness='37'") != NULL);
#ifdef DENEB_IMAGE_STORAGE
    assert(!strstr(command, "ultimaker") && strstr(command, "&& uci -q commit deneb"));
#else
    assert(strstr(command, "ultimaker.option.framelight='0'") != NULL);
#endif
    assert(deneb_frame_light_format_save_command(&state, command, 8) != 0);
}

static void test_diagnostics_export_helpers(void)
{
    deneb_backend_status_state_t state = {
        .connected = true, .is_printing = true, .has_error = true,
        .nozzle_temp_cur = 24.25f, .bed_temp_cur = -1.25f,
        .topcap_present = true, .topcap_temp_cur = 23,
        .flow_sent = 7, .flow_ack = 4, .flow_resend = 2, .flow_reject = 1,
        .filename = "../../private", .source = "private", .uuid = "private",
        .cloud_job_id = "private", .firmware = "Apr  4 2022 13:13:25", .machine_type = "UM2C",
        .pcb_id = 4, .pcb_id_valid = true, .error_key = "thermal_fault",
        .error_category = "private", .error_detail = "Error:HEATER_ERROR:0",
        .flow_last_response = "private\n\"extra\":1", .current_req = "private"
    };
    const deneb_diagnostics_facts_t facts = {
        .version = "v1.2-3-gabc", .time = "2026-12-24T07:26:21+0000", .uptime_s = 4242
    };
    const char expected[] =
        "{\"schema\":2,\"deneb\":\"v1.2-3-gabc\",\"time\":\"2026-12-24T07:26:21+0000\","
        "\"uptime_s\":4242,\"connected\":1,\n"
        "\"controller\":\"Apr  4 2022 13:13:25\",\"machine\":\"UM2C\",\"pcb\":4,\n"
        "\"printing\":1,\"paused\":0,\"fault\":1,"
        "\"air_manager\":1,\"nozzle_deci_c\":243,\"bed_deci_c\":-13,\"volume_deci_c\":230,"
        "\"sent\":7,\"ack\":4,\"resend\":2,\"reject\":1,\n"
        "\"last_fault\":{\"time\":null,\"key\":\"thermal_fault\",\"code\":\"ER202\","
        "\"text\":\"Error:HEATER_ERROR:0\"},\n\"log\":null}\n";
    static char buffer[DENEB_DIAGNOSTICS_SUMMARY_SIZE];
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) == (int)strlen(expected));
    assert(!strcmp(buffer, expected));
    assert(deneb_diagnostics_summary(&state, &facts, buffer, strlen(expected)) < 0 && !buffer[0]);
    assert(deneb_diagnostics_summary(NULL, &facts, buffer, sizeof(buffer)) < 0);
    assert(deneb_diagnostics_summary(&state, NULL, buffer, sizeof(buffer)) < 0);
    assert(deneb_diagnostics_summary(&state, &facts, NULL, sizeof(buffer)) < 0);

    char path[] = "./diag-usb-XXXXXX";
    assert(mkdtemp(path));
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(dir >= 0);
    const int length = (int)strlen(expected);
    assert(deneb_diagnostics_write_at(AT_FDCWD, expected, length) == DENEB_EXPORT_FAILED);
    assert(deneb_diagnostics_write_at(dir, NULL, length) == DENEB_EXPORT_FAILED);
    assert(!symlinkat("other-file", dir, DENEB_DIAGNOSTICS_FILENAME));
    assert(deneb_diagnostics_write_at(dir, expected, length) == DENEB_EXPORT_EXISTS);
    assert(faccessat(dir, "other-file", F_OK, 0) < 0 && errno == ENOENT);
    assert(!unlinkat(dir, DENEB_DIAGNOSTICS_FILENAME, 0));

    /* A replacement directory at the original path cannot redirect the file. */
    char moved[64];
    snprintf(moved, sizeof(moved), "%s-moved", path);
    assert(!rename(path, moved) && !mkdir(path, 0700));
    assert(deneb_diagnostics_write_at(dir, expected, length) == DENEB_EXPORT_SAVED);
    assert(!rmdir(path)); /* still empty */
    assert(deneb_diagnostics_write_at(dir, "{}\n", 3) == DENEB_EXPORT_EXISTS);
    int fd = openat(dir, DENEB_DIAGNOSTICS_FILENAME, O_RDONLY | O_NOFOLLOW);
    struct stat file;
    assert(fd >= 0 && !fstat(fd, &file) && !(file.st_mode & 077));
    assert(read(fd, buffer, sizeof(buffer)) == (ssize_t)strlen(expected));
    assert(!memcmp(buffer, expected, strlen(expected)));
    assert(!close(fd) && !unlinkat(dir, DENEB_DIAGNOSTICS_FILENAME, 0));
    assert(!close(dir) && !rmdir(moved));

    /* Without the print service nothing cached is presented as current. */
    state.connected = false;
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0);
    assert(!strcmp(buffer, "{\"schema\":2,\"deneb\":\"v1.2-3-gabc\",\"time\":\"2026-12-24T07:26:21+0000\","
                           "\"uptime_s\":4242,\"connected\":0,\n\"last_fault\":null,\n\"log\":null}\n"));
    state.connected = true;
    state.nozzle_temp_missing = true;
    state.bed_temp_cur = NAN;
    state.topcap_temp_cur = INFINITY;
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0);
    assert(strstr(buffer, "\"nozzle_deci_c\":null,\"bed_deci_c\":null,\"volume_deci_c\":null"));
    state.topcap_present = false;
    state.topcap_temp_cur = 25;
    state.bed_temp_cur = 999999;
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0);
    assert(strstr(buffer, "\"bed_deci_c\":null,\"volume_deci_c\":null"));
}

/* Job, network and account text has no way into the summary. Text from
 * the controller ends before a command that it quotes from a print file. */
static void test_diagnostics_export_redaction_and_bound(void)
{
    static const char *const secrets[] = {
        "192.0.2.10", "2001:db8::10", "02:00:5e:00:53:01", "Example-SSID",
        "SN-TEST-000001", "pw-test-secret", "Bearer tok-test", "Private part.gcode"
    };
    const deneb_diagnostics_facts_t facts = {.version = "v1", .time = "now", .uptime_s = 1};
    deneb_backend_status_state_t state = {
        .firmware = "Apr  4 2022 13:13:25", .machine_type = "UM2C", .error_key = "command_fault"
    };
    char *const fields[] = {
        state.filename, state.source, state.uuid, state.plate_job_uuid, state.cloud_job_id,
        state.job_warning, state.job_material, state.flow_last_response, state.current_req,
        state.error_category
    };
    static char buffer[DENEB_DIAGNOSTICS_SUMMARY_SIZE];
    for (size_t s = 0; s < sizeof(secrets) / sizeof(secrets[0]); s++) {
        for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++)
            snprintf(fields[f], 32, "%s", secrets[s]);
        for (int form = 0; form < 4; form++) {
            static const char *const errors[] = {
                "Error:Unknown command: \"M117 %s\"", "Error:open failed /home/3D/%s",
                "Error:bad line \\%s", "Error:bad line\n%s"
            };
            snprintf(state.error_detail, sizeof(state.error_detail), errors[form], secrets[s]);
            for (int connected = 0; connected < 2; connected++) {
                state.connected = connected;
                int n = deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer));
                assert(n > 0 && (size_t)n < sizeof(buffer) && buffer[n - 1] == '\n');
                assert(!strstr(buffer, secrets[s]) && !strpbrk(buffer, "\\/<>&"));
                assert(!connected == !strstr(buffer, "\"text\":\"Error:"));
            }
        }
    }

    /* The longest log lines and values still fit. */
    static deneb_log_extract_t log;
    log.count = DENEB_LOG_EXTRACT_LINES;
    for (size_t i = 0; i < DENEB_LOG_EXTRACT_LINES; i++)
        memset(log.lines[i], 'a', DENEB_LOG_EXTRACT_LINE_SIZE - 1);
    memset(log.fault_time, '1', sizeof(log.fault_time) - 1);
    memset(log.fault_key, 'k', sizeof(log.fault_key) - 1);
    memset(log.fault_detail, 'd', sizeof(log.fault_detail) - 1);
    memset(state.firmware, 'f', sizeof(state.firmware) - 1);
    memset(state.machine_type, 'm', sizeof(state.machine_type) - 1);
    memset(state.error_key, 'k', sizeof(state.error_key) - 1);
    memset(state.error_detail, 'd', sizeof(state.error_detail) - 1);
    state.error_detail[sizeof(state.error_detail) - 1] = '\0';
    state.flow_sent = state.flow_ack = state.flow_resend = state.flow_reject = INT_MIN;
    char version[256];
    memset(version, 'v', sizeof(version) - 1);
    version[sizeof(version) - 1] = '\0';
    const deneb_diagnostics_facts_t largest = {
        .version = version, .time = "2026-12-24T07:26:21+0000", .uptime_s = LONG_MAX, .log = &log
    };
    int n = deneb_diagnostics_summary(&state, &largest, buffer, sizeof(buffer));
    assert(n > DENEB_LOG_EXTRACT_LINES * DENEB_LOG_EXTRACT_LINE_SIZE);
    assert(strstr(buffer, "\"time\":\"1111111111111111111111111111111\",\"key\":\"kkkk"));
}

static void write_log(int dir, const char *name, const char *text)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    assert(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && !close(fd));
}

#define LOG_STATUS(time, phase, active, line, key, detail) \
    "ts=\"" time "\" event=status component=deneb-printsvc stock.req=\"Printing\" " \
    "stock.file=\"/home/3D/Private \\\"part\\\".gcode\" stock.headTcur=23.1 native.phase=" phase \
    " native.active=" active " native.jobLine=" line " serial.lastFlowResponse=\"o900F5E\" " \
    "native.errorKey=\"" key "\" native.errorDetail=\"" detail "\" \n"

static void test_diagnostics_log_extract(void)
{
    static const char previous[] = DENEB_SD_LOG_NAME DENEB_DIAG_PREVIOUS_SUFFIX;
    static const char fault[] = "Error:HEATER_ERROR:0";
    static deneb_log_extract_t log;
    char path[] = "./diag-log-XXXXXX";
    assert(mkdtemp(path));
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(dir >= 0 && !deneb_log_extract(dir, &log));

    /* A file that is not ours is never read, not even through a link. */
    write_log(dir, DENEB_SD_LOG_NAME, LOG_STATUS("t1", "idle", "0", "0", "none", ""));
    assert(!deneb_log_extract(dir, &log));
    write_log(dir, "other", DENEB_SD_LOG_HEADER);
    assert(!symlinkat("other", dir, previous) && !deneb_log_extract(dir, &log));
    assert(!unlinkat(dir, previous, 0) && !unlinkat(dir, "other", 0));

    /* The fault began in the older file. Its repeats are left out, as are
     * unlisted fields, broken lines and one that is still being written. */
    char text[4096];
    snprintf(text, sizeof(text), "%s%s%s%s%s", DENEB_SD_LOG_HEADER,
             LOG_STATUS("t1", "printing", "1", "41", "none", ""),
             LOG_STATUS("t2", "printing", "1", "42", "none", ""),
             LOG_STATUS("t3", "error", "0", "42", "thermal_fault", "Error:HEATER_ERROR:0"),
             LOG_STATUS("t4", "error", "0", "42", "thermal_fault", "Error:HEATER_ERROR:0"));
    write_log(dir, previous, text);
    snprintf(text, sizeof(text), "%s%s%s%s%s%s", DENEB_SD_LOG_HEADER,
             "ts=\"t5\" event=command component=deneb-printsvc command.verb=\"MACRO\" "
             "command.file=\"Private.gcode\" command.macro=\"/etc/private.gcode\" "
             "command.gcodeCount=0 result=ok rc=0 latencyMs=3\n",
             LOG_STATUS("t6", "error", "0", "42", "thermal_fault", "Error:HEATER_ERROR:0"),
             "event=storage_probe component=deneb-printsvc\n",
             "ts=\"t7\" event=status stock.req=\"Private\n",
             "ts=\"t8\" event=log_close comp");
    write_log(dir, DENEB_SD_LOG_NAME, text);
    assert(deneb_log_extract(dir, &log) && log.count == 4);
    assert(!strcmp(deneb_log_extract_line(&log, 0), "t1 status stock.req=Printing stock.headTcur=23.1 "
        "native.phase=printing native.active=1 native.jobLine=41 native.errorKey=none native.errorDetail="));
    assert(strstr(deneb_log_extract_line(&log, 1), "native.jobLine=42"));
    assert(strstr(deneb_log_extract_line(&log, 2), "native.errorDetail=Error:HEATER_ERROR:0"));
    assert(!strcmp(deneb_log_extract_line(&log, 3),
                   "t5 command command.verb=MACRO command.gcodeCount=0 result=ok rc=0 latencyMs=3"));
    assert(!strcmp(log.fault_time, "t3") && !strcmp(log.fault_key, "thermal_fault") &&
           !strcmp(log.fault_detail, fault));

    /* The status gives the current fault, and the log the time it began. */
    static char buffer[DENEB_DIAGNOSTICS_SUMMARY_SIZE];
    const deneb_diagnostics_facts_t facts = {.version = "v1", .time = "t9", .log = &log};
    deneb_backend_status_state_t state = {
        .connected = true, .error_key = "thermal_fault", .error_detail = "Error:HEATER_ERROR:0"
    };
    static const char began[] = "\"last_fault\":{\"time\":\"t3\",\"key\":\"thermal_fault\",\"code\":\"ER202\"";
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0 && strstr(buffer, began));
    assert(strstr(buffer, "\"log\":[\n\"t1 status ") && strstr(buffer, " latencyMs=3\"\n]}\n"));
    /* It is still the last fault after the error was closed. */
    strcpy(state.error_key, "none");
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0 && strstr(buffer, began));
    /* Never give another fault that time. */
    strcpy(state.error_key, "serial_fault");
    strcpy(state.error_detail, "resume heat not confirmed");
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0 &&
           strstr(buffer, "\"last_fault\":{\"time\":null,\"key\":\"serial_fault\",\"code\":null,"
                          "\"text\":\"resume heat not confirmed\"}"));

    /* Without the older file nobody knows when the fault began. */
    assert(!unlinkat(dir, previous, 0) && deneb_log_extract(dir, &log));
    assert(!log.fault_time[0] && !strcmp(log.fault_key, "thermal_fault"));
    strcpy(state.error_key, "thermal_fault");
    strcpy(state.error_detail, fault);
    assert(deneb_diagnostics_summary(&state, &facts, buffer, sizeof(buffer)) > 0 &&
           strstr(buffer, "\"last_fault\":{\"time\":null,\"key\":\"thermal_fault\",\"code\":\"ER202\""));
    /* It does when the log starts with the service. A new target is news. */
    snprintf(text, sizeof(text), "%s%s%s%s%s%s", DENEB_SD_LOG_HEADER,
             "ts=\"s0\" event=log_open component=deneb-printsvc\n",
             LOG_STATUS("s1", "idle", "0 stock.headTset=0.0 stock.bedTset=0.0", "0", "serial_fault", ""),
             LOG_STATUS("s2", "idle", "0 stock.headTset=210.0 stock.bedTset=0.0", "0", "serial_fault", ""),
             LOG_STATUS("s3", "idle", "0 stock.headTset=210.0 stock.bedTset=60.0", "0", "serial_fault", ""),
             LOG_STATUS("s4", "idle", "0 stock.headTset=210.0 stock.bedTset=60.0", "0", "serial_fault", ""));
    write_log(dir, DENEB_SD_LOG_NAME, text);
    assert(deneb_log_extract(dir, &log) && log.count == 4 && !strcmp(log.fault_time, "s1"));
    assert(strstr(deneb_log_extract_line(&log, 2), "s2 status ") &&
           strstr(deneb_log_extract_line(&log, 3), "s3 status "));

    /* Only the newest lines stay, in order. */
    int fd = openat(dir, DENEB_SD_LOG_NAME, O_WRONLY | O_TRUNC | O_CLOEXEC);
    assert(fd >= 0 && dprintf(fd, "%s", DENEB_SD_LOG_HEADER) > 0);
    for (int i = 0; i < DENEB_LOG_EXTRACT_LINES + 7; i++)
        assert(dprintf(fd, "ts=\"n%d\" event=log_open component=deneb-printsvc\n", i) > 0);
    /* A repeat that is left out must not take the place of a kept line. */
    for (int i = 0; i < 3; i++)
        assert(dprintf(fd, "%s", LOG_STATUS("idle", "idle", "0", "0", "none", "")) > 0);
    assert(!close(fd));
    assert(deneb_log_extract(dir, &log) && log.count == DENEB_LOG_EXTRACT_LINES && !log.fault_key[0]);
    assert(!strcmp(deneb_log_extract_line(&log, 0), "n8 log_open"));
    assert(!strcmp(deneb_log_extract_line(&log, DENEB_LOG_EXTRACT_LINES - 2), "n56 log_open"));
    assert(strstr(deneb_log_extract_line(&log, DENEB_LOG_EXTRACT_LINES - 1), "idle status "));
    assert(!unlinkat(dir, DENEB_SD_LOG_NAME, 0) && !close(dir) && !rmdir(path));
}

static void test_manual_motion_helpers(void)
{
    deneb_manual_motion_plan_t plan;

    deneb_manual_motion_plan_init(&plan);
    assert(plan.kind == DENEB_MANUAL_MOTION_NONE);
    assert(plan.command == NULL);

    assert(deneb_manual_motion_plan_action(
               DENEB_MANUAL_MOTION_ACTION_HOME, &plan) == 0);
    assert(plan.kind == DENEB_MANUAL_MOTION_MACRO);
    assert(strcmp(plan.command, DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD) == 0);

    assert(deneb_manual_motion_plan_action(
               DENEB_MANUAL_MOTION_ACTION_Z_HOME, &plan) == 0);
    assert(plan.kind == DENEB_MANUAL_MOTION_GCODE);
    assert(strcmp(plan.command, DENEB_GCODE_HOME_Z) == 0);

    assert(deneb_manual_motion_plan_action(
               DENEB_MANUAL_MOTION_ACTION_BED_UP, &plan) == 0);
    assert(plan.kind == DENEB_MANUAL_MOTION_MACRO);
    assert(strcmp(plan.command, DENEB_PRINT_MACRO_MOVE_BUILDPLATE_UP) == 0);

    assert(deneb_manual_motion_plan_action(
               DENEB_MANUAL_MOTION_ACTION_BED_DOWN, &plan) == 0);
    assert(plan.kind == DENEB_MANUAL_MOTION_MACRO);
    assert(strcmp(plan.command, DENEB_PRINT_MACRO_MOVE_BUILDPLATE_DOWN) == 0);

    assert(deneb_manual_motion_plan_action("unknown", &plan) != 0);
    assert(deneb_manual_motion_plan_action(
               DENEB_MANUAL_MOTION_ACTION_HOME, NULL) != 0);

    assert(deneb_manual_motion_plan_request(
               "{\"action\":\"z_home\"}", &plan) ==
           DENEB_MANUAL_MOTION_PLAN_OK);
    assert(plan.kind == DENEB_MANUAL_MOTION_GCODE);
    assert(strcmp(plan.command, DENEB_GCODE_HOME_Z) == 0);

    assert(deneb_manual_motion_plan_request(
               "{\"home\":true}", &plan) == DENEB_MANUAL_MOTION_PLAN_OK);
    assert(plan.kind == DENEB_MANUAL_MOTION_MACRO);
    assert(strcmp(plan.command, DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD) == 0);

    assert(deneb_manual_motion_plan_request(
               "{\"action\":\"bogus\"}", &plan) ==
           DENEB_MANUAL_MOTION_PLAN_UNKNOWN_ACTION);
    assert(deneb_manual_motion_plan_request("{}", &plan) ==
           DENEB_MANUAL_MOTION_PLAN_BAD_REQUEST);
    assert(deneb_manual_motion_plan_request(
               "{\"action\":\"home\"}", NULL) ==
           DENEB_MANUAL_MOTION_PLAN_BAD_REQUEST);
    assert(strcmp(deneb_manual_motion_plan_error_response(
                      DENEB_MANUAL_MOTION_PLAN_BAD_REQUEST),
                  "{\"message\":\"Expected {\\\"action\\\":\\\"home|z_home|bed_up|bed_down\\\"}\"}") == 0);
    assert(strcmp(deneb_manual_motion_plan_error_response(
                      DENEB_MANUAL_MOTION_PLAN_UNKNOWN_ACTION),
                  "{\"message\":\"Unknown motion action\"}") == 0);
}

static void test_buildplate_level_helpers(void)
{
    deneb_buildplate_level_plan_t plan;

    deneb_buildplate_level_plan_init(&plan);
    assert(plan.macro == NULL);

    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_1, &plan) == 0);
    assert(strcmp(plan.macro,
                  DENEB_PRINT_MACRO_BUILDPLATE_LEVEL_STEP1) == 0);
    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_2, &plan) == 0);
    assert(strcmp(plan.macro,
                  DENEB_PRINT_MACRO_BUILDPLATE_LEVEL_STEP2) == 0);
    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_3, &plan) == 0);
    assert(strcmp(plan.macro,
                  DENEB_PRINT_MACRO_BUILDPLATE_LEVEL_STEP3) == 0);
    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_4, &plan) == 0);
    assert(strcmp(plan.macro,
                  DENEB_PRINT_MACRO_BUILDPLATE_LEVEL_STEP4) == 0);
    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_FINISH, &plan) == 0);
    assert(strcmp(plan.macro,
                  DENEB_PRINT_MACRO_BUILDPLATE_LEVEL_FINISH) == 0);
    assert(deneb_buildplate_level_plan_step(
               (deneb_buildplate_level_step_t)99, &plan) != 0);
    assert(deneb_buildplate_level_plan_step(
               DENEB_BUILDPLATE_LEVEL_STEP_1, NULL) != 0);
}

static void test_material_workflow_helpers(void)
{
    deneb_material_workflow_stop_plan_t plan;

    assert(DENEB_MATERIAL_WORKFLOW_DEFAULT_TEMP_C == 210);
    deneb_material_workflow_stop_plan_init(&plan);
    assert(plan.stop_gcode == NULL);
    assert(plan.cooldown_gcode == NULL);
    assert(plan.nozzle_off[0] == '\0');

    assert(deneb_material_workflow_stop_plan(0, &plan) == 0);
    assert(plan.stop_gcode == NULL);
    assert(strcmp(plan.cooldown_gcode, "M104 S0") == 0);
    assert(strcmp(plan.nozzle_off, "M104 S0") == 0);

    assert(deneb_material_workflow_stop_plan(1, &plan) == 0);
    assert(strcmp(plan.stop_gcode, DENEB_GCODE_STOP_MATERIAL) == 0);
    assert(strcmp(plan.cooldown_gcode, "M104 S0") == 0);
    assert(deneb_material_workflow_stop_plan(1, NULL) != 0);

    assert(deneb_material_workflow_status(0, 0, 0, 210, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_BUSY);
    assert(deneb_material_workflow_status(1, 1, 0, 210, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_MOVING);
    assert(deneb_material_workflow_status(1, 0, 0, 210, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_SET_TARGET);
    assert(deneb_material_workflow_status(1, 0, 1, 0, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_COOLING);
    assert(deneb_material_workflow_status(1, 0, 1, 160, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_TARGET_TOO_LOW);
    assert(deneb_material_workflow_status(1, 0, 1, 210, 1) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_READY_TO_MOVE);
    assert(deneb_material_workflow_status(1, 0, 1, 210, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_HEATING);
}

static void test_parse_int_helpers(void)
{
    int value = 12345;

    assert(deneb_parse_int("0", &value) == 0);
    assert(value == 0);
    assert(deneb_parse_int("-7", &value) == 0);
    assert(value == -7);
    assert(deneb_parse_int("42", &value) == 0);
    assert(value == 42);
    assert(deneb_parse_int("  100\n", &value) == 0);
    assert(value == 100);
    assert(deneb_parse_int("1\r", &value) == 0);
    assert(value == 1);
    assert(deneb_parse_int("\v42\f", &value) == 0);
    assert(value == 42);
    assert(deneb_parse_int("7\v", &value) == 0);
    assert(value == 7);
    assert(deneb_parse_int("+8", &value) == 0);
    assert(value == 8);

    value = 99;
    assert(deneb_parse_int("", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("   ", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("12abc", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("0x10", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("+", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("2147483648", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("-2147483649", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("999999999999999999999", &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int(NULL, &value) == -1);
    assert(value == 99);
    assert(deneb_parse_int("1", NULL) == -1);

    if (INT_MAX == 2147483647) {
        assert(deneb_parse_int("2147483647", &value) == 0);
        assert(value == 2147483647);
        assert(deneb_parse_int("-2147483648", &value) == 0);
        assert(value == INT_MIN);
    }
}

static void test_json_string_helpers(void)
{
    char value[64];

    deneb_json_escape_string("cube\"one\\two.gcode", value, sizeof(value));
    assert(strcmp(value, "cube\\\"one\\\\two.gcode") == 0);

    deneb_json_escape_string("line\nbreak", value, sizeof(value));
    assert(strcmp(value, "linebreak") == 0);

    deneb_json_escape_string(NULL, value, sizeof(value));
    assert(strcmp(value, "") == 0);
}

static void test_status_payload_helpers(void)
{
    deneb_status_payload_t payload;

    assert(deneb_status_payload_parse(
               "{\"name\":\"cube.gcode\",\"file\":\"none\",\"source\":\"Cura\","
               "\"uuid\":\"job-1\",\"req\":\"JOB\",\"Ttot\":120,\"Tleft\":60,"
               "\"headTcur\":199.5,\"headTset\":210,\"bedTcur\":58,"
               "\"bedTset\":60,\"topcapTemperature\":32.5,"
               "\"topcapIsPresent\":\"yes\",\"firmware\":\"Apr 30 2020\","
               "\"machineType\":\"E2\",\"pcbId\":4,\"pcbIdValid\":true,"
               "\"denebErrorKey\":\"serial_fault\","
               "\"denebErrorCategory\":\"serial\","
               "\"denebErrorDetail\":\"flow control sequence desync\","
               "\"flowLastResponse\":\"Error:ProtoError\","
               "\"flowInflight\":3,\"flowSent\":55,\"flowAck\":52,"
               "\"flowResend\":1,\"flowReject\":2,\"jobLineNumber\":54,"
               "\"received_faults\":1}",
               &payload) == 0);
    assert(strcmp(payload.file, "cube.gcode") == 0);
    assert(strcmp(payload.source, "Cura") == 0);
    assert(strcmp(payload.uuid, "job-1") == 0);
    assert(strcmp(payload.req, DENEB_COMMAND_VERB_JOB) == 0);
    assert(payload.has_file);
    assert(payload.is_printing);
    assert(!payload.is_paused);
    assert(payload.has_error);
    assert(payload.topcap_present);
    assert(strcmp(payload.firmware, "Apr 30 2020") == 0);
    assert(strcmp(payload.machine_type, "E2") == 0);
    assert(payload.pcb_id == 4);
    assert(payload.pcb_id_valid);
    assert(strcmp(payload.error_key, "serial_fault") == 0);
    assert(strcmp(payload.error_category, "serial") == 0);
    assert(strcmp(payload.error_detail,
                  "flow control sequence desync") == 0);
    assert(strcmp(payload.flow_last_response, "Error:ProtoError") == 0);
    assert(payload.flow_inflight == 3);
    assert(payload.flow_sent == 55);
    assert(payload.flow_ack == 52);
    assert(payload.flow_resend == 1);
    assert(payload.flow_reject == 2);
    assert(payload.job_line_number == 54);
    assert(payload.progress > 49.9f && payload.progress < 50.1f);
    assert(payload.nozzle_temp_cur > 199.4f);
    assert(payload.observation.file == payload.file);
    assert(!payload.has_native_active);
    assert(!payload.has_native_stop_allowed);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
               "\"denebState\":\"error\",\"denebErrorKey\":\"command_fault\","
               "\"received_faults\":[1]}",
               &payload) == 0);
    assert(payload.has_error);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
               "\"denebState\":\"idle\",\"denebErrorKey\":\"none\","
               "\"received_faults\":[]}",
               &payload) == 0);
    assert(!payload.has_error);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
               "\"denebState\":\"error\",\"denebErrorKey\":\"none\","
               "\"received_faults\":[]}",
               &payload) == 0);
    assert(payload.has_error);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"JOB\","
               "\"denebState\":\"idle\",\"denebErrorKey\":\"serial_fault\","
               "\"received_faults\":[]}",
               &payload) == 0);
    assert(payload.has_error);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"PAUSE\","
               "\"Ttot\":120,\"Tleft\":80,\"topcapIsPresent\":\"no\"}",
               &payload) == 0);
    assert(payload.is_paused);
    assert(payload.is_printing);
    assert(!payload.topcap_present);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"ABORT\","
               "\"Ttot\":120,\"Tleft\":80}",
               &payload) == 0);
    assert(!payload.is_printing);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"PREHEATING\","
               "\"headTset\":210,\"bedTset\":60,"
               "\"denebActive\":true,\"denebStopAllowed\":true}",
               &payload) == 0);
    assert(payload.has_native_active);
    assert(payload.native_active);
    assert(payload.has_native_stop_allowed);
    assert(payload.native_stop_allowed);
    assert(payload.is_printing);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"ABORT\","
               "\"denebActive\":false,\"denebStopAllowed\":false}",
               &payload) == 0);
    assert(payload.has_native_active);
    assert(!payload.native_active);
    assert(payload.has_native_stop_allowed);
    assert(!payload.native_stop_allowed);
    assert(!payload.is_printing);

    assert(deneb_status_payload_parse(
               "{\"file\":\"/home/3D/cube.gcode\",\"req\":\"ABORT\","
               "\"denebActive\":true,\"denebStopAllowed\":false}",
               &payload) == 0);
    assert(payload.has_native_active);
    assert(payload.native_active);
    assert(payload.has_native_stop_allowed);
    assert(!payload.native_stop_allowed);
    assert(payload.is_printing);

    /* A transport span need not be terminated. Later bytes are another frame. */
    const char frames[] = "{\"unknown\":{},\"file\":\"none\",\"name\":\"cube\\\"one.gcode\","
                          "\"X\":\"2.5\",\"X\":12,\"Ttot\":\"200\",\"Tleft\":bad}"
                          "\"denebActive\":true";
    size_t json_len = sizeof(frames) - sizeof("\"denebActive\":true");
    assert(deneb_status_payload_parse_span(frames, json_len, &payload) == 0);
    assert(strcmp(payload.file, "cube\"one.gcode") == 0);
    assert(payload.pos_x == 2.5f);
    assert(payload.time_total == 200 && payload.time_left == 0);
    assert(!payload.has_native_active && !payload.has_error);

    const char embedded_nul[] = "{\"X\":7}\0{\"denebActive\":true}";
    assert(deneb_status_payload_parse_span(embedded_nul, sizeof(embedded_nul) - 1,
                                           &payload) == 0);
    assert(payload.pos_x == 7.0f && !payload.has_native_active);

    const char truncated[] = {'"', 'X', '"', ':', '"', '7', '\\'};
    assert(deneb_status_payload_parse_span(truncated, sizeof(truncated),
                                           &payload) == 0);
    assert(payload.pos_x == 0.0f);
}

static void test_status_state_helpers(void)
{
    deneb_backend_status_state_t state;
    deneb_backend_status_state_t prev;
    deneb_status_filename_context_t ctx;
    deneb_print_context_flags_t flags;
    deneb_print_stop_guard_t stop_guard;
    deneb_status_transition_t transition;
    deneb_print_preheat_tracker_t preheat_tracker;
    char retained[128] = "";

    deneb_status_state_init(&state);
    deneb_print_stop_guard_init(&stop_guard, 3000);
    assert(deneb_print_stop_guard_begin(&stop_guard, 1000));
    assert(stop_guard.in_flight);

    assert(deneb_status_state_apply_json(
               &state, NULL,
               "{\"file\":\"/home/3D/cube.gcode\",\"source\":\"Cura\","
               "\"uuid\":\"job-1\",\"req\":\"PREHEATING\","
               "\"Ttot\":120,\"Tleft\":120,\"headTset\":210,\"bedTset\":60,"
               "\"headTcur\":31.5,\"bedTcur\":28.0,"
               "\"denebActive\":true,\"denebStopAllowed\":true,"
               "\"topcapTemperature\":33.0,\"topcapIsPresent\":true,"
               "\"firmware\":\"Apr 30 2020\",\"machineType\":\"E2\","
               "\"pcbId\":4,\"pcbIdValid\":true}",
               retained, sizeof(retained), &stop_guard, 1234) == 0);
    assert(state.connected);
    assert(state.last_update_ms == 1234);
    assert(state.is_printing);
    assert(!state.is_paused);
    assert(state.native_active);
    assert(state.native_stop_allowed);
    assert(state.has_native_active);
    assert(state.has_native_stop_allowed);
    assert(strcmp(state.filename, "cube.gcode") == 0);
    assert(strcmp(retained, "cube.gcode") == 0);
    assert(strcmp(state.source, "Cura") == 0);
    assert(strcmp(state.uuid, "job-1") == 0);
    assert(strcmp(state.firmware, "Apr 30 2020") == 0);
    assert(strcmp(state.machine_type, "E2") == 0);
    assert(state.pcb_id == 4);
    assert(state.pcb_id_valid);
    assert(state.topcap_present);
    assert(state.topcap_temp_cur > 32.9f);
    assert(stop_guard.in_flight);

    ctx = deneb_status_state_filename_context(&state);
    assert(strcmp(ctx.req, DENEB_PRINT_REQ_PREHEATING) == 0);
    assert(strcmp(ctx.filename, "cube.gcode") == 0);
    assert(deneb_status_state_has_print_name(&state, NULL));
    assert(deneb_status_state_has_print_context(&state));
    assert(!deneb_status_state_has_abort_context(&state, 0));
    assert(deneb_status_state_has_abort_context(&state, 1));
    flags = deneb_status_state_context_flags(&state, 1);
    assert(flags.has_active_context);
    assert(flags.has_preparing_context);
    assert(flags.has_stoppable_context);

    prev = state;
    assert(deneb_status_state_apply_json(
               &state, &prev,
               "{\"file\":\"/home/cygnus/marlindriver/gcode/"
               DENEB_PRINT_MACRO_HOME_AND_CENTER_HEAD
               "\",\"req\":\"PREHEATING\",\"headTset\":210,"
               "\"bedTset\":60,\"denebActive\":true,"
               "\"denebStopAllowed\":true}",
               retained, sizeof(retained), &stop_guard, 2234) == 0);
    assert(strcmp(state.filename, "cube.gcode") == 0);
    assert(strcmp(retained, "cube.gcode") == 0);
    assert(stop_guard.in_flight);

    prev = state;
    assert(deneb_status_state_apply_json(
               &state, &prev,
               "{\"file\":\"none\",\"req\":\"\",\"Ttot\":0,\"Tleft\":0,"
               "\"headTset\":0,\"bedTset\":0,\"denebActive\":false,"
               "\"denebStopAllowed\":false}",
               retained, sizeof(retained), &stop_guard, 3234) == 0);
    assert(!state.is_printing);
    assert(!state.is_paused);
    assert(!state.native_active);
    assert(!state.native_stop_allowed);
    assert(state.filename[0] == '\0');
    assert(!deneb_status_state_has_print_context(&state));
    assert(!deneb_status_state_has_abort_context(&state, 0));
    assert(!stop_guard.in_flight);

    prev = state;
    assert(deneb_status_state_apply_json(
               &state, &prev,
               "{\"file\":\"cube.gcode\",\"req\":\"Aborting\","
               "\"denebActive\":true,\"denebStopAllowed\":false}",
               retained, sizeof(retained), NULL, 4234) == 0);
    assert(deneb_status_state_has_abort_context(&state, 0));
    assert(deneb_status_state_has_abort_context(&state, 1));

    deneb_status_state_init(&prev);
    deneb_status_state_init(&state);
    snprintf(prev.current_req, sizeof(prev.current_req), "%s",
             DENEB_PRINT_REQ_PAUSED);
    snprintf(prev.filename, sizeof(prev.filename), "%s", "cube.gcode");
    prev.is_printing = 1;
    prev.is_paused = 1;
    prev.time_total = 100;
    prev.time_left = 25;
    snprintf(state.current_req, sizeof(state.current_req), "%s",
             DENEB_PRINT_REQ_PRINTING);
    snprintf(state.filename, sizeof(state.filename), "%s", "cube.gcode");
    state.is_printing = 1;
    assert(deneb_status_state_transition_from_pair(
               &transition, &prev, &state) == 0);
    assert(transition.req_changed);
    assert(transition.print_resumed);
    assert(!transition.print_paused);
    assert(!transition.print_started);
    assert(!transition.print_ended);

    snprintf(state.current_req, sizeof(state.current_req), "%s",
             DENEB_COMMAND_VERB_ABORT);
    state.is_printing = 1;
    state.is_paused = 0;
    assert(deneb_status_state_transition_from_pair(
               &transition, &prev, &state) == 0);
    assert(transition.req_changed);
    assert(!transition.print_resumed);
    assert(!transition.print_paused);
    assert(!transition.print_started);
    assert(!transition.print_ended);

    state.time_total = 100;
    state.time_left = 0;
    prev = state;
    deneb_status_state_init(&state);
    snprintf(state.current_req, sizeof(state.current_req), "%s",
             DENEB_PRINT_REQ_IDLE);
    assert(deneb_status_state_transition_from_pair(
               &transition, &prev, &state) == 0);
    assert(transition.print_ended);
    assert(!transition.print_started);
    assert(strcmp(transition.completion_label, "completed") == 0);

    /* Only the matching plate identifies this Idle as the job's terminal
     * state. The elapsed estimate alone cannot distinguish an abort. */
    snprintf(prev.uuid, sizeof(prev.uuid), "11111111-2222-4333-8aaa-bbbbbbbbbbbb");
    state.plate_id = 123;
    snprintf(state.plate_job_uuid, sizeof(state.plate_job_uuid),
             "22222222-2222-4333-8aaa-bbbbbbbbbbbb");
    assert(deneb_status_state_transition_from_pair(&transition, &prev, &state) == 0);
    assert(strcmp(transition.completion_label, "completed") == 0);
    snprintf(state.plate_job_uuid, sizeof(state.plate_job_uuid), "%s", prev.uuid);
    assert(deneb_status_state_transition_from_pair(&transition, &prev, &state) == 0);
    assert(strcmp(transition.completion_label, "stopped") == 0);
    deneb_status_state_init(&state);

    deneb_print_preheat_tracker_init(&preheat_tracker);
    state.bed_temp_set = 60.0f;
    state.nozzle_temp_set = 210.0f;
    state.bed_temp_cur = 28.0f;
    state.nozzle_temp_cur = 31.0f;
    assert(deneb_status_state_preheat_events(
               &state, &preheat_tracker) ==
           DENEB_PRINT_PREHEAT_EVENT_TARGETS_ACTIVE);
    state.bed_temp_cur = 60.0f;
    state.nozzle_temp_cur = 210.0f;
    assert(deneb_status_state_preheat_events(
               &state, &preheat_tracker) ==
           DENEB_PRINT_PREHEAT_EVENT_TARGETS_READY);

    assert(deneb_status_state_apply_json(NULL, &prev, "{}", retained,
                                         sizeof(retained), &stop_guard,
                                         1) < 0);
    assert(deneb_status_state_apply_json(&state, &prev, NULL, retained,
                                         sizeof(retained), &stop_guard,
                                         1) < 0);
}

static void test_print_profile_helpers(void)
{
    char value[64];
    char command[256];
    const deneb_print_profile_material_choice_t *material;
    const deneb_print_profile_nozzle_choice_t *nozzle;

    assert(strcmp(DENEB_PRINT_PROFILE_MACHINE_FAMILY,
                  "ultimaker2_plus_connect") == 0);
    assert(strcmp(DENEB_PRINT_PROFILE_MACHINE_VARIANT,
                  "Ultimaker 2+ Connect") == 0);

    /* Set Material and Cura get these. Every one can be shown and heated for. */
    assert(deneb_print_profile_material_choice_count() == DENEB_PRINT_PROFILE_BUILTIN_COUNT);
    for (size_t i = 0; (material = deneb_print_profile_material_choice(i)); ++i) {
        assert(deneb_print_is_cluster_guid(material->guid));
        assert(!material->guid[strcspn(material->guid, "ABCDEF")]);
        assert(deneb_print_profile_builtin_from_guid(material->guid) == material);
        assert(material->version > 0);
        assert(material->print_temp_c >= DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C &&
               material->print_temp_c <= DENEB_GCODE_MAX_NOZZLE_TEMP_C);
        deneb_material_record_t details;
        deneb_print_profile_material_details(material->guid, &details);
        assert(*details.brand && !strcmp(details.brand, material->brand));
        assert(*details.type && !strcmp(details.type, material->type));
        assert(*details.color && !strcmp(details.color, material->color));
    }
    static const struct { const char *guid, *label; int version, temp; } known[] = {
        {"3ee70a86-77d8-4b87-8005-e4a1bc57d2ce", "Ultimaker PLA Black", 50, 210},
        {"5b890432-a9f1-45e4-aad7-a73995600276", "Ultimaker PLA", 18, 210},
        {"E2409626-B5A0-4025-B73E-B58070219259", "Generic CPE+", 50, 260},
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        assert(!deneb_print_profile_material_full_name(known[i].guid, value, sizeof(value)));
        assert(!strcmp(value, known[i].label));
        assert(deneb_print_profile_builtin_from_guid(known[i].guid)->version == known[i].version);
        assert(deneb_print_profile_material_print_temp(known[i].guid) == known[i].temp);
    }
    assert(deneb_print_profile_material_full_name("unknown", value, sizeof(value)) < 0 && !*value);
    assert(!deneb_print_profile_material_print_temp("unknown"));
    material = deneb_print_profile_material_choice(0);
    assert(material != NULL);
    assert(strcmp(material->label, "Generic PLA") == 0);
    assert(strcmp(material->guid, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID) == 0);
    assert(deneb_print_profile_material_choice(DENEB_PRINT_PROFILE_BUILTIN_COUNT) == NULL);
    assert(strcmp(deneb_print_profile_material_label_from_guid(material->guid),
                  "Generic PLA") == 0);
    assert(deneb_print_profile_material_label_from_guid("unknown") == NULL);
    assert(deneb_print_profile_material_assignment(
               material->guid, command, sizeof(command)) == 0);
#ifdef DENEB_IMAGE_STORAGE
    assert(!strcmp(command, "deneb.system.material_guid=" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
#else
    assert(!strcmp(command, "ultimaker.option.material_guid=" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
#endif
    assert(deneb_print_profile_material_assignment(material->guid, command, strlen(command)) < 0);

    assert(deneb_print_profile_nozzle_choice_count() == 4);
    nozzle = deneb_print_profile_nozzle_choice(1);
    assert(nozzle != NULL);
    assert(strcmp(nozzle->size, DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE) == 0);
    assert(strcmp(nozzle->label, "0.4 mm") == 0);
    assert(deneb_print_profile_nozzle_choice(4) == NULL);
    assert(strcmp(deneb_print_profile_nozzle_label_from_size("0.6"),
                  "0.6 mm") == 0);
    assert(strcmp(deneb_print_profile_nozzle_label_from_size("bad"),
                  DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_ID) == 0);
    assert(deneb_print_profile_format_set_nozzle_command("0.60", command,
                                                         sizeof(command)) == 0);
    assert(strstr(command, "nozzle_size=0.6") != NULL);
    assert(deneb_print_profile_format_set_nozzle_command("1.2", command,
                                                         sizeof(command)) != 0);

    deneb_print_profile_normalize_nozzle_id("0.6", value, sizeof(value));
    assert(strcmp(value, "0.6 mm") == 0);
    snprintf(value, sizeof(value), "0.6");
    deneb_print_profile_normalize_nozzle_id(value, value, sizeof(value));
    assert(strcmp(value, "0.6 mm") == 0);
    deneb_print_profile_normalize_nozzle_id("0.8 mm", value, sizeof(value));
    assert(strcmp(value, "0.8 mm") == 0);
    deneb_print_profile_normalize_nozzle_id("", value, sizeof(value));
    assert(strcmp(value, DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_ID) == 0);
    assert(deneb_print_profile_normalize_nozzle_size("0.60", value,
                                                     sizeof(value)) == 0);
    assert(strcmp(value, "0.6") == 0);
    assert(deneb_print_profile_normalize_nozzle_size(" 0.80 ", value,
                                                     sizeof(value)) == 0);
    assert(strcmp(value, "0.8") == 0);
    assert(!deneb_print_profile_normalize_nozzle_size(" 0.25000 ", value, sizeof(value)));
    assert(!strcmp(value, "0.25"));
    assert(deneb_print_profile_normalize_nozzle_size("0.60000000000000000000001",
                                                    value, sizeof(value)) != 0);
    assert(!strcmp(value, DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE));
    assert(deneb_print_profile_normalize_nozzle_size("1.2", value,
                                                     sizeof(value)) != 0);
    assert(strcmp(value, DENEB_PRINT_PROFILE_DEFAULT_NOZZLE_SIZE) == 0);

    deneb_print_profile_material_name_from_guid(
        DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, value, sizeof(value));
    assert(strcmp(value, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_TYPE) == 0);
    deneb_print_profile_material_name_from_guid("custom-guid", value, sizeof(value));
    assert(strcmp(value, "Unknown") == 0);
}

static void test_printer_identity_helpers(void)
{
    char value[64];

    assert(strcmp(DENEB_PRINTER_UNAVAILABLE_ID, "Unavailable") == 0);
    deneb_printer_identity_copy_line_or_default("um2c-lab\n",
                                                DENEB_PRINTER_DEFAULT_HOSTNAME,
                                                value, sizeof(value));
    assert(strcmp(value, "um2c-lab") == 0);
    deneb_printer_identity_copy_line_or_default("  \t",
                                                DENEB_PRINTER_DEFAULT_HOSTNAME,
                                                value, sizeof(value));
    assert(strcmp(value, DENEB_PRINTER_DEFAULT_HOSTNAME) == 0);
    deneb_printer_identity_copy_line_or_default(NULL,
                                                DENEB_PRINTER_DEFAULT_GUID,
                                                value, sizeof(value));
    assert(strcmp(value, DENEB_PRINTER_DEFAULT_GUID) == 0);
}

static void test_print_backend_route_contract(void)
{
    deneb_print_backend_route_t route;
    char fields[256];

    assert(deneb_print_backend_is_native(DENEB_PRINT_BACKEND_NATIVE));

    route = deneb_print_backend_route(DENEB_PRINT_BACKEND_NATIVE);
    assert(route.backend == DENEB_PRINT_BACKEND_NATIVE);
    assert(strcmp(route.status_url, DENEB_PRINTSVC_STATUS_URL) == 0);
    assert(strcmp(route.command_url, DENEB_PRINTSVC_COMMAND_URL) == 0);
    assert(strcmp(deneb_print_backend_name(route.backend), "native") == 0);
    assert(deneb_print_backend_route_json_fields(&route, fields, sizeof(fields)) > 0);
    assert(strstr(fields, "\"print_backend\":\"native\"") != NULL);
    assert(strstr(fields, DENEB_PRINTSVC_STATUS_URL) != NULL);
    assert(strstr(fields, DENEB_PRINTSVC_COMMAND_URL) != NULL);
    assert(strstr(fields, "\"native_only_route\":true") != NULL);

    assert(deneb_print_backend_route_json_fields(NULL, fields, sizeof(fields)) > 0);
    assert(strstr(fields, "\"print_backend\":\"native\"") != NULL);
    assert(strstr(fields, "\"native_only_route\":true") != NULL);
}

static void test_pending_job_metadata(void)
{
    deneb_pending_job_t job;
    char json[4096];

    deneb_pending_job_init(&job, "/home/3D/deneb-uploads/cube.gcode");
    job.tracker = 42;
    assert(deneb_pending_job_change_count(&job) == 0);
    assert(deneb_pending_job_serialize(&job, json, sizeof(json)) > 0);
    assert(strstr(json, "\"name\":\"cube.gcode\"") != NULL);
    assert(strstr(json, "\"path\":\"/home/3D/deneb-uploads/cube.gcode\"") != NULL);
    assert(strstr(json, "\"status\":\"pre_print\"") != NULL);
    assert(strstr(json, "\"cloud_job_id\"") == NULL);
    assert(strstr(json, "\"owner\":\"Cura\"") != NULL);
    assert(strstr(json, "\"deneb_tracker\":42") != NULL);
    assert(strstr(json, "\"configuration_changes_required\"") == NULL);

    job.material_change_required = 1;
    job.print_core_change_required = 1;
    snprintf(job.origin_material_guid, sizeof(job.origin_material_guid), "loaded-guid");
    snprintf(job.origin_material_name, sizeof(job.origin_material_name), "Loaded PLA");
    snprintf(job.target_material_name, sizeof(job.target_material_name), "Target PETG");
    snprintf(job.material_guid, sizeof(job.material_guid), "target-guid");
    snprintf(job.origin_nozzle_id, sizeof(job.origin_nozzle_id), "0.4 mm");
    snprintf(job.nozzle_id, sizeof(job.nozzle_id), "0.6 mm");
    snprintf(job.cloud_job_id, sizeof(job.cloud_job_id), "cloud-job-456");
    assert(deneb_pending_job_change_count(&job) == 2);
    assert(deneb_pending_job_serialize(&job, json, sizeof(json)) > 0);
    assert(strstr(json, "\"cloud_job_id\":\"cloud-job-456\"") != NULL);
    assert(strstr(json, "\"status\":\"wait_user_action\"") != NULL);
    assert(strstr(json, "\"started\":false") != NULL);
    assert(strstr(json, "\"printer_uuid\"") == NULL);
    assert(strstr(json, "\"assigned_to\"") != NULL);
    assert(strstr(json, "\"guid\":\"target-guid\"") == NULL);
    assert(strstr(json, "\"material_change\"") != NULL);
    assert(strstr(json, "\"print_core_change\"") != NULL);
    assert(strstr(json, "\"origin_id\":\"loaded-guid\"") != NULL);
    assert(strstr(json, "\"origin_name\":\"Loaded PLA\"") != NULL);
    assert(strstr(json, "\"target_id\":\"target-guid\"") != NULL);
    assert(strstr(json, "\"target_name\":\"Target PETG\"") != NULL);
    assert(strstr(json, "\"origin_id\":\"0.4 mm\"") != NULL);
    assert(strstr(json, "\"target_id\":\"0.6 mm\"") != NULL);
    job.origin_material_name[0] = '\0';
    assert(deneb_pending_job_serialize(&job, json, sizeof(json)) > 0);
    assert(strstr(json, "\"origin_id\":\"loaded-guid\",\"origin_name\":\"Unknown\""));
}

static void test_pending_job_metadata_write_file(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256], path[sizeof(dir) + sizeof("/pending.json")];
    deneb_pending_job_t job;
    deneb_pending_job_file_t loaded;
    deneb_pending_job_conflict_prompt_t prompt;
    char pending_json[8192];

    int length = snprintf(dir, sizeof(dir), "%s/deneb-pending-job-XXXXXX",
                          tmp ? tmp : "/tmp");
    assert(length >= 0 && (size_t)length < sizeof(dir) && mkdtemp(dir));
    snprintf(path, sizeof(path), "%s/pending.json", dir);

    deneb_pending_job_init(&job, "/home/3D/deneb-uploads/write-test.gcode");
    job.tracker = 77;
    mode_t previous_mask = umask(0027);
    assert(deneb_pending_job_write_file(&job, path) == 0);
    struct stat pending_file;
    assert(stat(path, &pending_file) == 0);
    assert((pending_file.st_mode & 0777) == 0640);

    assert(chmod(path, 0600) == 0);
    umask(0022);
    assert(deneb_pending_job_write_file(&job, path) == 0);
    assert(stat(path, &pending_file) == 0);
    assert((pending_file.st_mode & 0777) == 0600);

    assert(chmod(path, 0664) == 0);
    assert(deneb_pending_job_write_file(&job, path) == 0);
    assert(stat(path, &pending_file) == 0);
    assert((pending_file.st_mode & 0777) == 0664);

    assert(chmod(path, 0666) == 0);
    assert(deneb_pending_job_write_file(&job, path) == 0);
    umask(previous_mask);
    assert(stat(path, &pending_file) == 0);
    assert((pending_file.st_mode & 0777) == 0664);
    assert(deneb_pending_job_file_load(path, &loaded) == 0);
    assert(loaded.tracker == 77);
    assert(strcmp(loaded.path, "/home/3D/deneb-uploads/write-test.gcode") == 0);
    assert(strcmp(loaded.name, "write-test.gcode") == 0);
    assert(!deneb_pending_job_file_has_conflict(&loaded));
    deneb_pending_job_conflict_prompt_init(&prompt);
    assert(strcmp(prompt.job_name, "network print") == 0);
    assert(!prompt.material.required && !prompt.nozzle.required);
    assert(!prompt.is_pending);
    assert(!prompt.has_conflict);
    assert(deneb_pending_job_file_conflict_prompt(&loaded, &prompt) != 0);
    assert(strcmp(prompt.job_name, "write-test.gcode") == 0);
    assert(prompt.is_pending);
    assert(!prompt.has_conflict);
    job.material_change_required = 1;
    job.print_core_change_required = 1;
    snprintf(job.origin_material_guid, sizeof(job.origin_material_guid), "loaded-guid");
    snprintf(job.origin_material_name, sizeof(job.origin_material_name), "%s",
             "PLA \"White\" } ]");
    snprintf(job.target_material_name, sizeof(job.target_material_name), "%s",
             "Target PETG");
    snprintf(job.origin_nozzle_id, sizeof(job.origin_nozzle_id), "0.4 mm");
    snprintf(job.nozzle_id, sizeof(job.nozzle_id), "0.6 mm");
    assert(deneb_pending_job_write_file(&job, path) == 0);
    assert(deneb_pending_job_file_load(path, &loaded) == 0);
    assert(deneb_pending_job_file_conflict_prompt(&loaded, &prompt) == 0);
    assert(strcmp(prompt.job_name, "write-test.gcode") == 0);
    assert(prompt.material.required && prompt.nozzle.required);
    assert(strcmp(prompt.material.loaded, "PLA \"White\" } ]") == 0);
    assert(strcmp(prompt.material.target, "Target PETG") == 0);
    assert(strcmp(prompt.nozzle.loaded, "0.4 mm") == 0);
    assert(strcmp(prompt.nozzle.target, "0.6 mm") == 0);
    assert(prompt.is_pending);
    assert(prompt.has_conflict);
    assert(deneb_pending_job_file_conflict_prompt(NULL, &prompt) != 0);
    assert(deneb_pending_job_file_conflict_prompt(&loaded, NULL) != 0);
    deneb_pending_job_file_t old = loaded;
    strcpy(old.material.loaded, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    strcpy(old.material.target, "12345678-abcd-1234-9876-000000000000");
    assert(!deneb_pending_job_file_conflict_prompt(&old, &prompt));
    assert(prompt.material.required && !prompt.material.loaded[0] && !prompt.material.target[0]);

    deneb_pending_job_action_plan_t start, cancel;
    assert(deneb_pending_job_file_plan_action(&loaded, DENEB_PRINT_REQ_PREPARE, &start) == 0);
    assert(deneb_pending_job_file_plan_action(&loaded, DENEB_COMMAND_VERB_ABORT, &cancel) == 0);
    int lock = deneb_pending_job_file_lock(path);
    assert(lock >= 0);
    snprintf(job.target_material_name, sizeof(job.target_material_name), "New PETG");
    assert(deneb_pending_job_write_file(&job, path) < 0);
    assert(deneb_pending_job_file_clear(path) < 0);
    assert(deneb_pending_job_file_finish_action(path, &loaded, &start) < 0);
    assert(deneb_pending_job_file_finish_action(path, &loaded, &cancel) < 0);
    close(lock);
    deneb_pending_job_file_t current;
    assert(deneb_pending_job_file_load(path, &current) == 0);
    assert(deneb_pending_job_file_matches(&loaded, &current));
    /* Same tracker and path, but the operator saw different values. */
    assert(deneb_pending_job_write_file(&job, path) == 0);
    assert(deneb_pending_job_file_finish_action(path, &loaded, &start) == 0);
    assert(deneb_pending_job_file_finish_action(path, &loaded, &cancel) == 0);
    assert(deneb_pending_job_file_load(path, &current) == 0);
    assert(strcmp(current.material.target, "New PETG") == 0);
    assert(deneb_pending_job_file_clear(path) == 0);
    char lock_path[sizeof(path) + sizeof(".lock")];
    snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    assert(unlink(lock_path) == 0);
    assert(rmdir(dir) == 0);

    assert(deneb_pending_job_file_clear_default() == 0);
    deneb_pending_job_file_read_default_array_or_empty(pending_json,
                                                       sizeof(pending_json));
    assert(strcmp(pending_json, "[]") == 0);
    job.tracker = 78;
    strcpy(job.uuid, "00000000-0000-4000-8000-000000000078");
    assert(deneb_pending_job_write_default(&job) == 0);
    assert(deneb_pending_job_file_rollback_upload(
               "00000000-0000-4000-8000-000000000077") == DENEB_COMMAND_STALE);
    assert(deneb_pending_job_file_read_default_raw_array(
               pending_json, sizeof(pending_json), NULL) == 0);
    assert(strstr(pending_json, "\"deneb_tracker\":78") != NULL);
    deneb_pending_job_file_read_default_array_or_empty(pending_json,
                                                       sizeof(pending_json));
    assert(strstr(pending_json, "\"deneb_tracker\":78") != NULL);
    assert(deneb_pending_job_file_rollback_upload(job.uuid) == 0);
    assert(deneb_pending_job_file_load_default(&loaded) < 0);
}

typedef struct {
    int start_allowed;
    int fail_abort;
    int fail_job;
    int lost_reply;
    int race_cleanup;
    int start_checks;
    int abort_calls;
    int job_calls;
    char job_path[256];
    char job_source[32];
    char job_uuid[64];
    char job_cloud_job_id[96];
    int tracker;
    deneb_start_attempt_t attempt;
    float bed_target;
    float nozzle_target;
} pending_dispatch_fake_t;

static int pending_dispatch_fake_start_allowed(void *ctx)
{
    pending_dispatch_fake_t *fake = (pending_dispatch_fake_t *)ctx;
    if (fake)
        fake->start_checks++;
    return fake && fake->start_allowed;
}

static int pending_dispatch_fake_abort(void *ctx);
static int pending_dispatch_fake_job(void *ctx, const deneb_print_job_start_plan_t *plan);

static void pending_dispatch_block_cleanup(pending_dispatch_fake_t *fake)
{
    if (!fake->race_cleanup)
        return;
    /* Hold the first request inside its RPC while another process tries
     * registration, cancellation and Continue with the same record. */
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        pending_dispatch_fake_t other = { .start_allowed = 1 };
        deneb_pending_job_dispatch_ops_t ops = { &other, pending_dispatch_fake_start_allowed,
            pending_dispatch_fake_abort, pending_dispatch_fake_job };
        deneb_pending_job_t replacement;
        deneb_pending_job_init(&replacement, "/home/3D/new.gcode");
        replacement.tracker = 77;
        assert(deneb_pending_job_write_default(&replacement) < 0);
        assert(deneb_pending_job_file_clear_default() < 0);
        assert(deneb_pending_job_dispatch_default(DENEB_PRINT_REQ_PREPARE, &ops) < 0);
        assert(deneb_pending_job_dispatch_default(DENEB_COMMAND_VERB_ABORT, &ops) < 0);
        assert(!other.abort_calls && !other.job_calls);
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);

    /* A writer ignoring the lock destroys the pending file during the RPC. */
    FILE *file = fopen(DENEB_PENDING_JOB_PATH, "w");
    assert(file && fputs("not a queued record", file) >= 0 && fclose(file) == 0);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_UNTRACKED);
}

static int pending_dispatch_fake_abort(void *ctx)
{
    pending_dispatch_fake_t *fake = (pending_dispatch_fake_t *)ctx;
    if (!fake || fake->fail_abort)
        return -1;
    fake->abort_calls++;
    pending_dispatch_block_cleanup(fake);
    return fake->lost_reply ? DENEB_COMMAND_UNCONFIRMED : 0;
}

static int pending_dispatch_fake_job(void *ctx,
                                     const deneb_print_job_start_plan_t *plan)
{
    pending_dispatch_fake_t *fake = (pending_dispatch_fake_t *)ctx;
    if (!fake || !plan)
        return -1;
    fake->job_calls++;
    pending_dispatch_block_cleanup(fake);
    if (fake->fail_job)
        return -1;
    if (fake->lost_reply)
        return DENEB_COMMAND_UNCONFIRMED;
    snprintf(fake->job_path, sizeof(fake->job_path), "%s", plan->path);
    snprintf(fake->job_source, sizeof(fake->job_source), "%s", plan->source);
    snprintf(fake->job_uuid, sizeof(fake->job_uuid), "%s", plan->uuid);
    snprintf(fake->job_cloud_job_id, sizeof(fake->job_cloud_job_id), "%s",
             plan->cloud_job_id);
    fake->tracker = plan->tracker;
    fake->attempt = plan->attempt;
    fake->bed_target = plan->bed_target;
    fake->nozzle_target = plan->nozzle_target;
    return 0;
}

static void write_pending_dispatch_fixture(const char *path,
                                           const char *status)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    fprintf(f, "[{\"name\":\"Cube\",\"path\":\"/home/3D/cube.gcode\","
            "\"status\":\"%s\",\"deneb_tracker\":42,"
            "\"configuration_changes_required\":["
            "{\"type_of_change\":\"material_change\","
            "\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]}]\n",
            status);
    fclose(f);
}

static void write_build_volume_fixture(const char *path,
                                       const char *bounds_metadata)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    if (bounds_metadata)
        fputs(bounds_metadata, f);
    fputs("; material_guid='506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9'\n"
          "; nozzle_size=0.4\n"
          "G28\nG1 X1 Y1 Z0.2\n", f);
    fclose(f);
}

static void test_pending_job_dispatch_helpers(void)
{
    const char *path = "/tmp/deneb-pending-dispatch-test.json";
    pending_dispatch_fake_t fake;
    deneb_pending_job_dispatch_ops_t ops;
    deneb_pending_job_file_t loaded;

    memset(&fake, 0, sizeof(fake));
    fake.start_allowed = 1;
    ops.ctx = &fake;
    ops.start_allowed = pending_dispatch_fake_start_allowed;
    ops.send_abort = pending_dispatch_fake_abort;
    ops.send_job = pending_dispatch_fake_job;

    assert(deneb_pending_job_file_clear(path) == 0);
    int lock = deneb_pending_job_file_lock(path);
    assert(lock >= 0);
    deneb_pending_job_action_plan_t untracked;
    deneb_pending_job_action_plan_init(&untracked);
    untracked.kind = DENEB_PENDING_JOB_ACTION_START;
    assert(deneb_pending_job_file_claim(lock, &untracked) == -1);
    close(lock);
    write_pending_dispatch_fixture(path, "wait_user_action");
    assert(deneb_pending_job_dispatch_from_path(path, DENEB_PRINT_REQ_PREPARE,
                                                &ops) == 0);
    assert(fake.job_calls == 1);
    assert(fake.abort_calls == 0);
    assert(strcmp(fake.job_path, "/home/3D/cube.gcode") == 0);
    assert(strcmp(fake.job_source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(strcmp(fake.job_uuid, DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
    assert(fake.job_cloud_job_id[0] == '\0');
    assert(deneb_pending_job_file_load(path, &loaded) == 0);
    assert(!deneb_pending_job_file_has_conflict(&loaded));

    assert(deneb_pending_job_dispatch_from_path(path, DENEB_COMMAND_VERB_ABORT,
                                                &ops) == 0);
    assert(fake.abort_calls == 1);
    assert(deneb_pending_job_file_load(path, &loaded) != 0);

    write_pending_dispatch_fixture(path, "wait_user_action");
    fake.start_allowed = 0;
    fake.job_calls = 0;
    assert(deneb_pending_job_dispatch_from_path(path, DENEB_PRINT_REQ_PREPARE,
                                                &ops) != 0);
    assert(fake.job_calls == 0);
    assert(deneb_pending_job_file_load(path, &loaded) == 0);
    assert(deneb_pending_job_file_has_conflict(&loaded));

    fake.start_allowed = 1;
    fake.fail_job = 1;
    assert(deneb_pending_job_dispatch_from_path(path, DENEB_PRINT_REQ_PREPARE,
                                                &ops) != 0);
    assert(deneb_pending_job_file_load(path, &loaded) == 0);
    assert(deneb_pending_job_file_has_conflict(&loaded));

    fake.fail_job = 0;
    fake.fail_abort = 1;
    assert(deneb_pending_job_dispatch_from_path(path, DENEB_COMMAND_VERB_ABORT,
                                                &ops) != 0);
    assert(deneb_pending_job_file_load(path, &loaded) == 0);

    assert(deneb_pending_job_dispatch_from_path(path, "PAUSE", &ops) != 0);
    assert(deneb_pending_job_dispatch_from_path(path, DENEB_PRINT_REQ_PREPARE,
                                                NULL) != 0);
    deneb_pending_job_file_clear(path);

    /* A failed metadata update after either accepted command must not
     * let Continue start the same job, even while status still says idle. */
    const char *const first[] = { DENEB_PRINT_REQ_PREPARE, DENEB_COMMAND_VERB_ABORT };
    for (size_t i = 0; i < sizeof(first) / sizeof(first[0]); ++i) {
        assert(deneb_pending_job_file_clear_default() == 0);
        fake = (pending_dispatch_fake_t){ .start_allowed = 1, .lost_reply = 1 };
        write_pending_dispatch_fixture(DENEB_PENDING_JOB_PATH, "wait_user_action");
        assert(deneb_pending_job_dispatch_default(first[i], &ops) == DENEB_COMMAND_UNCONFIRMED);
        assert(deneb_pending_job_file_load_conflict_default(&loaded) == 0);
        fake.lost_reply = 0;
        assert(deneb_pending_job_dispatch_conflict(&loaded, first[i], &ops)
               == DENEB_COMMAND_UNCONFIRMED);
        assert(deneb_pending_job_dispatch_default(DENEB_PRINT_REQ_PREPARE, &ops)
               == DENEB_COMMAND_UNCONFIRMED);
        assert(fake.job_calls == (i == 0) && fake.abort_calls == (i == 1));
        if (!i)
            assert(deneb_pending_job_dispatch_default(DENEB_COMMAND_VERB_ABORT, &ops) == 0);
        assert(deneb_pending_job_file_clear_default() == 0);
        fake = (pending_dispatch_fake_t){ .start_allowed = 1, .race_cleanup = 1 };
        write_pending_dispatch_fixture(DENEB_PENDING_JOB_PATH, "wait_user_action");
        assert(deneb_pending_job_dispatch_default(first[i], &ops)
               == DENEB_PENDING_CONFLICT_CLEANUP_FAILED);
        fake.race_cleanup = 0;
        write_pending_dispatch_fixture(DENEB_PENDING_JOB_PATH, "wait_user_action");
        assert(deneb_pending_job_file_load_default(&loaded) == 0);
        assert(deneb_pending_job_dispatch_conflict(&loaded, DENEB_PRINT_REQ_PREPARE, &ops)
               == DENEB_COMMAND_UNCONFIRMED);
        assert(deneb_pending_job_dispatch_default(first[i], &ops)
               == DENEB_COMMAND_UNCONFIRMED);
        assert(fake.job_calls == (i == 0) && fake.start_checks == (i == 0));
        assert(fake.abort_calls == (i == 1));

        deneb_pending_job_t replacement;
        deneb_pending_job_init(&replacement, "/home/3D/new.gcode");
        replacement.tracker = loaded.tracker;
        replacement.material_change_required = 1;
        assert(deneb_pending_job_write_default(&replacement) == 0);
        assert(deneb_pending_job_dispatch_default(DENEB_PRINT_REQ_PREPARE, &ops) == 0);
        assert(!strcmp(fake.job_path, "/home/3D/new.gcode"));
        assert(deneb_pending_job_file_clear_default() == 0);
        deneb_pending_job_action_plan_t plan;
        assert(deneb_pending_job_file_plan_action(&loaded, first[i], &plan) == 0);
        assert(deneb_pending_job_file_finish_action(NULL, &loaded, &plan) == 0);
    }
}

static void test_pending_job_upload_default_check(void)
{
    deneb_pending_job_t job;
    deneb_pending_job_upload_check_t check;

    deneb_pending_job_file_clear_default();
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
    assert(!deneb_pending_job_file_has_pending_default());
    assert(!deneb_pending_job_file_has_conflict_default());
    assert(deneb_pending_job_file_check_upload_default(
               "/home/3D/deneb-uploads/cube.gcode", "cube.gcode",
               &check) == 0);
    assert(check.status == DENEB_PENDING_JOB_UPLOAD_CLEAR);

    deneb_pending_job_init(&job, "/home/3D/deneb-uploads/cube.gcode");
    job.tracker = 88;
    assert(deneb_pending_job_write_default(&job) == 0);
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_TRACKED);
    assert(deneb_pending_job_file_has_pending_default());
    assert(!deneb_pending_job_file_has_conflict_default());

    assert(deneb_pending_job_file_check_upload_default(
               "/home/3D/deneb-uploads/cube.gcode", "cube.gcode",
               &check) == 0);
    assert(check.status == DENEB_PENDING_JOB_UPLOAD_DUPLICATE);
    assert(check.tracker == 88);
    assert(strcmp(check.display_name, "cube.gcode") == 0);

    assert(deneb_pending_job_file_check_upload_default(
               "/home/3D/deneb-uploads/other.gcode", "other.gcode",
               &check) == 0);
    assert(check.status == DENEB_PENDING_JOB_UPLOAD_BLOCKED);

    job.material_change_required = 1;
    assert(deneb_pending_job_write_default(&job) == 0);
    assert(deneb_pending_job_file_has_pending_default());
    assert(deneb_pending_job_file_has_conflict_default());

    /* Same-inode, same-size, same-mtime in-place update must still be observed. */
    {
        struct stat before_st;
        struct timespec times[2];
        FILE *fp;
        /* Pad no_conflict by 1 space so both payloads have identical byte length. */
        const char *no_conflict =
            "[{\"deneb_tracker\":88, \"configuration_changes_handled\":["
            "{\"type_of_change\":\"material_change\",\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]}]";
        const char *with_conflict =
            "[{\"deneb_tracker\":88,\"configuration_changes_required\":["
            "{\"type_of_change\":\"material_change\",\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]}]";
        assert(strlen(no_conflict) == strlen(with_conflict));

        fp = fopen(DENEB_PENDING_JOB_PATH, "wb");
        assert(fp != NULL);
        assert(fwrite(no_conflict, 1, strlen(no_conflict), fp) == strlen(no_conflict));
        assert(fclose(fp) == 0);
        assert(stat(DENEB_PENDING_JOB_PATH, &before_st) == 0);
        assert(!deneb_pending_job_file_has_conflict_default());

        fp = fopen(DENEB_PENDING_JOB_PATH, "wb");
        assert(fp != NULL);
        assert(fwrite(with_conflict, 1, strlen(with_conflict), fp) == strlen(with_conflict));
        assert(fclose(fp) == 0);
        times[0] = before_st.st_atim;
        times[1] = before_st.st_mtim;
        assert(utimensat(AT_FDCWD, DENEB_PENDING_JOB_PATH, times, 0) == 0);
        assert(deneb_pending_job_file_has_conflict_default());
    }

    deneb_pending_job_file_clear_default();
}

static void test_nondefault_nozzle_registration(void)
{
    char dir[] = "/tmp/deneb-registration-nozzle-XXXXXX";
    char uci[sizeof(dir) + sizeof("/uci")];
    char path[sizeof(dir) + sizeof("/test.gcode")];
    deneb_pending_job_registration_t registration;
    assert(getenv("PATH"));
    char *old_path = strdup(getenv("PATH"));

    assert(old_path && mkdtemp(dir));
    snprintf(uci, sizeof(uci), "%s/uci", dir);
    snprintf(path, sizeof(path), "%s/test.gcode", dir);
    FILE *f = fopen(uci, "w");
    assert(f);
    fputs("#!/bin/sh\n[ \"$2\" = show ] && echo \"$3=section\"\n"
          "[ \"$3\" != " DENEB_PROFILE_SECTION "nozzle_size ] || echo 0.6\n", f);
    assert(fclose(f) == 0 && chmod(uci, 0700) == 0);
    assert(setenv("PATH", dir, 1) == 0);

    f = fopen(path, "w");
    assert(f);
    fputs("; nozzle_size=0.4\n", f);
    assert(fclose(f) == 0);
    assert(deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 123,
                                                  &registration) == 0);
    assert(registration.change_count == 1 && !registration.should_start_immediately);
    assert(registration.job.print_core_change_required);
    assert(!strcmp(registration.job.origin_nozzle_id, "0.6 mm"));
    assert(!strcmp(registration.job.nozzle_id, "0.4 mm"));

    f = fopen(path, "w");
    assert(f);
    fputs("; nozzle_size=0.6\n", f);
    assert(fclose(f) == 0);
    assert(deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 124,
                                                  &registration) == 0);
    assert(!registration.change_count && registration.should_start_immediately);

    static const struct { const char *diameter, *id; int mismatch; } sizes[] = {
        {"0.60", "0.6 mm", 0}, {"0.600", "0.6 mm", 0},
        {"0.40", "0.4 mm", 1}, {"0.4000", "0.4 mm", 1},
        {"0.80", "0.8 mm", 1}, {"0.250", "0.25 mm", 1},
        {"0.50", "0.50 mm", 1}, {"0.500", "0.500 mm", 1},
        {"0.6001", "0.6001 mm", 1},
        {"0.600000000000000000000", "0.6 mm", 0},
        {"0.60000000000000000000001", "0.600000000000000... mm", 1},
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        f = fopen(path, "w");
        assert(f);
        fprintf(f, ";START_OF_HEADER\n;EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:%s\n"
                   ";END_OF_HEADER\nG1 X1\n", sizes[i].diameter);
        assert(fclose(f) == 0);
        assert(!deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 124,
                                                       &registration));
        assert(registration.should_start_immediately == !sizes[i].mismatch);
        assert(registration.job.print_core_change_required == sizes[i].mismatch);
        assert(!strcmp(registration.job.nozzle_id, sizes[i].id));
    }

    const char *const keys[] = {"print_core_id", "nozzle_size", "EXTRUDER_TRAIN.0.NOZZLE.DIAMETER"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        /* Put the first digit that does not fit in the next read. */
        f = fopen(path, "w");
        assert(f);
        fprintf(f, ";%*s%s:0.6000000000000000000001\nG1 X1\n",
                4096 - 25 - (int)strlen(keys[i]), "", keys[i]);
        assert(fclose(f) == 0);
        assert(!deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 124,
                                                       &registration));
        assert(!registration.should_start_immediately && registration.job.print_core_change_required);
        assert(strstr(registration.job.nozzle_id, "..."));
    }

    /* The scan limit can also split a requirement. No further read can
     * recover its last digit, so this is still an unknown requirement. */
    f = fopen(path, "w");
    assert(f);
    const char *prefix = ";EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.6";
    fprintf(f, "%*s%s1\n", DENEB_METADATA_SCAN_LIMIT - (int)strlen(prefix), "", prefix);
    assert(fclose(f) == 0);
    assert(!deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 124, &registration));
    assert(!registration.should_start_immediately && registration.job.print_core_change_required);

    /* Two materials of one type. The question before the print must tell
     * them apart. */
    f = fopen(path, "w");
    assert(f);
    fputs("; nozzle_size=0.6\n; material_guid=3ee70a86-77d8-4b87-8005-e4a1bc57d2ce\n", f);
    assert(fclose(f) == 0);
    assert(deneb_pending_job_registration_prepare(path, NULL, NULL, NULL, 125,
                                                  &registration) == 0);
    assert(registration.change_count == 1 && !registration.should_start_immediately);
    assert(!strcmp(registration.job.origin_material_name, "Generic PLA"));
    assert(!strcmp(registration.job.target_material_name, "Ultimaker PLA Black"));
    /* Cura gets the parts of the name from the job record. */
    deneb_pending_job_registration_t registered = registration;
    char json[4096];
    assert(deneb_pending_job_serialize(&registered.job, json, sizeof(json)) > 0);
    assert(strstr(json, "\"brand\":\"Ultimaker\",\"material\":\"PLA\",\"color\":\"Black\""));

    /* The prime of an accepted job presses for this nozzle, not for 0.4 mm. */
    f = fopen(path, "w");
    assert(f);
    fputs("G280\n", f);
    assert(fclose(f) == 0);
    static deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[256], reply[256], line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_job_control_accept(&svc, &cmd, reply, sizeof(reply)) == 0);
    static const char *const prime[] = {
        "G0 Z2 F9000", "G92 E0", "G1 E7.65 F112.5", "G1 E8.5 Z6 F225", "G0 Z6.1 F1.2",
        "G92 E0", "G1 E-6.5 F900", "G0 Z6.2 F2.4", "G91", "G0 Y10 F1200",
        "G90", "G0 Z2 F1200", "G0 F9000"
    };
    for (size_t i = 0; i < sizeof(prime) / sizeof(prime[0]); i++) {
        assert(deneb_gcode_stream_next(&svc.job_stream, line, sizeof(line)) == 1);
        assert(strcmp(line, prime[i]) == 0);
    }
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    deneb_print_service_close(&svc);

    assert(setenv("PATH", old_path, 1) == 0);
    free(old_path);
    assert(unlink(path) == 0 && unlink(uci) == 0 && rmdir(dir) == 0);
}

static const char *older_material(void)
{
    static deneb_print_profile_materials_t materials;
    assert(!deneb_print_profile_read_materials(&materials));
    return materials.older;
}

static void test_unconfirmed_material_registration(void)
{
    static const char abs[] = "60636bb4-518f-42e7-8237-fe77b194ebe0";
    static const char petg[] = "1cbfaeb3-1906-4b26-b2e7-6f777a8c197a";
    static const char pla[] = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    static const char upper[] = "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9"; /* also PLA */
    enum { STARTS, MISMATCH, UNCONFIRMED };
    static const struct { const char *selected, *older, *file; int asks; } jobs[] = {
        {pla, "", pla, STARTS}, {pla, "", abs, MISMATCH},
        {pla, abs, pla, UNCONFIRMED}, /* selected ahead of its load */
        {pla, abs, abs, UNCONFIRMED}, /* abs may be gone after more than one selection */
        {abs, abs, abs, UNCONFIRMED}, {pla, "imported", pla, UNCONFIRMED},
        {pla, abs, "", STARTS}, /* asks for no material */
        {pla, "", upper, STARTS}, {upper, "", pla, STARTS}, {pla, abs, upper, UNCONFIRMED},
        {"", "", pla, STARTS}, {"", "", abs, MISMATCH}, /* no selection yet */
    };
    static const struct { const char *instruction; int lost_reply, saved; } answers[] = {
        {DENEB_COMMAND_VERB_ABORT, 0, 0}, {DENEB_PRINT_REQ_PREPARE, 1, 0}, {DENEB_PRINT_REQ_PREPARE, 0, 1},
    };
    char dir[] = "/tmp/deneb-registration-material-XXXXXX", cwd[PATH_MAX], path[PATH_MAX + 40];
    char *old_path = strdup(getenv("PATH"));
    assert(old_path && getcwd(cwd, sizeof(cwd)) && mkdtemp(dir) && !chdir(dir));
    snprintf(path, sizeof(path), "%s:%s", dir, old_path);
    assert(!setenv("PATH", path, 1));
    /* One file for each option. A save takes effect with its commit. */
    FILE *f = fopen("uci", "w");
    assert(f);
    fputs("#!/bin/sh\ncase $2 in\n"
          "show)\n"
          "    [ ! -e unreadable ] || exit 1\n"
          "    echo \"$3=section\"\n"
          "    for option in \"$3\".*; do\n"
          "        [ ! -s \"$option\" ] || echo \"$option='$(cat \"$option\")'\"\n"
          "    done\n"
          "    [ ! -e change ] || { rm change; echo " DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID
          " > " DENEB_PROFILE_MATERIAL_KEY "; : > " DENEB_PROFILE_NOZZLE_MATERIAL_KEY "; }\n"
          "    exit ;;\n"
          "get) exit 1 ;;\nesac\n"
          "[ \"$4\" != set ] || { echo \"$5\" >> \"$3/" DENEB_PROFILE_CONFIG "\"; exit; }\n"
          "while IFS='=' read -r option value; do\n"
          "    if [ \"$value\" ]; then echo \"$value\" > \"$option\"; else rm -f \"$option\"; fi\n"
          "done < \"$3/$5\"\n", f);
    assert(!fclose(f) && !chmod("uci", 0700));

    pending_dispatch_fake_t fake;
    const deneb_pending_job_dispatch_ops_t ops = {
        &fake, pending_dispatch_fake_start_allowed, pending_dispatch_fake_abort, pending_dispatch_fake_job
    };
    for (size_t i = 0; i < sizeof(jobs) / sizeof(jobs[0]); ++i) {
        for (size_t answer = 0; answer < sizeof(answers) / sizeof(answers[0]); ++answer) {
            f = fopen(DENEB_PROFILE_MATERIAL_KEY, "w");
            assert(f && fputs(jobs[i].selected, f) >= 0 && !fclose(f));
            f = fopen(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, "w");
            assert(f && fputs(jobs[i].older, f) >= 0 && !fclose(f));
            f = fopen("test.gcode", "w");
            assert(f && fprintf(f, *jobs[i].file ? "; material_guid=%s\nG28\n" : "G28\n", jobs[i].file) > 0 &&
                   !fclose(f));
            deneb_pending_job_registration_t job;
            assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 321, &job));
            assert(job.should_start_immediately == (jobs[i].asks == STARTS));
            assert(job.job.material_change_required == (jobs[i].asks != STARTS));
            assert(!strcmp(job.job.material_guid, *jobs[i].file ? jobs[i].file : jobs[i].selected));
            if (jobs[i].asks == STARTS)
                break;

            /* The question names what is loaded only if that is certain. */
            int lock = -1;
            deneb_pending_job_file_t shown;
            assert(!deneb_pending_job_registration_write_default(&job, &lock) && lock == -1);
            assert(!deneb_pending_job_file_load_conflict_default(&shown));
            assert(!strcmp(shown.material.loaded, jobs[i].asks == MISMATCH ? "Generic PLA" : ""));
            assert(!strcmp(shown.material.target_id, jobs[i].file));

            fake = (pending_dispatch_fake_t){ .start_allowed = 1, .lost_reply = answers[answer].lost_reply };
            assert(deneb_pending_job_dispatch_conflict(&shown, answers[answer].instruction, &ops) ==
                   (answers[answer].lost_reply ? DENEB_COMMAND_UNCONFIRMED : 0));
            assert(!deneb_pending_job_file_clear_default());
            /* One accepted Continue says that the material of the file is
             * loaded. That settles only a selection of the same material. */
            bool settled = answers[answer].saved && !strcasecmp(jobs[i].selected, jobs[i].file);
            assert(!strcmp(older_material(), settled ? "" : jobs[i].older));
            assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 322, &job));
            assert(job.should_start_immediately == settled);
        }
    }

    /* Another selection while the question is open: Continue is about the
     * material of the file, so the new selection stays unconfirmed. */
    deneb_pending_job_registration_t job;
    int lock = -1;
    f = fopen("test.gcode", "w");
    assert(f && fprintf(f, "; material_guid=%s\nG28\n", pla) > 0 && !fclose(f));
    f = fopen(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, "w");
    assert(f && fprintf(f, "%s\n", abs) > 0 && !fclose(f));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 323, &job));
    assert(!deneb_pending_job_registration_write_default(&job, &lock));
    f = fopen(DENEB_PROFILE_MATERIAL_KEY, "w");
    assert(f && fprintf(f, "%s\n", petg) > 0 && !fclose(f));
    fake = (pending_dispatch_fake_t){ .start_allowed = 1 };
    assert(!deneb_pending_job_dispatch_default(DENEB_PRINT_REQ_PREPARE, &ops) && fake.job_calls == 1);
    assert(!access(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, F_OK));
    assert(!deneb_pending_job_file_clear_default());

    /* The person selects PLA, already in the nozzle, while a PETG job is
     * registered. PETG was never confirmed, before or after that. */
    f = fopen("change", "w");
    assert(f && !fclose(f) && !strcmp(older_material(), abs));
    assert(!strcmp(older_material(), "")); /* the change above came after one read */
    f = fopen(DENEB_PROFILE_MATERIAL_KEY, "w");
    assert(f && fputs(petg, f) >= 0 && !fclose(f));
    f = fopen(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, "w");
    assert(f && fputs(abs, f) >= 0 && !fclose(f));
    f = fopen("test.gcode", "w");
    assert(f && fprintf(f, "; material_guid=%s\nG28\n", petg) > 0 && !fclose(f));
    f = fopen("change", "w");
    assert(f && !fclose(f));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 324, &job));
    assert(access("change", F_OK) && job.job.material_change_required);
    assert(!*job.job.origin_material_guid);

    /* Settings that cannot be read confirm nothing, not even the default. */
    f = fopen("test.gcode", "w");
    assert(f && fprintf(f, "; material_guid=%s\nG28\n", pla) > 0 && !fclose(f));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 325, &job));
    assert(job.should_start_immediately);
    f = fopen("unreadable", "w");
    assert(f && !fclose(f));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 326, &job));
    assert(job.job.material_change_required && !*job.job.origin_material_guid);
    f = fopen(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, "w");
    assert(f && fputs(abs, f) >= 0 && !fclose(f));
    deneb_settings_confirm_material(pla);
    assert(deneb_settings_unconfirm_material() && deneb_settings_confirm_load());
    assert(!unlink("unreadable") && !strcmp(older_material(), abs));

    /* The same without a free file handle for the answer. The caller uses the
     * nozzle size for a jog even then. */
    deneb_print_profile_materials_t kept;
    struct rlimit files, none;
    assert(!getrlimit(RLIMIT_NOFILE, &files));
    none = files;
    none.rlim_cur = 3;
    memset(&kept, 'x', sizeof(kept));
    assert(!setrlimit(RLIMIT_NOFILE, &none));
    int unread = deneb_settings_read_materials(&kept);
    assert(!setrlimit(RLIMIT_NOFILE, &files));
    assert(unread && !*kept.nozzle && !*kept.confirmed && !*kept.older);
    assert(!strcmp(kept.selected, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    assert(deneb_print_profile_nozzle_size_ratio(kept.nozzle) == 1.0f);

    /* A confirmed load leaves nothing of the older material. */
    assert(!deneb_settings_confirm_load() && !strcmp(older_material(), ""));
    assert(!deneb_settings_confirm_load() && !strcmp(older_material(), ""));
    f = fopen(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, "w");
    assert(f && fputs(abs, f) >= 0 && !fclose(f));

    /* After an unload the selected material is not loaded any more. The
     * record of an older one stays, because its rest is still in the nozzle. */
    assert(!deneb_settings_unconfirm_material() && !strcmp(older_material(), abs));
    assert(!unlink(DENEB_PROFILE_NOZZLE_MATERIAL_KEY));
    f = fopen(DENEB_PROFILE_MATERIAL_KEY, "w");
    assert(f && fputs(pla, f) >= 0 && !fclose(f));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 327, &job));
    assert(job.should_start_immediately);
    assert(!deneb_settings_unconfirm_material() && !strcmp(older_material(), pla));
    assert(!deneb_pending_job_registration_prepare("test.gcode", NULL, NULL, NULL, 328, &job));
    assert(!job.should_start_immediately && job.job.material_change_required);
    assert(!*job.job.origin_material_guid);
    deneb_settings_confirm_material(pla);
    assert(!strcmp(older_material(), ""));

    /* A selection that is no GUID counts as the default material, and so does
     * its record: a record that names nothing would not be one. */
    f = fopen(DENEB_PROFILE_MATERIAL_KEY, "w");
    assert(f && fputs("PLA", f) >= 0 && !fclose(f));
    assert(!deneb_settings_unconfirm_material());
    assert(!strcmp(older_material(), DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    assert(!unlink(DENEB_PROFILE_NOZZLE_MATERIAL_KEY));

    assert(!unlink("uci") && !unlink("test.gcode") && !unlink(DENEB_PROFILE_MATERIAL_KEY));
    assert(access(DENEB_PROFILE_NOZZLE_MATERIAL_KEY, F_OK));
    assert(!chdir(cwd) && !rmdir(dir) && !setenv("PATH", old_path, 1));
    free(old_path);
}

static void test_pending_job_registration_policy(void)
{
    const char *plain_path = "/tmp/deneb-registration-plain.gcode";
    const char *conflict_path = "/tmp/deneb-registration-conflict.gcode";
    const char *bounds_ok_path = "/tmp/deneb-registration-bounds-ok.gcode";
    const char *bounds_bad_path = "/tmp/deneb-registration-bounds-bad.gcode";
    const char *bounds_partial_path = "/tmp/deneb-registration-bounds-partial.gcode";
    deneb_pending_job_registration_t registration;
    deneb_pending_job_registration_dispatch_ops_t ops;
    pending_dispatch_fake_t fake;
    FILE *f;

    /* A printer on which nobody has selected a material yet */
    char dir[] = "/tmp/deneb-registration-policy-XXXXXX", uci[64], path[PATH_MAX];
    char *old_path = strdup(getenv("PATH"));
    assert(old_path && mkdtemp(dir));
    snprintf(uci, sizeof(uci), "%s/uci", dir);
    f = fopen(uci, "w");
    assert(f && fputs("#!/bin/sh\n[ \"$2\" = show ] && echo \"$3=section\"\n", f) >= 0);
    assert(!fclose(f) && !chmod(uci, 0700));
    snprintf(path, sizeof(path), "%s:%s", dir, old_path);
    assert(!setenv("PATH", path, 1));

    f = fopen(plain_path, "wb");
    assert(f != NULL);
    fputs("G28\n", f);
    fclose(f);

    assert(deneb_pending_job_registration_prepare(
               plain_path, NULL, NULL, NULL, 123, &registration) == 0);
    assert(registration.job.tracker == 123);
    assert(registration.change_count == 0);
    assert(registration.should_start_immediately);
    int start_lock = -1;
    assert(deneb_pending_job_registration_write_default(&registration, &start_lock) == 0);
    assert(start_lock >= 0);
    assert(deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH) < 0);
    assert(strcmp(registration.job.path, plain_path) == 0);
    assert(strcmp(registration.job.source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(registration.job.cloud_job_id[0] == '\0');

    memset(&fake, 0, sizeof(fake));
    fake.start_allowed = 1;
    ops.ctx = &fake;
    ops.start_allowed = pending_dispatch_fake_start_allowed;
    ops.send_job = pending_dispatch_fake_job;

    assert(deneb_pending_job_registration_dispatch_start(
               &registration, &ops) == 0);
    close(start_lock);
    assert(deneb_pending_job_file_clear_default() == 0);
    assert(fake.start_checks == 1);
    assert(fake.job_calls == 1);
    assert(strcmp(fake.job_path, plain_path) == 0);
    assert(strcmp(fake.job_source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(fake.job_uuid[0] != '\0');
    assert(fake.tracker == 123 && fake.attempt.high &&
           fake.attempt.high == registration.attempt.high &&
           fake.attempt.low == registration.attempt.low);
    assert(fake.job_cloud_job_id[0] == '\0');
    assert(fake.bed_target == 0.0f);
    assert(fake.nozzle_target == 0.0f);

    memset(&fake, 0, sizeof(fake));
    fake.start_allowed = 0;
    ops.ctx = &fake;
    assert(deneb_pending_job_registration_dispatch_start(
               &registration, &ops) != 0);
    assert(fake.start_checks == 1);
    assert(fake.job_calls == 0);

    memset(&fake, 0, sizeof(fake));
    fake.start_allowed = 1;
    fake.fail_job = 1;
    ops.ctx = &fake;
    assert(deneb_pending_job_registration_dispatch_start(
               &registration, &ops) != 0);
    assert(fake.start_checks == 1);
    assert(fake.job_calls == 1);

    assert(deneb_pending_job_registration_dispatch_start(NULL, &ops) != 0);
    assert(deneb_pending_job_registration_dispatch_start(
               &registration, NULL) != 0);

    f = fopen(conflict_path, "wb");
    assert(f != NULL);
    fputs("; material_guid='material-123'\n; nozzle_size=0.8\n", f);
    fclose(f);

    assert(deneb_pending_job_registration_prepare(
               conflict_path, "Digital Factory",
               "01234567-89ab-cdef-0123-456789abcdef",
               "cloud-job-456", 456, &registration) == 0);
    assert(registration.job.tracker == 456);
    assert(strcmp(registration.job.material_guid, "material-123") == 0);
    assert(!strcmp(registration.job.target_material_name, "Unknown"));
    assert(strcmp(registration.job.nozzle_id, "0.8 mm") == 0);
    assert(strcmp(registration.job.source, "Digital Factory") == 0);
    assert(strcmp(registration.job.uuid,
                  "01234567-89ab-cdef-0123-456789abcdef") == 0);
    assert(strcmp(registration.job.cloud_job_id, "cloud-job-456") == 0);
    assert(registration.change_count >= 1);
    assert(!registration.should_start_immediately);
    assert(deneb_pending_job_registration_write_default(&registration, &start_lock) == 0);
    assert(start_lock == -1);
    int queue_fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(queue_fd >= 0);
    deneb_pending_job_action_plan_t start = {
        .kind = DENEB_PENDING_JOB_ACTION_START,
        .tracker = registration.job.tracker
    };
    assert(deneb_pending_job_file_claim(queue_fd, &start) == 0);
    close(queue_fd);
    assert(deneb_pending_job_file_clear_default() == 0);

    memset(&fake, 0, sizeof(fake));
    fake.start_allowed = 1;
    ops.ctx = &fake;
    assert(deneb_pending_job_registration_dispatch_start(
               &registration, &ops) == 0);
    assert(fake.start_checks == 0);
    assert(fake.job_calls == 0);
    assert(deneb_pending_job_registration_dispatch_start(
               &registration, NULL) == 0);

    write_build_volume_fixture(
        bounds_ok_path,
        ";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
        ";PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n;PRINT.MAX.Z:100\n");
    assert(deneb_pending_job_registration_prepare(
               bounds_ok_path, "Cura", "uuid-bounds-ok", NULL, 789,
               &registration) == 0);
    assert(registration.job.tracker == 789);
    assert(strcmp(registration.job.path, bounds_ok_path) == 0);
    assert(strcmp(registration.job.source, "Cura") == 0);
    assert(strcmp(registration.job.uuid, "uuid-bounds-ok") == 0);
    assert(registration.should_start_immediately);

    write_build_volume_fixture(
        bounds_bad_path,
        ";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
        ";PRINT.MAX.X:224\n;PRINT.MAX.Y:180\n;PRINT.MAX.Z:100\n");
    assert(deneb_pending_job_registration_prepare(
               bounds_bad_path, "Cura", "uuid-bounds-bad", NULL, 790,
               &registration) != 0);
    assert(registration.failure_status_code == 422);
    assert(strstr(registration.failure_message, "build volume") != NULL);
    assert(strstr(registration.failure_message, "X max 223 mm, got 224 mm"));

    write_build_volume_fixture(
        bounds_partial_path,
        ";PRINT.MIN.X:0\n;PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n");
    assert(deneb_pending_job_registration_prepare(
               bounds_partial_path, "Digital Factory",
               "uuid-bounds-partial", "cloud-job-partial", 791,
               &registration) != 0);
    assert(registration.failure_status_code == 422);
    assert(strstr(registration.failure_message, "incomplete") != NULL);

    remove(plain_path);
    remove(conflict_path);
    remove(bounds_ok_path);
    remove(bounds_bad_path);
    remove(bounds_partial_path);
    assert(!unlink(uci) && !rmdir(dir) && !setenv("PATH", old_path, 1));
    free(old_path);
}

static void test_slicer_estimate(void)
{
    static const struct { const char *header, *duration; int seconds; } cases[] = {
        {"", "2h 48m 52s\n", 10132}, {"", "1d 3m 4s\r\n", 86584},
        {"", "4m 4s\n", 244}, {";TIME:37\n", "1d\n", 37},
        {";PRINT.TIME:42\n", "1d\n", 42},
        {"", "1h 2h\n", 0}, {"", "1m 2h\n", 0}, {"", "1m 60s\n", 0},
        {"", "24855d 3h 14m 8s\n", 0}, {"", "999999999999999999999d\n", 0},
        {"", "-2m\n", 0}, {"", "1m 2\n", 0}, {"", "2h 3s extra\n", 0},
        {"", "4m 1s", 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        FILE *f = tmpfile();
        assert(f && fputs(cases[i].header, f) >= 0);
        fputs("G1 X1\n; estimated first layer printing time (normal mode) = 20s\n"
              "; estimated printing time (silent mode) = 10m\n", f);
        /* Put the first estimate past the header, split across two reads
         * with 24 bytes of the comment on the second side. */
        if (!i)
            fprintf(f, ";%*s", DENEB_METADATA_SCAN_LIMIT, "");
        fprintf(f, "\n; estimated printing time (normal mode) = %s", cases[i].duration);
        if (!i)
            fprintf(f, "%-*s", 32768 - 4096 - 24, ";PRINT.MAX.X:900\n;TIME:30\n");
        assert(!fflush(f) && !fseek(f, 1, SEEK_SET));
        deneb_print_job_file_metadata_t meta;
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_fd(fileno(f), &meta) ==
               (cases[i].seconds ? 0 : 1));
        assert(!meta.has_bounds && meta.print_time_seconds == cases[i].seconds);
        assert(ftell(f) == 1 && !fclose(f));
    }
}

static void test_print_job_file_metadata(void)
{
    const char *path = "/tmp/deneb-print-job-metadata-test.gcode";
    deneb_print_job_file_metadata_t meta;
    deneb_print_job_upload_storage_plan_t upload_plan;
    char value[64];
    char safe[128];
    char spool_path[256];
    char bv_error[256];
    FILE *f;

    assert(strcmp(DENEB_PRINT_JOB_USB_SCAN_DIR, "/mnt/sda1") == 0);
    assert(strcmp(DENEB_PRINT_JOB_LOCAL_SCAN_DIR, "/home/3D") == 0);
    assert(strcmp(DENEB_PRINT_JOB_SPOOL_DIR, "/home/3D/deneb-uploads") == 0);
    assert(deneb_print_job_file_sanitize_name("../../cube.gcode",
                                              safe, sizeof(safe)) == 0);
    assert(strcmp(safe, "cube.gcode") == 0);
    assert(deneb_print_job_file_sanitize_name("..", safe, sizeof(safe)) == 0);
    assert(strcmp(safe, "upload.gcode") == 0);
    snprintf(safe, sizeof(safe), "\\usb\\job.gcode");
    assert(deneb_print_job_file_sanitize_name(safe, safe, sizeof(safe)) == 0);
    assert(strcmp(safe, "job.gcode") == 0);
    assert(deneb_print_job_file_spool_path("../cube.gcode", spool_path,
                                           sizeof(spool_path)) == 0);
    assert(strcmp(spool_path, DENEB_PRINT_JOB_SPOOL_DIR "/cube.gcode") == 0);
    assert(deneb_print_job_file_upload_storage_plan(
               "..\\nested\\cura cube.gcode", &upload_plan) == 0);
    assert(strcmp(upload_plan.filename, "cura cube.gcode") == 0);
    assert(strcmp(upload_plan.dest_path,
                  DENEB_PRINT_JOB_SPOOL_DIR "/cura cube.gcode") == 0);
    assert(deneb_print_job_file_upload_storage_plan(
               "", &upload_plan) == 0);
    assert(strcmp(upload_plan.filename, "upload.gcode") == 0);
    assert(strcmp(upload_plan.dest_path,
                  DENEB_PRINT_JOB_SPOOL_DIR "/upload.gcode") == 0);
    assert(deneb_print_job_file_upload_storage_plan(
               "cube.gcode", NULL) != 0);
    assert(deneb_print_job_file_has_extension("print.UFP", ".ufp"));
    assert(!deneb_print_job_file_has_extension("print.gcode", ".ufp"));
    assert(deneb_print_job_file_replace_extension(
               "print.UFP", ".gcode", safe, sizeof(safe)) == 0);
    assert(strcmp(safe, "print.gcode") == 0);
    assert(deneb_print_job_file_replace_extension(
               "a.ufp", ".gcode", safe, 8) == 0);
    assert(strcmp(safe, "a.gcode") == 0);
    errno = 0;
    assert(deneb_print_job_file_replace_extension(
               "print.UFP", ".gcode", safe, 8) != 0);
    assert(errno == ENAMETOOLONG);
    assert(safe[0] == '\0');
    errno = 0;
    assert(deneb_print_job_file_replace_extension(
               "print.UFP", ".gcode", safe, 0) != 0);
    assert(errno == EINVAL);
    assert(deneb_print_job_file_metadata_extract_value(
               "; material_guid = target-guid\n", "material_guid",
               value, sizeof(value)) == 0);
    assert(strcmp(value, "target-guid") == 0);
    assert(deneb_print_job_file_metadata_extract_value(
               "; print_core_id:\"0.6\"", "print_core_id",
               value, sizeof(value)) == 0);
    assert(strcmp(value, "0.6") == 0);
    assert(deneb_print_job_file_metadata_extract_value(
               "; material_guid='material-123'\n; nozzle_size=0.8\n",
               "nozzle_size", value, sizeof(value)) == 0);
    assert(strcmp(value, "0.8") == 0);

    deneb_print_job_file_metadata_init(&meta);
    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("; material_guid='material-123'\n; nozzle_size=0.8\n", f);
    fclose(f);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(strcmp(meta.material_guid, "material-123") == 0);
    assert(strcmp(meta.nozzle_size, "0.8") == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("; print_core_id = 0.6\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(strcmp(meta.nozzle_size, "0.6") == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";START_OF_HEADER\n"
          ";EXTRUDER_TRAIN.0.MATERIAL.GUID:"
          "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9\n"
          ";EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.4\n"
          ";PRINT.TIME:1334\n"
          ";END_OF_HEADER\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(strcmp(meta.material_guid,
                  "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9") == 0);
    assert(strcmp(meta.nozzle_size, "0.4") == 0);
    assert(meta.print_time_seconds == 1334);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";TIME:42\n;TIME_ELAPSED:1.0\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.print_time_seconds == 42);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";TIME_ELAPSED:99.0\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 1);
    /* A directory opens on Linux but cannot supply a G-code stream. */
    assert(deneb_print_job_file_metadata_load(".", &meta) < 0);

    /* Exercise streaming chunk boundaries, cross-chunk precedence, and 128 KiB limit. */
    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";EXTRUDER_TRAIN.0.MATERIAL.GUID:fallback-guid\n"
          ";nozzle_size=0.4\n;TIME:10\n", f);
    for (int i = 0; i < 4020; i++)
        fputc(';', f);
    fputs("\n;material_guid=primary-across-boundary\n"
          ";print_core_id=0.8\n;PRINT.TIME:777\n"
          ";PRINT.MIN.X:1.0\n;PRINT.MAX.Y:180.5\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(strcmp(meta.material_guid, "primary-across-boundary") == 0);
    assert(strcmp(meta.nozzle_size, "0.8") == 0);
    assert(meta.print_time_seconds == 777);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == ((1u << 0) | (1u << 4)));
    assert(meta.min_x == 1.0f && meta.max_y == 180.5f);

    /* Metadata strictly past the 128 KiB scan window must not be loaded. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 131072; i++)
        fputc(';', f);
    fputs("\n;PRINT.TIME:999\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) != 0);

    /* Unfinished bounds value and leading whitespace crossing the 4 KiB window. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 3800; i++)
        fputc(';', f);
    fputs("\n;PRINT.MAX.X:", f);
    /* Push the float value across byte 4096 while the key starts before search_limit. */
    for (int i = 0; i < 280; i++)
        fputc(' ', f);
    fputs("180.5\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 3));
    assert(meta.max_x == 180.5f);

    /* Float digits split right at byte 4096 (key < search_limit, "180" before, ".5" after). */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 3820; i++)
        fputc(';', f);
    fputs("\n;PRINT.MAX.Y:", f);
    for (int i = 0; i < 259; i++)
        fputc(' ', f);
    fputs("180.5\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 4));
    assert(meta.max_y == 180.5f);

    /* Unfinished bound exceeding the half-window carry cap fails closed. */
    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(";PRINT.MAX.X:", f);
    for (int i = 0; i < 4200; i++)
        fputc(' ', f);
    fputs("300.0\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && meta.bounds_invalid);

    /* Scientific-notation exponent split across byte 4096 ("180e" / "-2" and "180e-" / "2"). */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 3820; i++)
        fputc(';', f);
    fputs("\n;PRINT.MAX.X:", f);
    /* 3820 + 14 = 3834; add 258 spaces so "180e" ends exactly at byte 4096. */
    for (int i = 0; i < 258; i++)
        fputc(' ', f);
    fputs("180e-2\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 3));
    assert(meta.max_x > 1.79f && meta.max_x < 1.81f);

    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 3820; i++)
        fputc(';', f);
    fputs("\n;PRINT.MAX.Y:", f);
    /* 3820 + 14 = 3834; add 257 spaces so "180e-" ends exactly at byte 4096. */
    for (int i = 0; i < 257; i++)
        fputc(' ', f);
    fputs("180e-2\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 4));
    assert(meta.max_y > 1.79f && meta.max_y < 1.81f);

    /* Metadata values cut off by the 128 KiB scan limit must not be accepted as complete. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 131072 - 22; i++)
        fputc(';', f);
    /* ";material_guid=506c9f0" (22 bytes) before 131072, remainder past limit. */
    fputs(";material_guid=506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) != 0);
    assert(meta.material_guid[0] == '\0');

    /* Bounds cut off by the 128 KiB scan limit must fail closed rather than truncating. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 131072 - 15; i++)
        fputc(';', f);
    /* ";PRINT.MAX.X:25" (15 bytes) before 131072, "0.0\n" past limit. */
    fputs(";PRINT.MAX.X:250.0\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && meta.bounds_invalid);
    assert(meta.bounds_field_mask == 0);

    /* A file ending cleanly at exact 128 KiB EOF without trailing newline is accepted. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 131072 - 18; i++)
        fputc(';', f);
    fputs(";PRINT.MAX.Z:180.5", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 5));
    assert(meta.max_z == 180.5f);

    /* A complete bound whose last digit is byte 131072 followed by '\n' at byte 131073 is accepted. */
    f = fopen(path, "wb");
    assert(f != NULL);
    for (int i = 0; i < 131072 - 18; i++)
        fputc(';', f);
    fputs(";PRINT.MAX.Z:180.5\nG28\n", f);
    fclose(f);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
    assert(meta.has_bounds && !meta.bounds_invalid);
    assert(meta.bounds_field_mask == (1u << 5));
    assert(meta.max_z == 180.5f);

    /* Idle controller probe wait accounts for probe timestamp newer than publish
     * and keeps the same calm interval while a fault or error is latched. */
    {
        deneb_print_service_t probe_svc;
        deneb_print_service_init(&probe_svc);
        probe_svc.serial_ready = 1;
        probe_svc.startup_status_probe_pending = 0;
        probe_svc.last_status_probe_ms = 1050;
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 2000) == 50);
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 2050) == 0);
        probe_svc.status.fault = true;
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 2000) == 50);
        probe_svc.status.fault = false;
        probe_svc.status.state = DENEB_PRINT_STATE_ERROR;
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 2000) == 50);
        probe_svc.status.state = DENEB_PRINT_STATE_IDLE;
        probe_svc.startup_status_probe_pending = 1;
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 1100) == 0);
        probe_svc.serial_ready = 0;
        assert(deneb_print_service_idle_probe_wait_ms(&probe_svc, 1100) == -1);
    }

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("G28\n", f);
    fclose(f);
    bv_error[0] = '\0';
    assert(deneb_print_job_file_validate_build_volume_path(
               path, bv_error, sizeof(bv_error)) == 0);
    assert(bv_error[0] == '\0');

    write_build_volume_fixture(
        path,
        ";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
        ";PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n;PRINT.MAX.Z:100\n");
    assert(deneb_print_job_file_validate_build_volume_path(
               path, bv_error, sizeof(bv_error)) == 0);

    write_build_volume_fixture(
        path,
        ";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
        ";PRINT.MAX.X:224\n;PRINT.MAX.Y:180\n;PRINT.MAX.Z:100\n");
    assert(deneb_print_job_file_validate_build_volume_path(
               path, bv_error, sizeof(bv_error)) != 0);
    assert(strstr(bv_error, "build volume") != NULL);

    write_build_volume_fixture(
        path,
        ";PRINT.MIN.X:0\n;PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n");
    assert(deneb_print_job_file_validate_build_volume_path(
               path, bv_error, sizeof(bv_error)) != 0);
    assert(strstr(bv_error, "incomplete") != NULL);

    remove(path);
    deneb_print_job_file_metadata_init(&meta);
    assert(deneb_print_job_file_metadata_load(path, &meta) < 0);
    assert(deneb_print_job_file_validate_build_volume_path(
               path, bv_error, sizeof(bv_error)) != 0);
    assert(strstr(bv_error, "read print job file") != NULL);
}

static void test_crc_and_packet(void)
{
    uint8_t packet[256];
    size_t written = 0;

    assert(deneb_crc16_ccitt((const uint8_t *)"123456789", 9) == 0x29b1);
    assert(deneb_marlin_packet_encode(7, "M105", packet, sizeof(packet), &written) == 0);
    assert(written == 10);
    assert(packet[0] == 0xff);
    assert(packet[1] == 0xff);
    assert(packet[2] == 7);
    assert(packet[3] == 4);
    assert(memcmp(packet + 4, "M105", 4) == 0);
    assert(((uint16_t)packet[8] << 8 | packet[9]) ==
           deneb_crc16_ccitt(packet + 2, 6));
}

static void test_material_catalog_helpers(void)
{
    char material_path[256] = "/tmp/deneb-material-catalog-test.xml";
    const char *catalog_dir = "/tmp/deneb-material-catalog";
    const char *import_dir = "/tmp/deneb-material-import";
    const char *import_nested_dir = "/tmp/deneb-material-import/nested";
    const char *import_path = "/tmp/deneb-material-import/nested/profile.material";
    const char *ignored_path = "/tmp/deneb-material-import/nested/readme.txt";
    const char *guid = "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9";
    char parsed_guid[64];
    char tag_value[64];
    char *body = NULL;
    size_t body_len = 0;
    int imported = 0;
    int version = -1;
    FILE *f;

    assert(strcmp(DENEB_MATERIAL_CATALOG_DIR, "/home/3D/deneb-materials") == 0);
    assert(strcmp(DENEB_MATERIAL_IMPORT_USB_ROOT, "/mnt/sda1") == 0);
    assert(DENEB_MATERIAL_IMPORT_MAX_DEPTH == 4);
    assert(deneb_material_catalog_file_is_candidate("profile.xml"));
    assert(deneb_material_catalog_file_is_candidate("profile.fdm_material"));
    assert(deneb_material_catalog_file_is_candidate("profile.material"));
    assert(!deneb_material_catalog_file_is_candidate("profile.txt"));
    assert(!deneb_material_catalog_file_is_candidate("profile"));
    assert(!deneb_material_catalog_file_is_candidate(""));
    assert(!deneb_material_catalog_file_is_candidate(NULL));
    assert(deneb_material_catalog_copy_tag_value("<GUID> abc </GUID>",
                                                 "GUID", tag_value,
                                                 sizeof(tag_value)) == 0);
    assert(strcmp(tag_value, "abc") == 0);
    assert(deneb_material_catalog_guid_is_safe(guid));
    assert(!deneb_material_catalog_guid_is_safe("../bad-guid"));

    remove("/tmp/deneb-material-catalog/506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9.json");
    rmdir(catalog_dir);
    remove(import_path);
    remove(ignored_path);
    rmdir(import_nested_dir);
    rmdir(import_dir);
    assert(mkdir(import_dir, 0755) == 0);
    assert(mkdir(import_nested_dir, 0755) == 0);
    f = fopen(import_path, "wb");
    assert(f != NULL);
    fprintf(f, "<fdmmaterial><metadata><GUID>%s</GUID><version>7</version>"
            "</metadata></fdmmaterial>", guid);
    fclose(f);
    f = fopen(ignored_path, "wb");
    assert(f != NULL);
    fputs("not a material profile", f);
    fclose(f);
    assert(deneb_material_catalog_import_tree(import_dir, catalog_dir,
                                              DENEB_MATERIAL_IMPORT_MAX_DEPTH,
                                              &imported) == 0);
    assert(imported == 1);
    remove("/tmp/deneb-material-catalog/506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9.json");
    rmdir(catalog_dir);
    remove(import_path);
    remove(ignored_path);
    rmdir(import_nested_dir);
    rmdir(import_dir);

    f = fopen(material_path, "wb");
    assert(f != NULL);
    fprintf(f, "<fdmmaterial><metadata><GUID>%s</GUID><version>7</version>"
            "</metadata></fdmmaterial>", guid);
    fclose(f);

    assert(deneb_material_catalog_parse_file(material_path, parsed_guid,
                                             sizeof(parsed_guid),
                                             &version) == 0);
    assert(strcmp(parsed_guid, guid) == 0);
    assert(version == 7);
    mode_t old_mask = umask(0);
    assert(deneb_material_catalog_store_file(material_path, catalog_dir,
                                             parsed_guid, sizeof(parsed_guid),
                                             &version) == 0);
    umask(old_mask);
    struct stat record;
    assert(stat("/tmp/deneb-material-catalog/506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9.json",
                &record) == 0);
    assert((record.st_mode & 0777) == 0644);
    const deneb_material_identity_t builtin = {"builtin", 3};
    assert(deneb_material_catalog_build_response(&builtin, 1, catalog_dir, &body,
                                                 &body_len) == 0);
    assert(body_len == strlen(body));
    assert(strstr(body, "[{\"guid\":\"builtin\",\"version\":3},{") == body);
    assert(strstr(body, guid) != NULL);
    free(body);

    snprintf(material_path, sizeof(material_path), "%s/uploaded.material",
             import_dir);
    assert(mkdir(import_dir, 0755) == 0);
    f = fopen(material_path, "wb");
    assert(f != NULL);
    fputs("<GUID>abcdefabcdefabcdefabcdefabcdefab</GUID>"
          "<version>7</version>", f);
    fclose(f);
    assert(deneb_material_catalog_store_uploaded_file_to_dir(
               material_path, catalog_dir, parsed_guid, sizeof(parsed_guid),
               &version) == 0);
    assert(strcmp(parsed_guid, "abcdefabcdefabcdefabcdefabcdefab") == 0);
    assert(version == 7);
    assert(access(material_path, F_OK) != 0);

    snprintf(material_path, sizeof(material_path), "%s/bad-upload.material",
             import_dir);
    f = fopen(material_path, "wb");
    assert(f != NULL);
    fputs("<GUID>bad</GUID><version>1</version>", f);
    fclose(f);
    assert(deneb_material_catalog_store_uploaded_file_to_dir(
               material_path, catalog_dir, parsed_guid, sizeof(parsed_guid),
               &version) != 0);
    assert(access(material_path, F_OK) != 0);
    remove("/tmp/deneb-material-catalog/abcdefabcdefabcdefabcdefabcdefab.json");
    rmdir(catalog_dir);
    rmdir(import_dir);

    snprintf(material_path, sizeof(material_path),
             "/tmp/deneb-material-catalog-test.xml");
    f = fopen(material_path, "wb");
    assert(f != NULL);
    fprintf(f, "<fdmmaterial><metadata><GUID>%s</GUID><version>7x</version>"
            "</metadata></fdmmaterial>", guid);
    fclose(f);
    assert(deneb_material_catalog_parse_file(material_path, parsed_guid,
                                             sizeof(parsed_guid),
                                             &version) != 0);
    remove("/tmp/deneb-material-catalog/506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9.json");
    rmdir(catalog_dir);
    remove(material_path);
}

static void test_material_catalog_scan_boundaries(void)
{
    const char *path = "/tmp/deneb-material-scan.xml";
    const char *guid = "506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9";
    char parsed_guid[64];
    char fields[96];
    int version;
    FILE *f = fopen(path, "wb");

    assert(f != NULL);
    /* The version opener and closer straddle separate read boundaries. */
    fprintf(f, "%*s<version>\t+7 %*s</version><GUID>\n%*s%s\t</GUID>",
            508, "", 502, "", 620, "", guid);
    assert(fclose(f) == 0);
    assert(deneb_material_catalog_parse_file(path, parsed_guid,
                                            sizeof(parsed_guid), &version) == 0);
    assert(strcmp(parsed_guid, guid) == 0 && version == 7);

    int fields_len = snprintf(fields, sizeof(fields), "<GUID>%s</GUID>"
                              "<version>8</version>", guid);
    assert(fields_len > 0 && (size_t)fields_len < sizeof(fields));

    /* A pipe exposes how much input the parser consumes beyond the metadata. */
    int material_pipe[2];
    char material[4096];
    char pipe_path[64];
    const char suffix[] = "</description></material>";
    int prefix_len = snprintf(material, sizeof(material),
                              "<material>%s<description>", fields);
    assert(prefix_len > 0 && (size_t)prefix_len < 512);
    memset(material + prefix_len, 'x', sizeof(material) - (size_t)prefix_len);
    memcpy(material + sizeof(material) - (sizeof(suffix) - 1),
           suffix, sizeof(suffix) - 1);
    assert(pipe(material_pipe) == 0);
    assert(write(material_pipe[1], material, sizeof(material)) == (ssize_t)sizeof(material));
    assert(close(material_pipe[1]) == 0);
    snprintf(pipe_path, sizeof(pipe_path), "/proc/self/fd/%d", material_pipe[0]);
    assert(deneb_material_catalog_parse_file(pipe_path, parsed_guid,
                                            sizeof(parsed_guid), &version) < 0);
    assert(deneb_material_catalog_parse_fd(material_pipe[0], parsed_guid,
                                          sizeof(parsed_guid), &version) == 0);
    assert(strcmp(parsed_guid, guid) == 0 && version == 8);
    assert(read(material_pipe[0], material, sizeof(material)) == (ssize_t)sizeof(material) - 512);
    assert(close(material_pipe[0]) == 0);

    for (int past_limit = 0; past_limit <= 1; ++past_limit) {
        f = fopen(path, "wb");
        assert(f != NULL);
        fprintf(f, "%*s%s", 128 * 1024 - fields_len + past_limit, "", fields);
        assert(fclose(f) == 0);
        int result = deneb_material_catalog_parse_file(path, parsed_guid,
                                                       sizeof(parsed_guid),
                                                       &version);
        if (past_limit) {
            assert(result != 0);
        } else {
            assert(result == 0);
            assert(strcmp(parsed_guid, guid) == 0 && version == 8);
        }
    }

    const char *invalid_suffixes[] = {
        "",
        "<version>7</versio",
        "<version> </version><version>9</version>",
    };
    for (size_t i = 0; i < sizeof(invalid_suffixes) / sizeof(*invalid_suffixes); ++i) {
        f = fopen(path, "wb");
        assert(f != NULL);
        fprintf(f, "<GUID>%s</GUID>%s", guid, invalid_suffixes[i]);
        assert(fclose(f) == 0);
        assert(deneb_material_catalog_parse_file(path, parsed_guid,
                                                sizeof(parsed_guid), &version) != 0);
    }
    f = fopen(path, "wb");
    assert(f != NULL);
    fprintf(f, "<GUID>%s</GUID>%c<version>7</version>", guid, 0);
    assert(fclose(f) == 0);
    assert(deneb_material_catalog_parse_file(path, parsed_guid,
                                            sizeof(parsed_guid), &version) != 0);
    assert(remove(path) == 0);
}

static void test_macro_safety(void)
{
    char path[256];
    const char *macro_dir = "/tmp/deneb-macro-override";
    const char *macro_path = "/tmp/deneb-macro-override/init.gcode";
    FILE *f;

    assert(strcmp(DENEB_PRINTSVC_MACRO_DIR,
                  "/etc/deneb/marlindriver/gcode") == 0);
    assert(deneb_macro_resolve("missing-test-only.gcode",
                               path, sizeof(path)) != 0);
    assert(deneb_macro_name_is_safe("init.gcode"));
    assert(!deneb_macro_name_is_safe("init.gcode.bak"));
    assert(!deneb_macro_name_is_safe("gcode"));
    assert(!deneb_macro_name_is_safe("init.GCODE"));
    assert(deneb_macro_resolve("../init.gcode", path, sizeof(path)) != 0);
    assert(deneb_macro_resolve("/tmp/init.gcode", path, sizeof(path)) != 0);
    assert(deneb_macro_resolve("dir\\init.gcode", path, sizeof(path)) != 0);

    remove(macro_path);
    rmdir(macro_dir);
    assert(mkdir(macro_dir, 0755) == 0);
    assert(deneb_macro_resolve_from_dir("init.gcode", macro_dir,
                                        path, sizeof(path)) != 0);

    f = fopen(macro_path, "wb");
    assert(f != NULL);
    fputs("M105\n", f);
    fclose(f);
    assert(deneb_macro_resolve_from_dir("init.gcode", macro_dir,
                                        path, sizeof(path)) == 0);
    assert(strcmp(path, macro_path) == 0);
    assert(deneb_macro_resolve_from_dir("init.gcode", macro_dir,
                                        path, 8) != 0);
    assert(deneb_macro_resolve_from_dir("../init.gcode", macro_dir,
                                        path, sizeof(path)) != 0);
    remove(macro_path);
    assert(deneb_macro_resolve_from_dir("init.gcode", macro_dir,
                                        path, sizeof(path)) != 0);
    remove(macro_path);
    rmdir(macro_dir);
}

static void test_system_language_helpers(void)
{
    char value[32];
    char cmd[160];
    const deneb_system_language_choice_t *choice;

    assert(strcmp(DENEB_SYSTEM_LANGUAGE_DEFAULT, "en") == 0);
    assert(strcmp(DENEB_SYSTEM_LANGUAGE_READ_COMMAND,
                  "uci -q get deneb.system.language 2>/dev/null") == 0);
    assert(deneb_system_language_choice_count() == 7);
    choice = deneb_system_language_choice(4);
    assert(choice != NULL);
    assert(strcmp(choice->code, "zh-Hans") == 0);
    assert(strcmp(choice->label_key, "language.zh_Hans") == 0);
    assert(deneb_system_language_choice(99) == NULL);
    assert(deneb_system_language_code_is_valid("en"));
    assert(deneb_system_language_code_is_valid("en-1337"));
    assert(!deneb_system_language_code_is_valid(""));
    assert(!deneb_system_language_code_is_valid("en;reboot"));
    deneb_system_language_copy_or_default("de\n", value, sizeof(value));
    assert(strcmp(value, "de") == 0);
    deneb_system_language_copy_or_default("missing", value, sizeof(value));
    assert(strcmp(value, DENEB_SYSTEM_LANGUAGE_DEFAULT) == 0);
    assert(deneb_system_language_format_save_command("fr", cmd,
                                                     sizeof(cmd)) == 0);
    assert(strstr(cmd, "deneb.system.language='fr'") != NULL);
    assert(deneb_system_language_format_save_command("fr", cmd, 12) != 0);
    assert(deneb_system_language_format_save_command("bad", cmd,
                                                     sizeof(cmd)) != 0);
}

static void test_diagnostics_log_side_by_side_fields(void)
{
    const char *path = "/tmp/deneb-printsvc-diagnostics-test.log";
    deneb_status_t status;
    deneb_command_t cmd;
    char buf[4096];
    FILE *f;
    size_t n;

    remove(path);
    deneb_status_init(&status);
    status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(status.req, sizeof(status.req), "%s", DENEB_COMMAND_VERB_JOB);
    snprintf(status.file, sizeof(status.file), "cube.gcode");
    status.head_t_cur = 201.0f;
    status.head_t_set = 210.0f;
    status.bed_t_cur = 59.0f;
    status.bed_t_set = 60.0f;
    status.flow_ack = 12;
    status.flow_resend = 1;
    status.flow_reject = 2;
    status.flow_inflight = 3;
    status.job_queue_depth = 1;
    status.job_line_number = 42;
    status.command_latency_ms = 7;
    status.planner_starvation_count = 4;
    status.position_report_count = 5;
    status.finish_drain_ticks = 6;
    status.finish_stable_reports = 2;
    snprintf(status.firmware, sizeof(status.firmware), "Apr 30 2020");
    snprintf(status.machine_type, sizeof(status.machine_type), "E2");
    status.pcb_id = 4;
    status.pcb_id_valid = true;
    snprintf(status.flow_last_response, sizeof(status.flow_last_response),
             "r000000");

    assert(deneb_command_parse("PAUSE<{}", &cmd) == 0);
    assert(deneb_diagnostics_log_open(path) == 0);
    deneb_diagnostics_log_status(&status, 1);
    deneb_diagnostics_log_command(&cmd, 0, 7);
    deneb_diagnostics_log_close();

    f = fopen(path, "rb");
    assert(f != NULL);
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    assert(strstr(buf, "event=status") != NULL);
    assert(strstr(buf, "stock.req=\"JOB\"") != NULL);
    assert(strstr(buf, "stock.file=\"cube.gcode\"") != NULL);
    assert(strstr(buf, "stock.firmware=\"Apr 30 2020\"") != NULL);
    assert(strstr(buf, "stock.machineType=\"E2\"") != NULL);
    assert(strstr(buf, "stock.pcbId=4") != NULL);
    assert(strstr(buf, "stock.pcbIdValid=1") != NULL);
    assert(strstr(buf, "native.phase=printing") != NULL);
    assert(strstr(buf, "serial.ack=12") != NULL);
    assert(strstr(buf, "serial.resend=1") != NULL);
    assert(strstr(buf, "serial.reject=2") != NULL);
    assert(strstr(buf, "serial.lastFlowResponse=\"r000000\"") != NULL);
    assert(strstr(buf, "native.queueDepth=1") != NULL);
    assert(strstr(buf, "native.jobLine=42") != NULL);
    assert(strstr(buf, "native.commandLatencyMs=7") != NULL);
    assert(strstr(buf, "native.plannerStarvation=4") != NULL);
    assert(strstr(buf, "native.positionReports=5") != NULL);
    assert(strstr(buf, "native.finishDrainTicks=6") != NULL);
    assert(strstr(buf, "native.finishStableReports=2") != NULL);
    assert(strstr(buf, "event=command") != NULL);
    assert(strstr(buf, "command.verb=\"PAUSE\"") != NULL);
    remove(path);
}

static int count_substrings(const char *text, const char *needle)
{
    int count = 0;
    const char *p = text;

    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += strlen(needle);
    }

    return count;
}

static void test_diagnostics_log_throttles_hot_path_counters(void)
{
    const char *path = "/tmp/deneb-printsvc-diagnostics-throttle-test.log";
    deneb_status_t status;
    char buf[8192];
    FILE *f;
    size_t n;

    remove(path);
    deneb_status_init(&status);
    status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(status.req, sizeof(status.req), "%s", DENEB_COMMAND_VERB_JOB);
    snprintf(status.file, sizeof(status.file), "long-print.gcode");
    status.flow_ack = 1;
    status.flow_inflight = 1;
    status.job_line_number = 1;

    assert(deneb_diagnostics_log_open(path) == 0);
    deneb_diagnostics_log_status(&status, 1);

    status.flow_ack = 200;
    status.flow_inflight = 3;
    snprintf(status.flow_last_response, sizeof(status.flow_last_response),
             "o010AAA");
    status.job_line_number = 200;
    status.command_latency_ms = 18;
    deneb_diagnostics_log_status(&status, 0);

    status.flow_ack = 201;
    status.flow_inflight = 2;
    snprintf(status.flow_last_response, sizeof(status.flow_last_response),
             "o020BBB");
    status.job_line_number = 201;
    status.command_latency_ms = 19;
    deneb_diagnostics_log_status(&status, 0);

    status.flow_resend = 1;
    deneb_diagnostics_log_status(&status, 0);
    deneb_diagnostics_log_close();

    f = fopen(path, "rb");
    assert(f != NULL);
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    assert(count_substrings(buf, "event=status") == 2);
    assert(strstr(buf, "serial.ack=1") != NULL);
    assert(strstr(buf, "serial.ack=201") != NULL);
    assert(strstr(buf, "serial.resend=1") != NULL);
    remove(path);
}

static void test_diagnostics_log_truncates_oversized_file(void)
{
    const char *path = "/tmp/deneb-printsvc-diagnostics-truncate-test.log";
    FILE *f;
    long size;

    remove(path);
    f = fopen(path, "wb");
    assert(f != NULL);
    assert(fseek(f, 1024L * 1024L + 16L, SEEK_SET) == 0);
    assert(fputc('\n', f) != EOF);
    fclose(f);

    assert(deneb_diagnostics_log_open(path) == 0);
    deneb_diagnostics_log_close();

    f = fopen(path, "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    size = ftell(f);
    fclose(f);

    assert(size > 0);
    assert(size < 1024L * 1024L);
    remove(path);
}

static void test_abort_clears_status(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];

    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "cube.gcode");
    svc.abort_requested = 1;
    assert(deneb_command_parse("ABORT<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(!svc.abort_requested);

    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no active print to abort") != NULL);
}

static void test_latched_abort_uses_service_cleanup(void)
{
    deneb_print_service_t svc;
    FILE *serial_file;
    int serial_fd;

    deneb_print_service_init(&svc);
    serial_file = tmpfile();
    assert(serial_file != NULL);
    serial_fd = dup(fileno(serial_file));
    assert(serial_fd >= 0);
    svc.serial.fd = serial_fd;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    snprintf(svc.status.file, sizeof(svc.status.file), "latched.gcode");
    svc.serial_ready = 1;
    svc.abort_requested = 1;

    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(!svc.abort_requested);
    assert(svc.abort_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
    assert(strcmp(svc.status.file, "latched.gcode") == 0);

    while (svc.abort_cleanup_pending) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
    }
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
    deneb_print_service_close(&svc);
    fclose(serial_file);
}

static void test_job_accepts_without_blocking(void)
{
    const char *job_path = "/tmp/deneb-printsvc-job-test.gcode";
    FILE *f = fopen(job_path, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];

    assert(f != NULL);
    fputs("M104 S200\nM140 S60\nG1 X1 Y1\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\",\"bedTset\":60,\"headTset\":200}",
             job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "job accepted") != NULL);
    assert(svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);

    assert(deneb_command_parse("ABORT<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(!svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    remove(job_path);
}

static void test_service_context_policy(void)
{
    deneb_print_service_t svc;
    deneb_motion_runtime_t runtime;
    deneb_job_streamer_t streamer;
    uint8_t packet[128];
    size_t written = 0;
    uint8_t sequence = 0;

    deneb_service_context_init(&svc);
    assert(svc.serial.fd == -1);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);

    assert(deneb_service_context_motion_runtime(NULL, &runtime) < 0);
    assert(deneb_service_context_motion_runtime(&svc, NULL) < 0);
    assert(deneb_service_context_motion_runtime(&svc, &runtime) == 0);
    assert(runtime.status == &svc.status);
    assert(runtime.heater_wait == &svc.heater_wait);
    assert(runtime.flow == &svc.flow);
    assert(runtime.serial == &svc.serial);
    assert(runtime.serial_ready == &svc.serial_ready);

    assert(deneb_service_context_job_streamer(NULL, &streamer) < 0);
    assert(deneb_service_context_job_streamer(&svc, NULL) < 0);
    assert(deneb_service_context_job_streamer(&svc, &streamer) == 0);
    assert(streamer.status == &svc.status);
    assert(streamer.flow == &svc.flow);
    assert(streamer.stream == &svc.job_stream);
    assert(streamer.heater_wait == &svc.heater_wait);
    assert(streamer.serial == &svc.serial);
    assert(streamer.serial_ready == &svc.serial_ready);
    assert(streamer.job_active == &svc.job_active);
    assert(streamer.job_prepare_stage == &svc.job_prepare_stage);
    assert(streamer.job_prepare_index == &svc.job_prepare_index);
    assert(streamer.job_startup_index == &svc.job_startup_index);
    assert(streamer.abort_requested == &svc.abort_requested);
    assert(streamer.finish_cleanup_pending == &svc.finish_cleanup_pending);
    assert(streamer.finish_cleanup_policy == &svc.finish_cleanup_policy);
    assert(streamer.finish_cleanup_index == &svc.finish_cleanup_index);
    assert(streamer.planner_starvation_count == &svc.planner_starvation_count);

    svc.job_active = 1;
    svc.job_stream.line_number = 17;
    svc.planner_starvation_count = 3;
    assert(deneb_flow_prepare_packet(&svc.flow, "M105", packet,
                                     sizeof(packet), &written,
                                     &sequence) == 0);
    deneb_service_context_refresh_diagnostics(&svc);
    assert(svc.status.job_queue_depth == 1);
    assert(svc.status.job_line_number == 17);
    assert(svc.status.planner_starvation_count == 3);

    svc.job_active = 0;
    svc.finish_cleanup_pending = 1;
    svc.job_stream.line_number = 19;
    deneb_service_context_refresh_diagnostics(&svc);
    assert(svc.status.job_queue_depth == 1);
    assert(svc.status.job_line_number == 19);

    svc.serial_ready = 1;
    svc.abort_requested = 1;
    svc.heater_wait.active = 1;
    deneb_service_context_close(&svc);
    assert(!svc.job_active);
    assert(!svc.abort_requested);
    assert(!svc.heater_wait.active);
    assert(!svc.serial_ready);
}

static void test_service_command_policy(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];

    deneb_print_service_init(&svc);
    assert(deneb_command_parse("GCODE<[\"M105\"]", &cmd) == 0);
    assert(deneb_service_command_handle(NULL, &cmd, reply, sizeof(reply)) < 0);
    assert(deneb_service_command_handle(&svc, &cmd, NULL, sizeof(reply)) < 0);
    assert(deneb_service_command_handle(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "gcode accepted") != NULL);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);

    memset(&cmd, 0, sizeof(cmd));
    cmd.type = DENEB_COMMAND_UNKNOWN;
    assert(deneb_service_command_handle(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "unknown command") != NULL);

    assert(deneb_command_parse("BOGUS<{}", &cmd) == 0);
    assert(deneb_service_command_handle(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "unknown command") != NULL);
    assert(svc.status.command_latency_ms <= 60000);
}

static void test_ipc_frame_policy(void)
{
    deneb_print_service_t svc;
    char reply[256];

    deneb_print_service_init(&svc);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M105\"]",
                                           reply, sizeof(reply)) == 0);
    assert(strstr(reply, "gcode accepted") != NULL);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);

    assert(deneb_printsvc_ipc_handle_frame(&svc, "BOGUS<{}",
                                           reply, sizeof(reply)) < 0);
    assert(strstr(reply, "unknown command") != NULL);

    assert(deneb_printsvc_ipc_handle_frame(&svc, "BOGUS",
                                           reply, sizeof(reply)) < 0);
    assert(strstr(reply, "bad command") != NULL);
    assert(deneb_printsvc_ipc_handle_frame(NULL, "GCODE<[\"M105\"]",
                                           reply, sizeof(reply)) < 0);
}

static void test_job_poll_streams_after_preheat(void)
{
    const char *job_path = "/tmp/deneb-printsvc-job-poll-test.gcode";
    FILE *f = fopen(job_path, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];

    assert(f != NULL);
    fputs(";LAYER_CHANGE\nG1 X1 Y1\n;LAYER_CHANGE\nG1 X2 Y2\n"
          "; estimated printing time (normal mode) = 4m 1s\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\",\"bedTset\":60,\"headTset\":200}",
             job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(svc.status.time_left == 241 && !svc.job_progress_started);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 0), "G90") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 1), "M220 S100") == 0);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 2), "M221 S100") == 0);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 3), "M203 E45") == 0);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 4), "M206 X0 Y0 Z0") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 5), "G28 X Y Z") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 6),
                  "G0 X105 Y0 F9000") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 0);
    svc.status.bed_t_cur = 60.0f;
    svc.status.head_t_cur = 200.0f;
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    /* No implicit G10 or substitute extrusion before the mode commands. */
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 7), "G90") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 8), "M82") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 9), "G92 E0") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 10), "G0 F9000") == 0);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_prepare_stage == 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    deneb_print_service_refresh_diagnostics(&svc);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(svc.status.flow_inflight == 1);
    assert(svc.status.flow_sent == 12);
    assert(strcmp(flow_command_by_send_order(&svc.flow, 11), "G1 X1 Y1") == 0);
    assert(svc.status.job_queue_depth == 1);
    assert(svc.status.job_line_number == 2);
    assert(svc.status.planner_starvation_count == 1);
    assert(svc.job_progress_started && svc.status.time_total == 241);
    deneb_flow_clear_inflight(&svc.flow);
    svc.job_started_at = time(NULL) - 10;
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.status.time_left > 0 && svc.status.time_left <= 231);
    deneb_print_service_close(&svc);
    remove(job_path);
}

static void test_job_completion_waits_for_finish_cleanup(void)
{
    const char *job_path = "/tmp/deneb-printsvc-job-finish-test.gcode";
    FILE *f = fopen(job_path, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];
    int pipefd[2] = {-1, -1};

    assert(f != NULL);
    fputs("G1 X1 Y1\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply,
                                              sizeof(reply)) == 0);
    drive_service_job_prepare(&svc);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    assert(svc.job_active);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.job_active);
    assert(svc.finish_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_active);
    assert(svc.finish_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    assert(deneb_status_has_active_print(&svc.status));

    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_active);
    assert(svc.finish_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);

    assert(deneb_print_service_handle_command(&svc, &cmd, reply,
                                              sizeof(reply)) < 0);
    assert(strstr(reply, "job already active") != NULL);

    deneb_print_service_refresh_diagnostics(&svc);
    assert(svc.status.job_queue_depth == 1);
    assert(svc.status.job_line_number == 1);

    assert(pipe(pipefd) == 0);
    svc.serial.fd = pipefd[1];
    svc.serial_ready = 1;

    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
    assert(svc.finish_cleanup_pending);
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    assert(svc.finish_cleanup_index > 0);
    assert(svc.status.finish_drain_ticks == 0);

    while (svc.finish_cleanup_pending == DENEB_FINISH_COOL ||
           svc.finish_cleanup_index < svc.finish_cleanup_policy.count) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
        assert(svc.finish_cleanup_pending);
        assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    }

    /* It has not made the moves before a report says so. */
    for (int i = 0; i < 3; ++i) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_job_control_poll_finish_cleanup(&svc) == 0);
        assert(deneb_flow_inflight(&svc.flow) == 1 && svc.job_active);
        assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
    }
    deneb_flow_clear_inflight(&svc.flow);
    svc.flow.moves_made = true;
    assert(deneb_job_control_poll_finish_cleanup(&svc) == 1);
    assert(!svc.finish_cleanup_pending);
    assert(!svc.job_active);
    assert(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
    assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
    assert(svc.status.source[0] == '\0');
    assert(svc.status.uuid[0] == '\0');
    assert(svc.status.bed_t_set == 0.0f);
    assert(svc.status.head_t_set == 0.0f);
    assert(svc.job_stream.line_number == 0);
    svc.serial_ready = 0;
    svc.serial.fd = -1;
    close(pipefd[0]);
    close(pipefd[1]);

    remove(job_path);
}

/* Optional Linux host measurement. Read only aggregate counters. */
static int cleanup_fd_count(void)
{
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)))
        if (entry->d_name[0] != '.')
            ++count;
    assert(closedir(dir) == 0);
    return count - 1; /* exclude the directory used to take the sample */
}

static void sample_cleanup_memory(int jobs)
{
    FILE *stats = fopen("/proc/self/smaps_rollup", "r");
    char line[256];
    long rss = -1, clean = -1, dirty = -1;
    assert(stats);
    while (fgets(line, sizeof(line), stats)) {
        if (sscanf(line, "Rss: %ld", &rss) == 1)
            continue;
        if (sscanf(line, "Private_Clean: %ld", &clean) == 1)
            continue;
        (void)sscanf(line, "Private_Dirty: %ld", &dirty);
    }
    assert(!ferror(stats) && rss >= 0 && clean >= 0 && dirty >= 0);
    fclose(stats);
    printf("jobs=%d rss_kib=%ld private_kib=%ld fds=%d\n", jobs, rss, clean + dirty, cleanup_fd_count());
}

static void test_repeated_jobs_release_terminal_state(int sample, int mixed)
{
    char job_path[] = "/tmp/deneb-cleanup-XXXXXX.gcode";
    int fd = mkstemps(job_path, 6);
    assert(fd >= 0);
    FILE *f = fdopen(fd, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];
    int null_fd;

    assert(f != NULL);
    fputs("G1 X1 Y1\nG1 X2 Y2\nG1 X3 Y3\n", f);
    if (mixed) {
        for (int line = 0; line < 96; line++)
            fprintf(f, "G1 X%d Y%d F1200\n", line, 100 - line);
    }
    assert(fclose(f) == 0);

    deneb_print_service_init(&svc);
    null_fd = open("/dev/null", O_WRONLY);
    assert(null_fd >= 0);
    svc.serial.fd = null_fd;
    svc.serial_ready = 1;

    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);

    int baseline = mixed ? cleanup_fd_count() : 0;
    for (int cycle = 0; cycle < (sample ? 10000 : 64); cycle++) {
        int guard = 0;

        assert(deneb_print_service_handle_command(&svc, &cmd, reply,
                                                  sizeof(reply)) == 0);
        assert(svc.job_active);
        assert(svc.job_stream.fd >= 0);
        assert(svc.job_stream.path[0] != '\0');

        if (mixed && cycle % 2) {
            assert(deneb_print_service_poll_job(&svc) == 1);
            assert(deneb_flow_inflight(&svc.flow) == 1);
            assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)) == 0);
            assert(svc.abort_cleanup_pending && !svc.job_active);
        }
        while ((svc.job_active || svc.finish_cleanup_pending || svc.abort_cleanup_pending) &&
               guard++ < 256) {
            deneb_flow_clear_inflight(&svc.flow);
            if (svc.abort_cleanup_pending) {
                assert(deneb_job_control_poll_abort_cleanup(&svc) >= 0);
                continue;
            }
            assert(deneb_print_service_poll_job(&svc) >= 0);
            deneb_flow_clear_inflight(&svc.flow);
            assert(deneb_job_control_poll_finish_cleanup(&svc) >= 0);
            svc.flow.moves_made = svc.move_check.waiting; /* so its report says */
        }

        assert(guard < 256);
        assert(!svc.job_active);
        assert(!svc.finish_cleanup_pending);
        assert(!svc.abort_cleanup_pending);
#ifdef DENEB_IMAGE_STORAGE
        /* The IPC loop polls again after motion cleanup releases the job. */
        assert(deneb_print_service_poll_job(&svc) == 0);
        assert(svc.storage.lock < 0 && svc.storage.volume < 0);
#endif
        assert(svc.job_stream.fd == -1);
        assert(svc.job_stream.path[0] == '\0');
        assert(svc.job_stream.read_len == 0);
        assert(svc.job_stream.read_pos == 0);
        assert(svc.job_stream.pending.count == 0);
        assert(svc.job_stream.pending_index == 0);
        assert(svc.job_stream.line_number == 0);
        assert(!flow_has_retained_slot_text(&svc.flow));

        deneb_print_service_refresh_diagnostics(&svc);
        assert(svc.status.job_queue_depth == 0);
        assert(svc.status.job_line_number == 0);
        assert(strcmp(svc.status.file, DENEB_PRINT_NONE_VALUE) == 0);
        assert(svc.status.source[0] == '\0');
        assert(svc.status.uuid[0] == '\0');
        if (mixed)
            assert(cleanup_fd_count() == baseline);
        if (sample && (cycle == 99 || (cycle + 1) % 1000 == 0))
            sample_cleanup_memory(cycle + 1);
    }

    svc.serial_ready = 0;
    svc.serial.fd = -1;
    close(null_fd);
    remove(job_path);
}

static uint8_t expect_controller_command(int fd, const char *command)
{
    uint8_t packet[DENEB_PRINTSVC_MAX_GCODE_LINE + 6];
    size_t len = strlen(command);

    for (size_t received = 0; received < len + 6;) {
        ssize_t n = read(fd, packet + received, len + 6 - received);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n > 0);
        received += (size_t)n;
    }
    assert(packet[0] == 0xff && packet[1] == 0xff && packet[3] == len);
    assert(memcmp(packet + 4, command, len) == 0);
    return packet[2];
}

static void controller_send(int fd, const char *data, size_t len)
{
    for (size_t sent = 0; sent < len;) {
        ssize_t n = write(fd, data + sent, len - sent);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n > 0);
        sent += (size_t)n;
    }
}

static void controller_acknowledge(int fd, uint8_t sequence, const char *report)
{
    char frame[128], ack[8];
    format_sync_packet('o', sequence, 15, ack);
    int len = snprintf(frame, sizeof(frame), "%s%s\n", report ? report : "", ack);
    assert(len > 0 && (size_t)len < sizeof(frame));
    controller_send(fd, frame, (size_t)len);
}

static void start_active_controller_fixture(deneb_print_service_t *svc, int wire[2])
{
    deneb_print_service_init(svc);
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
    svc->serial.fd = wire[0];
    svc->serial_ready = 1;
    svc->job_active = 1;
    svc->job_had_nozzle_target = true;
    svc->status.state = DENEB_PRINT_STATE_PRINTING;
}

static void expect_controller_quiet(int fd)
{
    char byte;
    assert(read(fd, &byte, 1) < 0 && errno == EAGAIN);
}

static void test_manual_material_stop(void)
{
    /* The same M401 refused in a file must still reach Connect here. */
    deneb_print_service_t svc;
    char frame[128], reply[256];
    int wire[2];
    const char *stop[] = {DENEB_GCODE_STOP_MATERIAL};
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    assert(deneb_command_format_gcode(stop, 1, frame, sizeof(frame)) > 0);
    assert(!deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)));
    assert(!deneb_gcode_control_poll(&svc));
    expect_controller_command(wire[1], "M401");
    close(wire[1]);
    deneb_print_service_close(&svc);
}

static void test_standalone_heat_stop_and_fault(void)
{
    for (int fault = 0; fault <= 1; ++fault) {
        deneb_print_service_t svc;
        char reply[256];
        int wire[2];
        start_active_controller_fixture(&svc, wire);
        svc.job_active = 0;
        svc.status.state = DENEB_PRINT_STATE_IDLE;
        assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M140 S40\"]", reply, sizeof(reply)) == 0);
        uint8_t seq = expect_controller_command(wire[1], "M140 S40");
        controller_acknowledge(wire[1], seq, NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        assert_standalone_heat(&svc.status);
        if (fault) {
            const char *bad = "o000FF9\n"; /* bad CRC */
            controller_send(wire[1], bad, strlen(bad));
            assert(deneb_print_service_poll_motion(&svc) < 0);
            assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
            expect_controller_command(wire[1], "M401");
            expect_controller_command(wire[1], "M104 S0");
            expect_controller_command(wire[1], "M140 S0");
        } else {
            assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)) == 0);
            deneb_backend_status_state_t state;
            char payload[1536], retained[128] = "";
            deneb_status_state_init(&state);
            assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
            assert(deneb_status_state_apply_json(&state, NULL, payload, retained,
                                                  sizeof(retained), NULL, 42) == 0);
            assert(!state.is_printing && !state.native_active && !state.native_stop_allowed);
            assert(deneb_status_state_manual_busy(&state) && !deneb_status_state_heater_allowed(&state));
            assert(!strcmp(deneb_print_status_label_with_req(1, 0, 0, 0, state.current_req, 0),
                           "aborting"));
            static const char *const stop[] = {
                "M401", "G90", "M82", "G92 E0", "M104 S0", "M140 S0", "M400"
            };
            assert(deneb_print_service_poll_motion(&svc) == 0);
            for (size_t i = 0; i < sizeof(stop) / sizeof(stop[0]); i++) {
                seq = expect_controller_command(wire[1], stop[i]);
                controller_acknowledge(wire[1], seq, NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
            }
            assert(!svc.abort_cleanup_pending && svc.status.state == DENEB_PRINT_STATE_IDLE);
            assert(!svc.status.head_t_set && !svc.status.bed_t_set);
        }
        expect_controller_quiet(wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
}

static int resume_periodic_sample(deneb_print_service_t *svc, int peer, const char *report)
{
    test_monotonic_ms += 40;
    assert(deneb_print_service_poll_motion(svc) == 0);
    uint8_t heat = expect_controller_command(peer, "M105");
    uint8_t position = expect_controller_command(peer, "M114");
    controller_acknowledge(peer, heat, report);
    char held[128];
    snprintf(held, sizeof(held), "X:%.9g Y:%.9g Z:%.9g E:%.9g\n",
             svc->paused_x, svc->paused_y, svc->paused_z, svc->paused_e);
    controller_acknowledge(peer, position, held);
    return deneb_print_service_poll_motion(svc);
}

/* Exercise the real transport and ACK parser even for the file fixtures. */
static void confirm_resume(deneb_print_service_t *svc, const char *heat,
                           const char *cold_bed, const char *hot)
{
    int wire[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
    test_monotonic_ms = 1000;
    svc->last_status_probe_ms = test_monotonic_ms;
    svc->serial.fd = wire[0];
    svc->serial_ready = 1;
    assert(deneb_print_service_poll_motion(svc) == 0);
    uint8_t seq = expect_controller_command(wire[1], heat);
    assert(svc->resume_policy_index == 1 && svc->heater_wait.active);
    controller_acknowledge(wire[1], seq, NULL);
    assert(deneb_print_service_poll_motion(svc) > 0);
    seq = expect_controller_command(wire[1], "M105");
    controller_acknowledge(wire[1], seq, cold_bed ? cold_bed : hot);
    assert(deneb_print_service_poll_motion(svc) > 0);
    if (cold_bed) {
        assert(svc->heater_wait.active && svc->heater_wait.wait_bed);
        assert(!deneb_heater_wait_ready(&svc->heater_wait, &svc->status));
        assert(deneb_print_service_poll_job(svc) == 0);
        assert(resume_periodic_sample(svc, wire[1], cold_bed) > 0);
        assert(resume_periodic_sample(svc, wire[1], hot) > 0);
        /* The cached hot bed cannot be paired with a later head-only report. */
        char head_only[64];
        snprintf(head_only, sizeof(head_only), "T0:%.1f/%.1f\n",
                 svc->paused_nozzle_setpoint, svc->paused_nozzle_setpoint);
        assert(resume_periodic_sample(svc, wire[1], head_only) > 0);
        assert(svc->resume_policy_pending);
        assert(resume_periodic_sample(svc, wire[1], hot) > 0);
    }
    assert(svc->resume_policy_pending && svc->paused_position_valid);
    assert(svc->status.state == DENEB_PRINT_STATE_PREPARING);
    assert(deneb_print_service_poll_job(svc) == 0);
    assert(resume_periodic_sample(svc, wire[1], hot) > 0);
    assert(!svc->resume_policy_pending && !svc->paused_position_valid);
    assert(!svc->heater_wait.active);
    expect_controller_quiet(wire[1]);
    deneb_serial_close(&svc->serial);
    svc->serial_ready = 0;
    close(wire[1]);
    test_monotonic_ms = -1;
}

static void test_stationary_pause_wire_protocol(void)
{
    static const char *const reports[] = {
        "X:0 Y:0 Z:0 E:0 count X:0.00Y:0.00Z:0.00\n",
        "X:190Y:190Z:190E:-0.5 count X:190.00Y:190.00Z:190.00\n",
        "X:220 Y:200 Z:205 E:1000 count X:220.00Y:200.00Z:205.00\n",
        /* reported after homing during preparation */
        "X:105 Y:0 Z:207 E:0 count X:105.00Y:0.00Z:207.00\n",
        "X:nan Y:0 Z:5 E:1\n"
    };
    test_monotonic_ms = 1000;
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); ++i) {
        deneb_print_service_t svc;
        int wire[2];
        char reply[256];
        start_active_controller_fixture(&svc, wire);
        svc.status.head_t_set = i == 0 ? 0.0f : 190.0f;
        /* A relative-mode job must remain in that mode, with no travel,
         * retract or feed-rate changes introduced by Pause or Resume. */
        assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, "G91") == 0);
        uint8_t seq = expect_controller_command(wire[1], "G91");
        assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}", reply, sizeof(reply)) == 0);
        controller_acknowledge(wire[1], seq, NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        seq = expect_controller_command(wire[1], "M400");
        controller_acknowledge(wire[1], seq, NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        seq = expect_controller_command(wire[1], "M104 S0");
        assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
        controller_acknowledge(wire[1], seq, NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        seq = expect_controller_command(wire[1], "M114");
        controller_acknowledge(wire[1], seq, reports[i]);
        if (strstr(reports[i], "nan")) {
            assert(deneb_print_service_poll_motion(&svc) < 0);
            assert(svc.status.fault && !svc.job_active && !svc.paused_position_valid);
            expect_controller_command(wire[1], "M401");
            expect_controller_command(wire[1], "M104 S0");
            expect_controller_command(wire[1], "M140 S0");
        } else {
            assert(deneb_print_service_poll_motion(&svc) > 0);
            assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
            assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M104 S190\"]",
                                                    reply, sizeof(reply)) < 0);
            assert(!svc.paused_heater_wait.active);
            float bed_target = svc.status.bed_t_set;
            assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M140 S40\"]",
                                                    reply, sizeof(reply)) < 0);
            assert(svc.status.bed_t_set == bed_target);
            expect_controller_quiet(wire[1]);
            if (i == 0) {
                /* A zero target cannot resume cold or restore stale heat. */
                assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) < 0);
                assert(svc.job_active && svc.status.state == DENEB_PRINT_STATE_PAUSED);
                assert(!svc.resume_policy_pending && !svc.heater_wait.active);
                assert(strstr(reply, "no valid saved nozzle target"));
                assert(deneb_print_service_poll_job(&svc) == 0);
                expect_controller_quiet(wire[1]);
                /* Refusing heat must not disable the position guard. */
                const char *moved = "X:0 Y:0 Z:1 E:0\n";
                controller_send(wire[1], moved, strlen(moved));
                assert(deneb_print_service_poll_motion(&svc) < 0);
                assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active);
                expect_controller_command(wire[1], "M401");
                expect_controller_command(wire[1], "M104 S0");
                expect_controller_command(wire[1], "M140 S0");
            } else if (i == 1) {
                /* Detect a position change even before the next poll. */
                svc.status.z -= 1;
                assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) < 0);
                assert(strstr(reply, "position changed while paused"));
                assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
                assert(!svc.paused_position_valid);
                svc.status.z += 1;
                assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) < 0);
            } else {
                assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) == 0);
                assert(deneb_print_service_poll_motion(&svc) == 0);
                seq = expect_controller_command(wire[1], "M104 S190");
                controller_acknowledge(wire[1], seq, NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
                seq = expect_controller_command(wire[1], "M105");
                controller_acknowledge(wire[1], seq, "T0:190.0/190.0\n");
                assert(deneb_print_service_poll_motion(&svc) > 0);
                assert(svc.resume_policy_pending && svc.paused_position_valid);
                assert(resume_periodic_sample(&svc, wire[1], "T0:190.0/190.0\n") > 0);
                assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);
                assert(!svc.paused_position_valid && !svc.resume_policy_pending);
            }
        }
        expect_controller_quiet(wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

static void test_resume_requires_fresh_heat_confirmation(void)
{
    static const char *const replies[] = {
        "T0:190.0/190.0\n", "T0:190.0/0.0\n", "T0:nan/190.0\n", "T0:190.0\n",
        "T0:276.0/190.0\n", "T0:190.0/190.0 B126.0/110.0@0\n"
    };
    test_monotonic_ms = 1000;
    for (size_t i = 0; i < sizeof(replies) / sizeof(replies[0]); ++i) {
        deneb_print_service_t svc;
        int wire[2];
        char reply[256];
        start_active_controller_fixture(&svc, wire);
        svc.status.state = DENEB_PRINT_STATE_PAUSED;
        svc.status.position_report_count = 1;
        svc.paused_position_valid = 1;
        svc.paused_nozzle_setpoint = 190;
        if (strchr(replies[i], 'B'))
            deneb_heater_wait_start_bed(&svc.paused_heater_wait, 110, 1);
        assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) == 0);
        assert(deneb_print_service_poll_motion(&svc) == 0);
        uint8_t heat = expect_controller_command(wire[1], "M104 S190");
        controller_acknowledge(wire[1], heat, "T0:190.0/190.0\n");
        assert(deneb_print_service_poll_motion(&svc) > 0);
        uint8_t probe = expect_controller_command(wire[1], "M105");
        /* A lone stale temperature and the correct ACK cannot resume. */
        const char *hot = "T0:190.0/190.0\n";
        controller_send(wire[1], hot, strlen(hot));
        assert(deneb_print_service_poll_motion(&svc) > 0);
        controller_acknowledge(wire[1], probe, NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        assert(svc.resume_policy_pending && svc.paused_position_valid);
        assert(deneb_print_service_poll_motion(&svc) == 0);
        assert(svc.resume_policy_pending);
        /* Even two acknowledged hot readings do not release the stream
         * with a missing, late or duplicated position response. */
        for (int mode = 0; mode < 3; mode++) {
            test_monotonic_ms += 40;
            assert(deneb_print_service_poll_motion(&svc) == 0);
            uint8_t temp_seq = expect_controller_command(wire[1], "M105");
            uint8_t pos_seq = expect_controller_command(wire[1], "M114");
            controller_acknowledge(wire[1], temp_seq, hot);
            const char *held = "X:0 Y:0 Z:0 E:0\n";
            if (mode == 2) controller_send(wire[1], held, strlen(held));
            controller_acknowledge(wire[1], pos_seq, mode == 2 ? held : NULL);
            if (mode == 1) controller_send(wire[1], held, strlen(held));
            assert(deneb_print_service_poll_motion(&svc) > 0);
            assert(svc.resume_policy_pending && svc.paused_position_valid);
            assert(deneb_print_service_poll_job(&svc) == 0);
        }
        /* Later, unprompted reports and ambiguous or missing replies cannot
         * count. A cold sample also discards the prior hot observation. */
        controller_send(wire[1], hot, strlen(hot));
        assert(deneb_print_service_poll_motion(&svc) > 0);
        assert(svc.resume_policy_pending);
        assert(resume_periodic_sample(&svc, wire[1], hot) > 0);
        assert(svc.resume_policy_pending);
        assert(resume_periodic_sample(&svc, wire[1], NULL) > 0);
        assert(resume_periodic_sample(&svc, wire[1], hot) > 0);
        assert(svc.resume_policy_pending);
        assert(resume_periodic_sample(&svc, wire[1], "T0:190/190\nT0:190/190\n") > 0);
        assert(resume_periodic_sample(&svc, wire[1], hot) > 0);
        assert(svc.resume_policy_pending);
        /* An ACK for the later M114 can retire both commands but cannot
         * stand in for the missing M105 ACK. */
        test_monotonic_ms += 40;
        assert(deneb_print_service_poll_motion(&svc) == 0);
        expect_controller_command(wire[1], "M105");
        uint8_t position = expect_controller_command(wire[1], "M114");
        controller_acknowledge(wire[1], position, hot);
        assert(deneb_print_service_poll_motion(&svc) > 0);
        assert(svc.resume_policy_pending);
        assert(resume_periodic_sample(&svc, wire[1], hot) > 0);
        assert(svc.resume_policy_pending);
        assert(resume_periodic_sample(&svc, wire[1], "T0:20/190\n") > 0);
        assert(resume_periodic_sample(&svc, wire[1], hot) > 0);
        assert(svc.resume_policy_pending && svc.paused_position_valid);
        if (i == 0) {
            assert(resume_periodic_sample(&svc, wire[1], replies[i]) > 0);
            assert(svc.status.state == DENEB_PRINT_STATE_PRINTING && svc.job_active);
        } else {
            assert(resume_periodic_sample(&svc, wire[1], replies[i]) < 0);
            assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active);
            expect_controller_command(wire[1], "M401");
            expect_controller_command(wire[1], "M104 S0");
            expect_controller_command(wire[1], "M140 S0");
        }
        assert(!svc.resume_policy_pending && !svc.paused_position_valid);
        expect_controller_quiet(wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

static void test_rejected_pause_position(void)
{
    static const char *const invalid[] = {
        "X:0 Y:0 Z:0 E:\n", "X:0 Y:nan Z:0 E:0\n", "X:0Y:0Z:infE:0\n",
        "X:0Y:0Z:0E:0bad\n", "Y:0 Z:0 E:0\n"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        for (int reheating = 0; reheating <= 1; ++reheating) {
            deneb_print_service_t svc;
            int wire[2];
            char reply[256];
            start_active_controller_fixture(&svc, wire);
            svc.status.state = DENEB_PRINT_STATE_PAUSED;
            svc.status.position_report_count = 1;
            svc.paused_position_valid = 1;
            svc.paused_nozzle_setpoint = 190;
            if (reheating) {
                assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) == 0);
                assert(deneb_print_service_poll_motion(&svc) == 0);
                expect_controller_command(wire[1], "M104 S190");
            }
            const char *good = "X:0 Y:0 Z:0 E:0\n";
            controller_send(wire[1], invalid[i], strlen(invalid[i]));
            controller_send(wire[1], good, strlen(good));
            assert(deneb_print_service_poll_motion(&svc) < 0);
            assert(svc.status.fault && !svc.paused_position_valid && !svc.job_active);
            assert(strstr(svc.status.error.detail, "invalid pause position"));
            assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) < 0);
            expect_controller_command(wire[1], "M401");
            expect_controller_command(wire[1], "M104 S0");
            expect_controller_command(wire[1], "M140 S0");
            expect_controller_quiet(wire[1]);
            close(wire[1]);
            deneb_print_service_close(&svc);
        }
    }
}

static void test_resume_latches_position_change(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char reply[256];
    start_active_controller_fixture(&svc, wire);
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    svc.status.position_report_count = 1;
    svc.paused_position_valid = 1;
    svc.paused_nozzle_setpoint = 190;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) == 0);
    assert(deneb_print_service_poll_motion(&svc) == 0);
    uint8_t heat = expect_controller_command(wire[1], "M104 S190");
    controller_acknowledge(wire[1], heat, "X:0 Y:0 Z:1 E:0\nX:0 Y:0 Z:0 E:0\n");
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active);
    assert(!svc.resume_policy_pending && !svc.paused_position_valid && !svc.heater_wait.active);
    expect_controller_command(wire[1], "M401");
    expect_controller_command(wire[1], "M104 S0");
    expect_controller_command(wire[1], "M140 S0");
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(deneb_print_service_poll_job(&svc) < 0);
    expect_controller_quiet(wire[1]);
    close(wire[1]);
    deneb_print_service_close(&svc);
}

static void test_shutdown_once_per_fault(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char reply[256];
    test_monotonic_ms = 1000;
    start_active_controller_fixture(&svc, wire);
    for (int episode = 0; episode < 2; ++episode) {
        if (episode) {
            /* Simulate a recovered controller in the same service instance.
             * Production has no user command to clear a latched fault. */
            deneb_flow_clear_inflight(&svc.flow);
            deneb_status_init(&svc.status);
            svc.status.state = DENEB_PRINT_STATE_PRINTING;
            svc.job_active = 1;
        }
        assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)) == 0);
        svc.abort_cleanup_deadline_ms = 0;
        assert(deneb_print_service_poll_motion(&svc) < 0);
        assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
        expect_controller_command(wire[1], "M401");
        expect_controller_command(wire[1], "M104 S0");
        expect_controller_command(wire[1], "M140 S0");
        assert(deneb_print_service_poll_motion(&svc) < 0);
        expect_controller_quiet(wire[1]);
        /* It has all its repeats again, and stays quiet after them. */
        for (int tries = 0; tries <= DENEB_FLOW_RESEND_ATTEMPT_LIMIT; ++tries) {
            char refusal[128];
            format_refusal(9, 100, refusal, sizeof(refusal));
            controller_send(wire[1], refusal, strlen(refusal));
            assert(deneb_print_service_poll_motion(&svc) < 0);
            test_monotonic_ms += 30;
            assert(deneb_print_service_poll_motion(&svc) < 0);
            if (tries < DENEB_FLOW_RESEND_ATTEMPT_LIMIT)
                assert(expect_controller_command(wire[1], "M401") == 100 &&
                       expect_controller_command(wire[1], "M104 S0") == 101 &&
                       expect_controller_command(wire[1], "M140 S0") == 102);
        }
        expect_controller_quiet(wire[1]);
        svc.fault_shutdown_confirmed = 1; /* as if the last one had arrived */
    }
    test_monotonic_ms = -1;
    close(wire[1]);
    deneb_print_service_close(&svc);
}

/* What the IPC loop does between two status reports. */
static void poll_faulted(deneb_print_service_t *svc)
{
    assert(deneb_print_service_poll_motion(svc) < 0);
    assert(deneb_print_service_poll_job(svc) < 0);
}

/* One second passes. Return the number of the only request that is allowed. */
static uint8_t faulted_request(deneb_print_service_t *svc, int peer)
{
    test_monotonic_ms += 999;
    poll_faulted(svc);
    expect_controller_quiet(peer);
    test_monotonic_ms += 1;
    assert(deneb_print_service_idle_probe_wait_ms(svc, test_monotonic_ms) == 0);
    poll_faulted(svc);
    uint8_t seq = expect_controller_command(peer, "M105");
    /* The IPC loop sleeps until the next one, also without an answer. */
    assert(deneb_print_service_idle_probe_wait_ms(svc, test_monotonic_ms) == 1000);
    expect_controller_quiet(peer);
    return seq;
}

static void expect_faulted_readings(const deneb_print_service_t *svc, bool missing,
                                    float nozzle, float nozzle_target,
                                    float bed, float bed_target)
{
    deneb_backend_status_state_t screen = {0};
    char json[1536], retained[128] = "";
    assert(deneb_status_serialize_payload(&svc->status, json, sizeof(json)) > 0);
    assert(deneb_status_state_apply_json(&screen, NULL, json, retained, sizeof(retained),
                                         NULL, 0) == 0);
    assert(screen.has_error && !strcmp(screen.error_key, "thermal_fault"));
    assert(!strcmp(screen.error_detail, "Error:HEATER_ERROR:0"));
    assert(svc->status.fault && svc->status.state == DENEB_PRINT_STATE_ERROR);
    assert(screen.nozzle_temp_missing == missing && screen.bed_temp_missing == missing);
    assert(screen.nozzle_temp_cur == nozzle && screen.nozzle_temp_set == nozzle_target);
    assert(screen.bed_temp_cur == bed && screen.bed_temp_set == bed_target);
    assert(screen.topcap_present == !missing);
}

/* A hot print fails. Leave the shutdown unanswered in the fixture's wire. */
static void start_faulted_fixture(deneb_print_service_t *svc, int wire[2], uint8_t shutdown[3])
{
    test_monotonic_ms = 1000;
    start_active_controller_fixture(svc, wire);
    svc->last_status_probe_ms = test_monotonic_ms;
    svc->status.head_t_set = 260;
    svc->status.bed_t_set = 40;
    /* Movement that the controller has not taken yet. */
    assert(deneb_motion_sender_send_gcode(&svc->flow, &svc->serial, 1, "G1 X9") == 0);
    expect_controller_command(wire[1], "G1 X9");
    const char fault[] = "T0:221.0/260.0@255f0/0 B40.0/40.0@9t1/25\nError:HEATER_ERROR:0\n";
    controller_send(wire[1], fault, sizeof(fault) - 1);
    poll_faulted(svc);
    shutdown[0] = expect_controller_command(wire[1], "M401");
    shutdown[1] = expect_controller_command(wire[1], "M104 S0");
    shutdown[2] = expect_controller_command(wire[1], "M140 S0");
    expect_controller_quiet(wire[1]);
}

static void test_faulted_temperatures_stay_live(void)
{
    deneb_print_service_t svc;
    int wire[2];
    uint8_t shutdown[3];
    char reply[256];
    start_faulted_fixture(&svc, wire, shutdown);
    for (int i = 0; i < 3; ++i)
        controller_acknowledge(wire[1], shutdown[i], NULL);
    poll_faulted(&svc);

    /* The panel follows the cooling printer. Only temperatures are asked. */
    uint8_t seq = faulted_request(&svc, wire[1]);
    controller_acknowledge(wire[1], seq, "T0:165.0/0.0@0f0/0 B38.0/0.0@0t1/25\n");
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 165, 0, 38, 0);

    /* Fully cold readings admit nothing that the fault refuses. */
    seq = faulted_request(&svc, wire[1]);
    controller_acknowledge(wire[1], seq, "T0:24.0/0.0@0f0/0 B23.0/0.0@0t1/25\n");
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 24, 0, 23, 0);
    svc.status.plate_id = 7;
    static const char *const refused[] = {
        "CHECK_COLD<{}", "CHECK_IDLE<{}", "PLATE_CLEAR<{\"id\":\"7\"}", "RESUME<{}",
        "PAUSE<{}", "GCODE<[\"M104 S0\"]", "GCODE<[\"G28\"]", "JOB<{\"file\":\"/tmp/next.gcode\"}"
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        assert(deneb_printsvc_ipc_handle_frame(&svc, refused[i], reply, sizeof(reply)) < 0);
    svc.status.plate_id = 0;
    expect_controller_quiet(wire[1]);

    /* A damaged request is repeated under its own number. The complaint
     * about the packet must not replace the fault. */
    seq = faulted_request(&svc, wire[1]);
    char complaint[160], reject[8];
    format_sync_packet('r', seq, 5, reject);
    snprintf(complaint, sizeof(complaint),
             "\nProtoError:Payload size is too big for packet with sequence number: %u\n%s\n",
             seq, reject);
    controller_send(wire[1], complaint, strlen(complaint));
    poll_faulted(&svc);
    expect_controller_quiet(wire[1]);
    assert(faulted_request(&svc, wire[1]) == seq);

    /* A controller that restarted counts from zero again. */
    format_sync_packet('r', 0, 15, reject);
    snprintf(complaint, sizeof(complaint), "Marlin started\n\nProtoError:Sequence number is "
             "unexpected (received, expected): %u,0\n%s\n", seq, reject);
    controller_send(wire[1], complaint, strlen(complaint));
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 24, 0, 23, 0);
    assert(faulted_request(&svc, wire[1]) == 0);
    controller_acknowledge(wire[1], 0, "T0:23.5/0.0@0f0/0 B22.5/0.0@0t1/25\n");
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 23.5f, 0, 22.5f, 0);

    /* A silent controller ends in missing readings, with one open request. */
    long long answered = test_monotonic_ms;
    seq = faulted_request(&svc, wire[1]);
    for (int i = 0; i < 3; ++i)
        assert(faulted_request(&svc, wire[1]) == seq);
    test_monotonic_ms = answered + 4999;
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 23.5f, 0, 22.5f, 0);
    test_monotonic_ms = answered + 5000;
    poll_faulted(&svc);
    expect_faulted_readings(&svc, true, 0, 0, 0, 0);
    assert(expect_controller_command(wire[1], "M105") == seq);
    for (int i = 0; i < 600; ++i)
        assert(faulted_request(&svc, wire[1]) == seq);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    expect_faulted_readings(&svc, true, 0, 0, 0, 0);

    /* One sensor alone never brings the other one back. */
    controller_send(wire[1], "T0:22.0/0.0\n", 12);
    poll_faulted(&svc);
    assert(svc.status.head_report_count && !svc.status.bed_report_count);
    controller_acknowledge(wire[1], seq, "T0:22.0/0.0@0f0/0 B21.0/0.0@0t1/25\n");
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 22, 0, 21, 0);

    /* A write that fails is the last one. It may block for a second. */
    close(wire[1]);
    int full = open("/dev/full", O_WRONLY | O_CLOEXEC);
    assert(full >= 0 && dup2(full, svc.serial.fd) == svc.serial.fd);
    close(full);
    unsigned int sent = svc.flow.sent_count;
    for (int i = 0; i < 20; ++i) {
        test_monotonic_ms += 1000;
        poll_faulted(&svc);
    }
    assert(svc.flow.sent_count == sent + 1);
    expect_faulted_readings(&svc, true, 0, 0, 0, 0);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

/* The controller answers nothing during a long command. A fault that ends it
 * must not present the readings from before as new ones. */
static void test_fault_after_silence_hides_old_readings(void)
{
    /* 0: the bed reported later. 1: nothing did. 2: the host gives up. */
    for (int fault = 0; fault < 3; ++fault) {
        deneb_print_service_t svc;
        int wire[2];
        test_monotonic_ms = 1000;
        start_active_controller_fixture(&svc, wire);
        svc.job_active = 0;
        svc.last_status_probe_ms = 100000;
        const char report[] = "T0:221.0/260.0@255f0/0 B40.0/40.0@9t1/25\n";
        controller_send(wire[1], report, sizeof(report) - 1);
        assert(deneb_print_service_poll_motion(&svc) >= 0);
        test_monotonic_ms += 4999;
        if (fault == 0)
            controller_send(wire[1], " B41.0/40.0@9\n", 14);
        assert(deneb_print_service_poll_motion(&svc) >= 0);
        /* Without a fault a silent controller can just be busy. */
        test_monotonic_ms += 1;
        assert(deneb_print_service_poll_motion(&svc) >= 0);
        assert(deneb_print_service_poll_job(&svc) == 0);
        assert(svc.status.head_report_count && svc.status.head_t_cur == 221);
        assert(svc.status.bed_report_count && svc.status.bed_t_cur == (fault ? 40 : 41));

        if (fault < 2) {
            controller_send(wire[1], "Error:HEATER_ERROR:0\n", 21);
            poll_faulted(&svc);
        } else {
            /* It cannot send the next command. */
            int input = open("/dev/null", O_RDONLY | O_CLOEXEC);
            assert(input >= 0 && dup2(input, svc.serial.fd) == svc.serial.fd && !close(input));
            strcpy(svc.gcode_queue[0], "G90");
            svc.gcode_queue_count = 1;
            svc.gcode_queue_active = 1;
            assert(deneb_print_service_poll_job(&svc) < 0);
            assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
        }
        assert(!svc.status.head_report_count);
        assert(svc.status.head_t_cur == 0 && svc.status.head_t_set == 0);
        assert(!svc.status.bed_report_count == (fault != 0));
        assert(svc.status.bed_t_cur == (fault ? 0 : 41));
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

/* The whole shutdown, under the numbers from "number" on. */
static void expect_shutdown(int peer, uint8_t number)
{
    static const char *const shutdown[] = {"M401", "M104 S0", "M140 S0"};
    for (int i = 0; i < 3; ++i)
        assert(expect_controller_command(peer, shutdown[i]) == number++);
    expect_controller_quiet(peer);
}

/* Connect switches hot heaters off after five minutes without a command it
 * accepts. That is the last resort when the shutdown was lost, so nothing may
 * be sent that it could accept in place of an unanswered shutdown command. */
static void test_unconfirmed_shutdown_stays_quiet(void)
{
    /* -1: the movement before the shutdown is missing as well. -2: silence. */
    for (int answered = -2; answered < 3; ++answered) {
        deneb_print_service_t svc;
        int wire[2];
        uint8_t shutdown[3];
        start_faulted_fixture(&svc, wire, shutdown);
        for (int i = 0; i < answered; ++i)
            controller_acknowledge(wire[1], shutdown[i], NULL);
        uint8_t number = (uint8_t)(shutdown[0] + answered);
        for (int tries = 0; tries <= DENEB_FLOW_RESEND_ATTEMPT_LIMIT; ++tries) {
            int wait = 250 << tries;
            char lost[128];
            if (answered > -2) {
                wait = 30;
                format_refusal(shutdown[2], number, lost, sizeof(lost));
                controller_send(wire[1], lost, strlen(lost));
                poll_faulted(&svc);
            }
            if (tries == DENEB_FLOW_RESEND_ATTEMPT_LIMIT)
                break; /* that was the last one */
            test_monotonic_ms += wait - 1;
            poll_faulted(&svc);
            expect_controller_quiet(wire[1]);
            test_monotonic_ms++;
            poll_faulted(&svc);
            if (answered == -2)
                assert(read(wire[1], lost, 2) == 2 && !memcmp(lost, "\xff\xff", 2));
            expect_shutdown(wire[1], answered == -2 ? shutdown[0] : number);
        }
        shutdown[2] = (uint8_t)(svc.flow.next_sequence - 1);
        for (int second = 0; second < 600; ++second) {
            test_monotonic_ms += 1000;
            poll_faulted(&svc);
            assert(deneb_print_service_idle_probe_wait_ms(&svc, test_monotonic_ms) > 0);
            expect_controller_quiet(wire[1]);
            if (second == 3 && answered > -2)
                expect_faulted_readings(&svc, false, 221, 260, 40, 40);
            if (second == 4)
                expect_faulted_readings(&svc, true, 0, 0, 0, 0);
        }
        /* A late answer to the whole shutdown brings the readings back. */
        controller_acknowledge(wire[1], shutdown[2], NULL);
        poll_faulted(&svc);
        controller_acknowledge(wire[1], faulted_request(&svc, wire[1]),
                               "T0:60.0/0.0@0f0/0 B30.0/0.0@0t1/25\n");
        poll_faulted(&svc);
        expect_faulted_readings(&svc, false, 60, 0, 30, 0);
        (void)faulted_request(&svc, wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

/* An answer to an older command can look like the one to the shutdown. Only a report
 * with both targets at 0 shows that the controller has taken it. It must come with
 * the answer to a request that went out after the last older answer. */
static void test_shutdown_needs_a_report(void)
{
    enum { NOZZLE_ON, BED_ON, NO_REPORT, NO_BED, OWN_ANSWER_LOST, ENDS };
    static const char *const reports[ENDS] = {
        [NOZZLE_ON] = "T0:221.0/260.0@255f0/0 B40.0/0.0@0t1/25\n",
        [BED_ON] = "T0:221.0/0.0@0f0/0 B40.0/40.0@9t1/25\n",
        [NO_BED] = "T0:221.0/0.0@0f0/0\n",
    };
    for (int answer = NOZZLE_ON; answer < ENDS; ++answer) {
        deneb_print_service_t svc;
        int wire[2];
        uint8_t shutdown[3];
        char text[128];
        start_faulted_fixture(&svc, wire, shutdown);
        /* From before the heaters went on */
        svc.status.material_sample_ms = 1;
        svc.status.heat_off_report = true;
        for (int i = 0; i < 3; ++i)
            controller_acknowledge(wire[1], shutdown[i], NULL);
        for (int i = 0; i < 300; ++i) {
            if (i % 40 == 0)
                controller_acknowledge(wire[1], (uint8_t)(shutdown[2] + 1 + i / 40), NULL);
            poll_faulted(&svc);
            expect_controller_quiet(wire[1]);
            test_monotonic_ms += 10;
        }
        test_monotonic_ms += 1000;
        poll_faulted(&svc);
        uint8_t request = expect_controller_command(wire[1], "M105");
        test_monotonic_ms += 249;
        poll_faulted(&svc);
        expect_controller_quiet(wire[1]);
        if (answer == OWN_ANSWER_LOST) {
            test_monotonic_ms++;
            poll_faulted(&svc);
            assert(read(wire[1], text, 2) == 2 && !memcmp(text, "\xff\xff", 2));
            assert(expect_controller_command(wire[1], "M105") == request);
            format_refusal(request, request + 1u, text, sizeof(text));
            controller_send(wire[1], text, strlen(text));
        } else {
            controller_acknowledge(wire[1], request, reports[answer]);
        }
        poll_faulted(&svc);
        test_monotonic_ms += 30;
        poll_faulted(&svc);
        expect_shutdown(wire[1], (uint8_t)(request + 1));
        controller_acknowledge(wire[1], (uint8_t)(request + 3), NULL);
        poll_faulted(&svc);
        for (int i = 0; i < 2; ++i) {
            test_monotonic_ms += 1000;
            poll_faulted(&svc);
            assert(expect_controller_command(wire[1], "M105") == (uint8_t)(request + 4 + i));
            controller_acknowledge(wire[1], (uint8_t)(request + 4 + i),
                                   "T0:210.0/0.0@0f0/0 B40.0/0.0@0t1/25\n");
            poll_faulted(&svc);
            expect_controller_quiet(wire[1]);
        }
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

/* The first line on a new link can already be a fault. The unsent start-up
 * queries must neither follow it nor keep the IPC loop awake. */
static void test_startup_fault_reports_temperatures(void)
{
    deneb_print_service_t svc;
    int wire[2];
    test_monotonic_ms = 1000;
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    svc.startup_status_probe_pending = svc.firmware_probe_pending = 1;
    controller_send(wire[1], "Error:HEATER_ERROR:0\n", 21);
    poll_faulted(&svc);
    static const char *const shutdown[] = {"M401", "M104 S0", "M140 S0"};
    for (size_t i = 0; i < 3; ++i)
        controller_acknowledge(wire[1], expect_controller_command(wire[1], shutdown[i]), NULL);
    poll_faulted(&svc);
    expect_faulted_readings(&svc, true, 0, 0, 0, 0);
    controller_acknowledge(wire[1], faulted_request(&svc, wire[1]),
                           "T0:31.0/0.0@0f0/0 B29.0/0.0@0t1/25\n");
    poll_faulted(&svc);
    expect_faulted_readings(&svc, false, 31, 0, 29, 0);
    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_pause_after_nozzle_off(void)
{
    deneb_backend_status_state_t state;
    char payload[1536], retained[128] = "";
    char path[] = "/tmp/deneb-pause-XXXXXX";
    const char job[] = "M104 S195\nM104 S0\nG1 X20\n";
    int fd = mkstemp(path);
    deneb_print_service_t svc;
    char reply[256];
    assert(fd >= 0);
    assert(write(fd, job, sizeof(job) - 1) == (ssize_t)sizeof(job) - 1);
    close(fd);
    deneb_print_service_init(&svc);
    assert(deneb_gcode_stream_open(&svc.job_stream, path) == 0);
    unlink(path);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.status.head_t_set == 195.0f);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.status.head_t_set == 0.0f);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    assert(svc.paused_nozzle_setpoint == 0.0f);
    assert(deneb_print_service_poll_job(&svc) == 0 && svc.job_stream.line_number == 2);
    deneb_flow_clear_inflight(&svc.flow);
    acknowledge_pause_drain(&svc);
    assert(deneb_pause_resume_control_poll(&svc) == 0 && svc.pause_position_probe_sent);
    deneb_flow_clear_inflight(&svc.flow);
    svc.status.position_report_count++;
    svc.flow.moves_made = true;
    assert(deneb_pause_resume_control_poll(&svc) == 1);
    assert(svc.status.resume_needs_stop);
    int len = deneb_status_serialize_payload(&svc.status, payload, sizeof(payload));
    assert(len > 0 && strstr(payload, "\"resumeNeedsStop\":true"));
    deneb_status_state_init(&state);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                           sizeof(retained), NULL, 42));
    assert(state.is_paused && state.resume_needs_stop && state.native_stop_allowed);
    /* Older or size-constrained publishers can omit the hint. A missing
     * hint must clear the previous value and cannot override service checks. */
    svc.status.frame_light_pct = -1;
    len = deneb_status_serialize_payload(&svc.status, payload, sizeof(payload));
    assert(len > 0 && deneb_status_serialize_payload(&svc.status, payload, (size_t)len + 1) == len);
    assert(strstr(payload, "\"resumeNeedsStop\":true"));
    assert(deneb_status_serialize_payload(&svc.status, payload, (size_t)len) > 0);
    assert(!strstr(payload, "resumeNeedsStop"));
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained,
                                           sizeof(retained), NULL, 43));
    assert(state.is_paused && !state.resume_needs_stop && state.native_stop_allowed);
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "no valid saved nozzle target"));
    assert(svc.paused_position_valid && svc.status.state == DENEB_PRINT_STATE_PAUSED);
    assert(deneb_print_service_poll_job(&svc) == 0 && svc.job_stream.line_number == 2);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(!svc.job_active && !svc.paused_position_valid && svc.job_stream.fd < 0);
    assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
    assert(deneb_status_serialize_payload(&svc.status, payload, sizeof(payload)) > 0);
    assert(!strstr(payload, "resumeNeedsStop"));
    deneb_print_service_close(&svc);
}

/* The published state after another round of the service loop. */
static deneb_backend_status_state_t published_state(deneb_print_service_t *svc)
{
    deneb_backend_status_state_t state;
    char payload[1536], retained[128] = "";
    deneb_print_service_refresh_diagnostics(svc);
    assert(deneb_status_serialize_payload(&svc->status, payload, sizeof(payload)) > 0);
    deneb_status_state_init(&state);
    assert(!deneb_status_state_apply_json(&state, NULL, payload, retained, sizeof(retained), NULL, 42));
    assert(strstr(payload, "\"pauseUnavailable\":true") ? state.pause_unavailable :
                                                         !state.pause_unavailable);
    return state;
}

static void expect_pause_refused(deneb_print_service_t *svc)
{
    char reply[256];
    deneb_heater_wait_t wait = svc->heater_wait;
    unsigned long sent = svc->flow.sent_count;
    deneb_print_state_t before = svc->status.state;
    assert(published_state(svc).pause_unavailable);
    assert(deneb_pause_resume_control_pause(svc, reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_PREPARING);
    assert(svc->status.state == before && !svc->pause_position_probe_pending);
    assert(!memcmp(&wait, &svc->heater_wait, sizeof(wait)) && svc->flow.sent_count == sent);
}

/* A file that moves, or waits for the plate, before it names a nozzle target
 * could be paused there, but never resumed. Pause waits for the target. */
static void test_pause_waits_for_nozzle_target(void)
{
    const char *path = "/tmp/deneb-printsvc-pause-before-target-test.gcode";
    write_build_volume_fixture(path, "G90\nM190 S60\nM104 S210\nM109 S210\nG1 X20 Y20 F3000\nG1 X30\n");
    bool moving = false;
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512], reply[256];

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    expect_pause_refused(&svc);
    svc.status.bed_t_cur = svc.status.head_t_cur = 20;
    for (int i = 0; i < 128 && svc.status.bed_t_set != 60; ++i) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_print_service_poll_job(&svc) >= 0);
        expect_pause_refused(&svc);
        moving |= svc.status.state == DENEB_PRINT_STATE_PRINTING;
    }
    assert(moving && svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(svc.heater_wait.active && svc.heater_wait.wait_bed && !svc.heater_wait.wait_head);
    deneb_backend_status_state_t state = published_state(&svc);
    assert(state.is_printing && !state.is_paused && state.native_stop_allowed);

    /* The nozzle heats next. Pause works, and Resume has a target. */
    svc.status.bed_t_cur = 60;
    for (int i = 0; i < 16 && !svc.heater_wait.wait_head; ++i) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_print_service_poll_job(&svc) >= 0);
    }
    assert(svc.heater_wait.active && svc.heater_wait.wait_head);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(!published_state(&svc).pause_unavailable);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    acknowledge_pause_drain(&svc);
    assert(deneb_pause_resume_control_poll(&svc) == 0 && svc.pause_position_probe_sent);
    deneb_flow_clear_inflight(&svc.flow);
    svc.status.position_report_count++;
    svc.flow.moves_made = true;
    assert(deneb_pause_resume_control_poll(&svc) == 1);
    state = published_state(&svc);
    assert(state.is_paused && !state.resume_needs_stop && !state.pause_unavailable);
    assert(svc.paused_nozzle_setpoint == 210);

    /* Resume heats first. It cannot be paused until it has finished. */
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING && svc.resume_policy_pending);
    expect_pause_refused(&svc);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(!published_state(&svc).pause_unavailable);
    deneb_print_service_close(&svc);
    remove(path);
}

/* Only the first preparation holds Pause back. A print that turns its nozzle
 * off and waits for the plate again can pause there. The next job starts over. */
static void test_pause_works_in_a_later_plate_wait(void)
{
    const char *path = "/tmp/deneb-printsvc-pause-later-plate-test.gcode";
    write_build_volume_fixture(path, "M104 S210\nM109 S210\nG1 X20 Y20 F3000\nM104 S0\nM190 S90\nG1 X30\n");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512], reply[256];

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    svc.status.bed_t_cur = 20;
    svc.status.head_t_cur = 210;
    for (int i = 0; i < 256 && !(svc.heater_wait.active && svc.heater_wait.wait_bed); ++i) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_print_service_poll_job(&svc) >= 0);
    }
    assert(svc.heater_wait.active && svc.heater_wait.wait_bed && !svc.heater_wait.wait_head);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(svc.status.bed_t_set == 90 && svc.status.head_t_set == 0);
    assert(!published_state(&svc).pause_unavailable);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    assert(svc.pause_position_probe_pending);

    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    deneb_print_service_close(&svc);
    deneb_print_service_init(&svc);
    svc.job_had_nozzle_target = true;
    write_build_volume_fixture(path, "M190 S60\nM104 S210\nM109 S210\nG1 X20 Y20 F3000\n");
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    expect_pause_refused(&svc);
    deneb_print_service_close(&svc);
    remove(path);
}

static void test_cancelled_print_never_replays(void)
{
    enum { DRAIN, RESEND, TIMEOUT, DESYNC };
    for (int mode = DRAIN; mode <= DESYNC; ++mode) {
        deneb_print_service_t svc;
        int wire[2];
        char reply[256];
        start_active_controller_fixture(&svc, wire);
        test_monotonic_ms = 1000;
        assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, "G1 X189") == 0);
        uint8_t seq = expect_controller_command(wire[1], "G1 X189");
        assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)) == 0);
        assert(deneb_print_service_poll_motion(&svc) == 0);
        assert(deneb_flow_has_pending_cancelled(&svc.flow));
        expect_controller_quiet(wire[1]);
        char refusal[128];
        if (mode == RESEND) {
            int n = format_refusal(seq + 1, seq, refusal, sizeof(refusal));
            controller_send(wire[1], refusal, (size_t)n);
            assert(deneb_print_service_poll_motion(&svc) > 0);
            expect_controller_quiet(wire[1]);
            test_monotonic_ms += 30;
        } else {
            controller_acknowledge(wire[1], seq, NULL);
            assert(deneb_print_service_poll_motion(&svc) > 0);
            seq = expect_controller_command(wire[1], "M401");
            assert(deneb_flow_inflight(&svc.flow) == 1);
            expect_controller_quiet(wire[1]);
        }
        if (mode == DRAIN) {
            static const char *const commands[] = {
                "M104 S0", "M140 S0", DENEB_GCODE_FAN_OFF, "M400", "G90", "M82", "M84"
            };
            for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
                controller_acknowledge(wire[1], seq, NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
                seq = expect_controller_command(wire[1], commands[i]);
                expect_controller_quiet(wire[1]);
                assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
            }
            controller_acknowledge(wire[1], seq, NULL);
            assert(deneb_print_service_poll_motion(&svc) > 0);
            assert(svc.status.state == DENEB_PRINT_STATE_IDLE);
            assert(deneb_flow_inflight(&svc.flow) == 0);
        } else {
            if (mode == TIMEOUT) {
                /* It may just be busy, so it is only asked for an answer. */
                test_monotonic_ms = 60999;
                assert(deneb_print_service_poll_motion(&svc) == 0);
                expect_controller_command(wire[1], "M105");
                assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}", reply, sizeof(reply)) == 0);
                test_monotonic_ms++;
            } else if (mode == DESYNC) {
                int n = format_refusal(1, 7, refusal, sizeof(refusal));
                controller_send(wire[1], refusal, (size_t)n);
            }
            assert(deneb_print_service_poll_motion(&svc) < 0);
            assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.abort_cleanup_pending);
            expect_controller_command(wire[1], "M401");
            expect_controller_command(wire[1], "M104 S0");
            expect_controller_command(wire[1], "M140 S0");
            assert(deneb_print_service_poll_motion(&svc) < 0);
        }
        assert(!svc.job_active && !svc.paused_position_valid);
        assert(deneb_printsvc_ipc_handle_frame(&svc, "RESUME<{}", reply, sizeof(reply)) < 0);
        expect_controller_quiet(wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
    test_monotonic_ms = -1;
}

static void test_pause_rejects_periodic_position_report(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char reply[256];
    start_active_controller_fixture(&svc, wire);
    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    test_monotonic_ms = 1040;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    uint8_t temperature = expect_controller_command(wire[1], "M105");
    uint8_t periodic = expect_controller_command(wire[1], "M114");

    assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}",
                                           reply, sizeof(reply)) == 0);
    controller_acknowledge(wire[1], temperature, NULL);
    controller_acknowledge(wire[1], periodic, "X:10.00 Y:20.00 Z:30.00 E:0.00\n");
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.status.position_report_count == 1 && svc.status.x == 10.0f);
    uint8_t drain = expect_controller_command(wire[1], "M400");
    controller_acknowledge(wire[1], drain, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    uint8_t cool = expect_controller_command(wire[1], "M104 S0");
    controller_acknowledge(wire[1], cool, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    uint8_t probe = expect_controller_command(wire[1], "M114");
    controller_acknowledge(wire[1], probe, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.pause_position_probe_pending);
    assert(!svc.paused_position_valid);
    expect_controller_quiet(wire[1]);

    /* Temperature polling continues, but cannot send another position request. */
    test_monotonic_ms = 1080;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    temperature = expect_controller_command(wire[1], "M105");
    expect_controller_quiet(wire[1]);
    controller_acknowledge(wire[1], temperature, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.pause_position_probe_pending);

    svc.pause_probe_deadline_ms = 1;
    deneb_print_service_poll_motion(&svc);
    assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(!svc.pause_position_probe_pending && !svc.paused_position_valid);
    expect_controller_command(wire[1], "M401");
    expect_controller_command(wire[1], "M104 S0");
    expect_controller_command(wire[1], "M140 S0");
    expect_controller_quiet(wire[1]);
    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_pause_drains_before_capturing_position(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char reply[256];
    start_active_controller_fixture(&svc, wire);
    assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, "G1 X32") == 0);
    uint8_t move = expect_controller_command(wire[1], "G1 X32");
    assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}",
                                           reply, sizeof(reply)) == 0);
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);

    /* A move ACK leaves planner motion outstanding until M400 completes. */
    controller_acknowledge(wire[1], move, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    uint8_t drain = expect_controller_command(wire[1], "M400");
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    assert(!svc.paused_position_valid);
    controller_acknowledge(wire[1], drain, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    uint8_t cool = expect_controller_command(wire[1], "M104 S0");
    controller_acknowledge(wire[1], cool, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    uint8_t probe = expect_controller_command(wire[1], "M114");
    assert(!svc.paused_position_valid);

    const char *position = "X:32.00 Y:24.00 Z:16.00 E:8.00 count X:32.00Y:24.00Z:16.00\n";
    controller_send(wire[1], position, strlen(position));
    assert(deneb_print_service_poll_motion(&svc) > 0);
    expect_controller_quiet(wire[1]);
    assert(!svc.paused_position_valid);
    controller_acknowledge(wire[1], probe, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(!svc.pause_position_probe_pending && svc.status.state == DENEB_PRINT_STATE_PAUSED);
    assert(svc.paused_position_valid && svc.paused_x == 32.0f &&
           svc.paused_y == 24.0f && svc.paused_z == 16.0f && svc.paused_e == 8.0f);
    expect_controller_quiet(wire[1]);
    close(wire[1]);
    deneb_print_service_close(&svc);
}

static void test_abort_during_unacknowledged_pause_drain(void)
{
    for (int desync = 0; desync <= 1; ++desync) {
        deneb_print_service_t svc;
        int wire[2];
        char reply[256];
        start_active_controller_fixture(&svc, wire);
        svc.status.bed_t_set = 50.0f;
        svc.status.head_t_set = 195.0f;
        assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}",
                                               reply, sizeof(reply)) == 0);
        assert(deneb_print_service_poll_motion(&svc) == 0);
        expect_controller_command(wire[1], "M400");
        if (!desync)
            svc.pause_probe_deadline_ms = 1;

        assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}",
                                               reply, sizeof(reply)) == 0);
        assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
        if (desync) {
            char refusal[128];
            int n = format_refusal(1, 7, refusal, sizeof(refusal));
            controller_send(wire[1], refusal, (size_t)n);
        }
        deneb_print_service_poll_motion(&svc);
        assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
        if (!desync)
            assert(svc.status.fault);
        assert(svc.status.error.code == DENEB_ERROR_SERIAL);
        assert(!svc.abort_cleanup_pending && !svc.pause_position_probe_pending);
        assert(svc.status.bed_t_set == 50.0f && svc.status.head_t_set == 195.0f);
        expect_controller_command(wire[1], "M401");
        expect_controller_command(wire[1], "M104 S0");
        expect_controller_command(wire[1], "M140 S0");
        expect_controller_quiet(wire[1]);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
}

static void test_pause_handshake_yields_to_abort_and_fault(void)
{
    enum { ABORT, FAULT, DESYNC };
    for (int wait_position = 0; wait_position <= 2; ++wait_position) {
        for (int interrupt = ABORT; interrupt <= DESYNC; ++interrupt) {
            deneb_print_service_t svc;
            int wire[2];
            char reply[256];
            start_active_controller_fixture(&svc, wire);
            assert(deneb_printsvc_ipc_handle_frame(&svc, "PAUSE<{}",
                                                   reply, sizeof(reply)) == 0);
            assert(deneb_print_service_poll_motion(&svc) == 0);
            uint8_t pending = expect_controller_command(wire[1], "M400");
            if (wait_position) {
                controller_acknowledge(wire[1], pending, NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
                pending = expect_controller_command(wire[1], "M104 S0");
            }
            if (wait_position == 2) {
                controller_acknowledge(wire[1], pending, NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
                pending = expect_controller_command(wire[1], "M114");
            }

            if (interrupt == ABORT) {
                assert(deneb_printsvc_ipc_handle_frame(&svc, "ABORT<{}",
                                                       reply, sizeof(reply)) == 0);
                controller_acknowledge(wire[1], pending,
                    wait_position == 2 ? "X:32.00 Y:24.00 Z:16.00 E:8.00\n" : NULL);
                assert(deneb_print_service_poll_motion(&svc) > 0);
                assert(svc.status.state == DENEB_PRINT_STATE_ABORTING);
                assert(svc.abort_cleanup_pending && svc.abort_cleanup_index == 1);
                expect_controller_command(wire[1], "M401");
            } else {
                char error[128] = "Error:Thermal runaway\n";
                if (interrupt == DESYNC)
                    format_refusal(1, 7, error, sizeof(error));
                controller_send(wire[1], error, strlen(error));
                assert(deneb_print_service_poll_motion(&svc) < 0);
                assert(svc.status.state == DENEB_PRINT_STATE_ERROR && !svc.job_active);
                expect_controller_command(wire[1], "M401");
                expect_controller_command(wire[1], "M104 S0");
                expect_controller_command(wire[1], "M140 S0");
            }
            assert(!svc.pause_position_probe_pending);
            assert(!svc.paused_position_valid);
            expect_controller_quiet(wire[1]);
            close(wire[1]);
            deneb_print_service_close(&svc);
        }
    }
}

static void test_pause_gates_active_job_streaming(void)
{
    const char *job_path = "/tmp/deneb-printsvc-job-pause-test.gcode";
    FILE *f = fopen(job_path, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];

    assert(f != NULL);
    fputs("G1 X1 Y1\nG1 X2 Y2\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame), "JOB<{\"file\":\"%s\"}", job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    drive_service_job_prepare(&svc);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(deneb_flow_inflight(&svc.flow) == 1);

    assert(deneb_command_parse("PAUSE<{}", &cmd) == 0);
    svc.status.position_report_count = 1;
    svc.status.x = 120.0f;
    svc.status.y = 80.0f;
    svc.status.z = 12.0f;
    svc.status.e = 4.2f;
    svc.status.r0 = -3.0f;
    svc.status.head_t_set = 210.0f;
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(svc.pause_position_probe_pending);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(svc.job_stream.line_number == 1);
    deneb_flow_clear_inflight(&svc.flow);
    acknowledge_pause_drain(&svc);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.pause_position_probe_sent);
    assert(svc.pause_position_probe_pending);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.pause_position_probe_pending);
    assert(svc.pause_position_probe_sent);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(deneb_command_parse("RESUME<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "pause/resume already pending") != NULL);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_stream.line_number == 1);
    svc.status.position_report_count = 2;
    svc.flow.moves_made = true;
    svc.status.x = 121.0f;
    assert(deneb_pause_resume_control_poll(&svc) == 1);
    assert(!svc.pause_position_probe_pending);
    assert(svc.paused_x == 121.0f);
    assert(svc.paused_nozzle_setpoint == 210.0f);
    assert(!deneb_pause_resume_control_busy(&svc));
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);

    assert(deneb_command_parse("RESUME<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(svc.resume_policy_pending);
    assert(strcmp(svc.resume_policy.commands[0], "M104 S210") == 0);
    assert(strcmp(svc.resume_policy.commands[1], "M105") == 0);
    assert(svc.status.head_t_set == 210.0f);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_stream.line_number == 1);
    confirm_resume(&svc, "M104 S210", NULL, "T0:210/210\n");
    assert(!deneb_pause_resume_control_busy(&svc));
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(svc.job_stream.line_number == 2);
    deneb_flow_clear_inflight(&svc.flow);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(svc.finish_cleanup_pending);
    assert(svc.job_stream.line_number == 2);
    remove(job_path);
}

static void test_pause_during_preheat_resumes_to_preparing(void)
{
    const char *job_path = "/tmp/deneb-printsvc-job-preheat-pause-test.gcode";
    FILE *f = fopen(job_path, "wb");
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char frame[512];
    char reply[256];

    assert(f != NULL);
    fputs("G1 X1 Y1\n", f);
    fclose(f);

    deneb_print_service_init(&svc);
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\",\"bedTset\":60,\"headTset\":200}",
             job_path);
    assert(deneb_command_parse(frame, &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    for (int i = 0; i < 8 && svc.job_prepare_stage != 3; ++i) {
        deneb_flow_clear_inflight(&svc.flow);
        assert(deneb_print_service_poll_job(&svc) >= 0);
    }
    assert(svc.job_prepare_stage == 3); /* HEAT */
    svc.status.bed_t_cur = 20.0f;
    assert(!published_state(&svc).pause_unavailable);

    assert(deneb_command_parse("PAUSE<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSING);
    assert(svc.pause_position_probe_pending);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "pause/resume already pending") != NULL);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_stream.line_number == 0);
    acknowledge_pause_drain(&svc);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.pause_position_probe_sent);
    deneb_flow_clear_inflight(&svc.flow);
    svc.status.position_report_count = 1;
    svc.flow.moves_made = true;
    svc.status.x = 105.0f;
    svc.status.y = 0.0f;
    svc.status.z = 207.0f;
    svc.status.e = 4.2f;
    svc.status.r0 = -3.0f;
    assert(deneb_pause_resume_control_poll(&svc) == 1);
    assert(!deneb_pause_resume_control_busy(&svc));
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);

    /* A repeated report at the same position must not replace the snapshot. */
    svc.status.position_report_count++;
    const unsigned long sent_before_retry = svc.flow.sent_count;
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(strstr(reply, "pause accepted") != NULL);
    assert(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    assert(svc.paused_position_valid);
    assert(svc.paused_x == 105.0f && svc.paused_y == 0.0f && svc.paused_z == 207.0f);
    assert(svc.paused_e == 4.2f && svc.paused_r0 == -3.0f);
    assert(svc.paused_nozzle_setpoint == 200.0f);
    assert(svc.paused_heater_wait.active && svc.paused_heater_wait.wait_bed);
    assert(svc.paused_heater_wait.bed_target == 60.0f);
    assert(svc.paused_heater_wait.wait_head && svc.paused_heater_wait.head_target == 200.0f);
    assert(!svc.pause_position_probe_pending);
    assert(deneb_pause_resume_control_poll(&svc) == 0);
    assert(svc.flow.sent_count == sent_before_retry);

    assert(deneb_command_parse("RESUME<{}", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    confirm_resume(&svc, "M104 S200", "T0:200/200 B20/60@0\n", "T0:200/200 B60/60@0\n");
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(svc.job_prepare_stage == 3 && svc.job_stream.line_number == 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_prepare_stage == 4); /* STARTUP */
    drive_service_job_prepare(&svc);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.job_stream.line_number == 1);
    deneb_print_service_close(&svc);
    remove(job_path);
}

static void test_status_parser(void)
{
    deneb_status_t status;

    deneb_status_init(&status);
    assert(deneb_status_parse_marlin_line(&status, "ok T:201.5 /210.0 B:59.8 /60.0") == DENEB_PARSE_TEMPERATURE);
    assert(status.head_t_cur > 201.0f && status.head_t_set > 209.0f);
    assert(status.bed_t_cur > 59.0f && status.bed_t_set > 59.0f);

    deneb_status_init(&status);
    assert(deneb_status_parse_marlin_line(&status, "ok T0:23.4 /0.0 B:24.1 /0.0") == DENEB_PARSE_TEMPERATURE);
    assert(status.head_t_cur > 23.0f && status.head_t_cur < 24.0f);
    assert(status.head_t_set == 0.0f);
    assert(status.bed_t_cur > 24.0f && status.bed_t_cur < 25.0f);
    assert(status.bed_t_set == 0.0f);

    deneb_status_init(&status);
    assert(deneb_status_parse_marlin_line(&status, "T0:26.8/0.0@0f65535/0 B25.1/0.0@0 t1/33.2") == DENEB_PARSE_TEMPERATURE);
    assert(status.head_t_cur > 26.0f && status.head_t_cur < 27.0f);
    assert(status.head_t_set == 0.0f);
    assert(status.bed_t_cur > 25.0f && status.bed_t_cur < 26.0f);
    assert(status.bed_t_set == 0.0f);
    assert(status.topcap_present);
    assert(status.topcap_t_cur > 33.0f && status.topcap_t_cur < 34.0f);

    assert(deneb_status_parse_marlin_line(&status, "ok B0") == DENEB_PARSE_NO_MATCH);
    assert(status.bed_t_cur > 25.0f && status.bed_t_cur < 26.0f);

    assert(deneb_status_parse_marlin_line(&status, "X:1.00 Y:2.00 Z:3.00 E:4.00 R0:-3.50 Count X:80 Y:160 Z:1200") == DENEB_PARSE_POSITION);
    assert(status.x == 1.0f && status.y == 2.0f && status.z == 3.0f && status.e == 4.0f);
    assert(status.r0 == -3.5f);
    assert(status.position_report_count == 1);
    assert(deneb_status_parse_marlin_line(&status, "X:1.25Y:2.50Z:3.75E:-1.50 count X:9Y:8Z:7")
           == DENEB_PARSE_POSITION);
    assert(status.x == 1.25f && status.y == 2.5f && status.z == 3.75f && status.e == -1.5f);
    assert(deneb_status_parse_marlin_line(&status, "X:2Y:3Z:4E:") == DENEB_PARSE_NO_MATCH);
    assert(status.position_report_count == 2 && status.x == 1.25f);

    assert(deneb_status_parse_marlin_line(&status, "ok FIRMWARE_NAME:Marlin 1.1.0 SOURCE_CODE_URL:https://example.invalid") == DENEB_PARSE_VERSION);
    assert(strcmp(status.firmware, "Marlin 1.1.0") == 0);

    const char *invalid[] = {
        "unrelated MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"today\"",
        "other PCB_ID:4 BUILD:\"today\"",
        "MACHINE_TYPE: PCB_ID:4 BUILD:\"today\"",
        "PCB_ID:4 BUILD:\"today\" extra",
        "PCB_ID:4 BUILD:\"today",
        "PCB_ID:4",
        "PCB_ID:4294967297 BUILD:\"today\"",
        "MACHINE_TYPE:E\xff PCB_ID:4 BUILD:\"today\"",
        "MACHINE_TYPE:E2 PCB_ID:-4 BUILD:\"today\"",
        "MACHINE_TYPE:E2 PCB_ID:2147483648 BUILD:\"today\"",
        "MACHINE_TYPE:E2 PCB_ID:4444444444444444444444444 BUILD:\"today\"",
        "MACHINE_TYPE:E2 PCB_ID:4BUILD:\"today\"",
        "MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"today",
        "MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"   \"",
        "MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"today\" junk",
        "MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"01234567890123456789012345678901"
        "23456789012345678901234567890123\"",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(deneb_status_parse_marlin_line(&status, invalid[i]) == DENEB_PARSE_NO_MATCH);
        assert(!status.pcb_id_valid && status.pcb_id == 0 && !status.machine_type[0]);
        assert(strcmp(status.firmware, "Marlin 1.1.0") == 0);
    }
    assert(deneb_status_parse_marlin_line(&status, "echo: MACHINE_TYPE: E2 PCB_ID:\t4 BUILD: \"Apr 30 2020 12:57:04\"") == DENEB_PARSE_VERSION);
    assert(deneb_status_parse_marlin_line(&status, "FIRMWARE_NAME:Marlin") == DENEB_PARSE_VERSION);
    assert(strcmp(status.machine_type, "E2") == 0);
    assert(status.pcb_id == 4);
    assert(status.pcb_id_valid);
    assert(strcmp(status.firmware, "Apr 30 2020 12:57:04") == 0);
    assert(deneb_status_parse_marlin_line(&status, "Error:Line Number is not Last Line Number+1") == DENEB_PARSE_NO_MATCH);
    assert(status.state != DENEB_PRINT_STATE_ERROR);
    assert(deneb_status_parse_marlin_line(&status, "Error:Printer halted") == DENEB_PARSE_FAULT);
    assert(status.state == DENEB_PRINT_STATE_ERROR);
}

/* The run ID is the newest optional field. At the 1,536-byte publisher limit
 * it must never displace an older field such as the G-code advisory or the
 * material, which Control shows to the operator. */
static void test_status_frame_job_run_limit(void)
{
    static const size_t files[] = {10, 64, sizeof(((deneb_status_t *)0)->file) - 1};
    deneb_status_t status;
    deneb_status_payload_t payload;
    char without[1536], with[1536], run[48];
    bool dropped = false, kept = false;

    deneb_status_init(&status);
    deneb_job_lifecycle_start(&status, "", "USB", "11111111-2222-4333-8aaa-bbbbbbbbbbbb",
                              "", 60.0f, 205.0f);
    uint64_t id = status.job_run;
    assert(id);
    snprintf(run, sizeof(run), ",\"jobRun\":\"%" PRIu64 "\"}", id);
    status.state = DENEB_PRINT_STATE_PAUSED;
    snprintf(status.req, sizeof(status.req), "%s", DENEB_PRINT_REQ_PAUSED);
    status.resume_needs_stop = true;
    status.frame_light_pct = 100;
    memset(status.job_material, '"', sizeof(status.job_material) - 1);
    status.job_material[sizeof(status.job_material) - 1] = '\0';
    for (size_t f = 0; f < sizeof(files) / sizeof(files[0]); ++f) {
        memset(status.file, '"', files[f]);
        status.file[files[f]] = '\0';
        for (size_t w = 0; w < sizeof(status.job_warning); ++w) {
            memset(status.job_warning, '"', w);
            status.job_warning[w] = '\0';
            status.job_run = 0;
            int a = deneb_status_serialize_frame(&status, without, sizeof(without));
            status.job_run = id;
            int b = deneb_status_serialize_frame(&status, with, sizeof(with));
            assert(a > 0 && b >= a);
            deneb_status_payload_t older;
            assert(deneb_status_payload_parse(without + 6, &older) == 0);
            assert(deneb_status_payload_parse(with + 6, &payload) == 0);
            assert(!strcmp(payload.job_warning, older.job_warning));
            assert(!strcmp(payload.job_material, older.job_material));
            assert(payload.frame_light_pct == older.frame_light_pct);
            /* Identical up to the closing brace, then only the ID if it fits. */
            assert(!memcmp(with, without, (size_t)a - 1));
            if (b == a) {
                assert(!strcmp(with, without));
                dropped = true;
            } else {
                assert(!strcmp(with + a - 1, run));
                assert(payload.job_run == id);
                kept = true;
            }
        }
    }
    assert(dropped && kept);
}

static void test_home_distance_parser(void)
{
    deneb_status_t status;
    char frame[1536];

    deneb_status_init(&status);
    assert(deneb_status_parse_marlin_line(&status, "G28 home-distance X:0.12 Y:-0.25 Z:1.50") == DENEB_PARSE_HOME_DISTANCE);
    assert(status.home_distance_valid);
    assert(status.home_x > 0.11f && status.home_x < 0.13f);
    assert(status.home_y < -0.24f && status.home_y > -0.26f);
    assert(status.home_z > 1.49f && status.home_z < 1.51f);
    assert(deneb_status_serialize_frame(&status, frame, sizeof(frame)) > 0);
    assert(strstr(frame, "\"homeDistanceValid\":true") != NULL);
}

static void test_flow_control(void)
{
    deneb_flow_control_t flow;
    uint8_t packet[256];
    char sync[8];
    uint8_t seq = 0;
    uint8_t resend = 0;
    size_t written = 0;

    deneb_flow_init(&flow);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet), &written, &seq) == 0);
    assert(seq == DENEB_FLOW_INITIAL_SEQUENCE);
    assert(deneb_flow_inflight(&flow) == 1);
    assert(!deneb_flow_has_pending_barrier(&flow));
    format_sync_packet('o', DENEB_FLOW_INITIAL_SEQUENCE, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    assert(deneb_flow_inflight(&flow) == 0);

    assert(deneb_flow_prepare_packet(&flow, "G28 X Y", packet, sizeof(packet), &written, &seq) == 0);
    assert(seq == DENEB_FLOW_INITIAL_SEQUENCE + 1);
    assert(deneb_flow_has_pending_barrier(&flow));
    format_sync_packet('r', DENEB_FLOW_INITIAL_SEQUENCE + 1, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 2);
    assert(resend == DENEB_FLOW_INITIAL_SEQUENCE + 1);
    assert(flow.handling_resend);
    seq = resend;
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 0);
    assert(deneb_flow_get_resend_packet(&flow, seq, packet, sizeof(packet), &written) == 0);
    assert(written == 13);
    assert(packet[0] == 0xff);
    assert(packet[1] == 0xff);
    assert(packet[2] == DENEB_FLOW_INITIAL_SEQUENCE + 1);
    assert(packet[3] == 7);
    assert(memcmp(packet + 4, "G28 X Y", 7) == 0);
    format_sync_packet('o', DENEB_FLOW_INITIAL_SEQUENCE + 1, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    assert(!flow.handling_resend);
    assert(!deneb_flow_has_pending_barrier(&flow));

    deneb_flow_init(&flow);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    assert(deneb_flow_handle_response(
               &flow,
               "Error:ProtoError:Sequence number is unexpected (received, expected): 0,1",
               &resend) == 0);
    assert(deneb_flow_inflight(&flow) == 2 && deneb_flow_can_send(&flow));
    /* The first was taken. The second goes out again, once for both refusals,
     * and before any other. */
    format_sync_packet('r', 1, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 2);
    assert(resend == 1 && flow.next_sequence == 2);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 0);
    assert(deneb_flow_inflight(&flow) == 1 && !deneb_flow_can_send(&flow));
    assert(flow.reject_count == 2 && flow.resend_count == 1);
    /* Both were taken after all, and only the answers were lost. */
    format_sync_packet('r', 2, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    assert(deneb_flow_inflight(&flow) == 0 && deneb_flow_can_send(&flow));
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 0);

    /* The same packet is not sent again without end. */
    deneb_flow_init(&flow);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    format_sync_packet('r', 0, 5, sync);
    for (int i = 0; i < DENEB_FLOW_RESEND_ATTEMPT_LIMIT; ++i) {
        assert(deneb_flow_handle_response(&flow, sync, &resend) == 2);
        flow.handling_resend = 0;
    }
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 3);

    deneb_flow_init(&flow);
    assert(deneb_flow_prepare_packet(&flow, "M105", packet, sizeof(packet),
                                     &written, &seq) == 0);
    format_sync_packet('r', 7, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 3);
    assert(flow.next_sequence == 1);
    assert(flow.last_proto_expected_sequence == 7);
    deneb_flow_resync_to_expected(&flow);
    assert(flow.next_sequence == 7);
    assert(deneb_flow_inflight(&flow) == 0);

    deneb_flow_init(&flow);
    for (int i = 0; i < 10; i++) {
        assert(deneb_flow_prepare_packet(&flow, "M105", packet,
                                         sizeof(packet), &written, &seq) == 0);
        format_sync_packet('o', seq, 5, sync);
        assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    }
    assert(deneb_flow_inflight(&flow) == 0);
    assert(deneb_flow_handle_response(&flow, "Resend: 4", &resend) == 3);
    assert(resend == 0);

    assert(deneb_flow_handle_response(&flow, "Resend: 220", &resend) == 3);
    assert(flow.next_sequence == 10);
    assert(deneb_flow_inflight(&flow) == 0);

    deneb_flow_init(&flow);
    for (int i = 0; i < 10; i++) {
        assert(deneb_flow_prepare_packet(&flow, "M105", packet,
                                         sizeof(packet), &written, &seq) == 0);
        format_sync_packet('o', seq, 5, sync);
        assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    }
    format_sync_packet('r', 4, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 3);
    assert(resend == 0);

    format_sync_packet('r', 220, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 3);
    assert(flow.next_sequence == 10);
    assert(deneb_flow_inflight(&flow) == 0);

    deneb_flow_init(&flow);
    for (int i = 0; i < 4; i++) {
        assert(deneb_flow_prepare_packet(&flow, "G1 Z0.20 F60", packet,
                                         sizeof(packet), &written, &seq) == 0);
    }
    format_sync_packet('o', 200, 0, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 0);
    assert(deneb_flow_inflight(&flow) == 4);
    assert(flow.ack_count == 0);
    format_sync_packet('o', 1, 0, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    assert(deneb_flow_inflight(&flow) == 2);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == -2);
    format_sync_packet('q', 1, 2, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 0);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z-0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == -2);

    deneb_flow_clear_inflight(&flow);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);

    deneb_flow_init(&flow);
    for (int i = 0; i < 260; i++) {
        assert(deneb_flow_prepare_packet(&flow, "M105", packet,
                                         sizeof(packet), &written, &seq) == 0);
        assert(seq != 255);
        format_sync_packet('o', seq, 5, sync);
        assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    }
    assert(flow.next_sequence == 5);
    assert(deneb_flow_inflight(&flow) == 0);

    deneb_flow_init(&flow);
    flow.next_sequence = 253;
    assert(deneb_flow_prepare_packet(&flow, "G1 Z-0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(seq == 253);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z-0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(seq == 254);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z-0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(seq == 0);
    assert(deneb_flow_prepare_packet(&flow, "G1 Z-0.20 F60", packet,
                                     sizeof(packet), &written, &seq) == 0);
    assert(seq == 1);
    assert(deneb_flow_inflight(&flow) == 4);
    format_sync_packet('o', 0, 5, sync);
    assert(deneb_flow_handle_response(&flow, sync, &resend) == 1);
    assert(deneb_flow_inflight(&flow) == 1);
    assert(flow.ack_count == 3);
}

static void test_service_poll_motion_stub(void)
{
    deneb_print_service_t svc;

    deneb_print_service_init(&svc);
    assert(deneb_print_service_poll_motion(&svc) == 0);
}

static void test_service_startup_status_probe(void)
{
    deneb_print_service_t svc;
    const char *format_idle = "CHECK_IDLE<{\"format\":true}";
    char reply[128];
    int wire[2];
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;
    svc.startup_status_probe_pending = 1;
    svc.firmware_probe_pending = 1;

    test_monotonic_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!svc.startup_status_probe_pending);
    assert(svc.firmware_probe_pending);
    assert(svc.firmware_probe_attempts == 1);
    assert(deneb_flow_inflight(&svc.flow) == 3);
    uint8_t version = expect_controller_command(wire[1], "M115");
    uint8_t temperature = expect_controller_command(wire[1], "M105");
    uint8_t position = expect_controller_command(wire[1], "M114");
    assert(deneb_printsvc_ipc_handle_frame(&svc, format_idle, reply, sizeof(reply)) == 0);
    controller_acknowledge(wire[1], version, NULL);
    controller_acknowledge(wire[1], temperature, NULL);
    controller_acknowledge(wire[1], position, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    test_monotonic_ms = 999;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_command(wire[1], "M105");
    expect_controller_command(wire[1], "M114");
    expect_controller_quiet(wire[1]);
    assert(svc.firmware_probe_pending && svc.firmware_probe_attempts == 1);

    /* A manual adjustment can share the controller window with the probes. */
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"M142 w128\"]", reply, sizeof(reply)) == 0);
    uint8_t light = expect_controller_command(wire[1], "M142 w128");
    /* Cancelling a queued job does not need the adjustment to drain. */
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) == 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, format_idle, reply, sizeof(reply)) < 0);
    assert(deneb_command_reply_result(reply, strlen(reply)) == DENEB_COMMAND_STALE);
    controller_acknowledge(wire[1], light, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, format_idle, reply, sizeof(reply)) == 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CHECK_IDLE<{}", reply, sizeof(reply)) == 0);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_service_firmware_probe_retries_until_bounded(void)
{
    deneb_print_service_t svc;
    FILE *serial_file;
    int serial_fd;
    uint8_t buf[512];
    ssize_t n;

    deneb_print_service_init(&svc);
    serial_file = tmpfile();
    assert(serial_file != NULL);
    serial_fd = dup(fileno(serial_file));
    assert(serial_fd >= 0);
    svc.serial.fd = serial_fd;
    svc.serial_ready = 1;
    svc.firmware_probe_pending = 1;
    svc.firmware_probe_attempts = 1;
    svc.firmware_probe_ticks = 19;

    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(svc.firmware_probe_pending);
    assert(svc.firmware_probe_attempts == 2);
    assert(svc.firmware_probe_ticks == 0);
    assert(deneb_flow_inflight(&svc.flow) == 1);
    assert(lseek(serial_fd, 0, SEEK_SET) == 0);
    n = read(serial_fd, buf, sizeof(buf));
    assert(n > 0);
    assert(buffer_contains_bytes(buf, (size_t)n, "M115"));
    assert(!buffer_contains_bytes(buf, (size_t)n, "M105"));
    assert(!buffer_contains_bytes(buf, (size_t)n, "M114"));

    deneb_print_service_close(&svc);
    fclose(serial_file);

    deneb_print_service_init(&svc);
    serial_file = tmpfile();
    assert(serial_file != NULL);
    serial_fd = dup(fileno(serial_file));
    assert(serial_fd >= 0);
    svc.serial.fd = serial_fd;
    svc.serial_ready = 1;
    svc.firmware_probe_pending = 1;
    assert(deneb_status_parse_marlin_line(&svc.status,
        " MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"Apr 30 2020\"") == DENEB_PARSE_VERSION);

    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!svc.firmware_probe_pending);
    assert(deneb_flow_inflight(&svc.flow) == 0);

    deneb_print_service_close(&svc);
    fclose(serial_file);

    deneb_print_service_init(&svc);
    serial_file = tmpfile();
    assert(serial_file != NULL);
    serial_fd = dup(fileno(serial_file));
    assert(serial_fd >= 0);
    svc.serial.fd = serial_fd;
    svc.serial_ready = 1;
    svc.firmware_probe_pending = 1;
    svc.firmware_probe_attempts = 6;
    svc.firmware_probe_ticks = 19;

    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!svc.firmware_probe_pending);
    assert(deneb_flow_inflight(&svc.flow) == 0);

    deneb_print_service_close(&svc);
    fclose(serial_file);
}

/* Follow controller identity from the service status through the published
 * payload, the Web status state and the /api/v1/printer root. */
static void assert_api_identity(const deneb_status_t *status,
                                const char *firmware, const char *machine,
                                int pcb_id, int valid, const char *state_name)
{
    deneb_backend_status_state_t state;
    deneb_printer_status_response_t response;
    char retained[128] = "", payload[1536], root[DENEB_PRINTER_ROOT_CAP];
    char value[96], expected[128];

    assert(deneb_status_serialize_payload(status, payload, sizeof(payload)) > 0);
    assert(!strstr(payload, "\"firmware\":\"none\""));
    assert(!strstr(payload, "\"machineType\":\"none\""));
    deneb_status_state_init(&state);
    assert(deneb_status_state_apply_json(&state, NULL, payload, retained,
                                          sizeof(retained), NULL, 1) == 0);
    deneb_printer_status_response_init(&response);
    response.firmware = state.firmware;
    response.machine_type = state.machine_type;
    response.pcb_id = state.pcb_id;
    response.pcb_id_valid = state.pcb_id_valid;
    assert(deneb_printer_status_response_format_um_root(
               &response, root, sizeof(root)) > 0);
    assert(deneb_json_get_value(root, "firmware", value, sizeof(value)) == 0);
    assert(!strcmp(value, firmware));
    assert(deneb_json_get_value(root, "machine_type", value, sizeof(value)) == 0);
    assert(!strcmp(value, machine));
    snprintf(expected, sizeof(expected),
             "\"pcb_id\":%d,\"pcb_id_valid\":%s,\"controller_identity\":\"%s\",",
             pcb_id, valid ? "true" : "false", state_name);
    assert(strstr(root, expected) != NULL);
}

static void test_controller_identity_states(void)
{
    deneb_status_t status;

    /* Missing: nothing reported yet. Empty fields, never a placeholder. */
    deneb_status_init(&status);
    assert_api_identity(&status, "", "", 0, 0, DENEB_CONTROLLER_IDENTITY_UNKNOWN);

    /* Partial: a generic banner names firmware but not the machine or board. */
    assert(deneb_status_parse_marlin_line(&status,
        "FIRMWARE_NAME:Marlin SOURCE_CODE_URL:example") == DENEB_PARSE_VERSION);
    assert_api_identity(&status, "Marlin", "", 0, 0,
                        DENEB_CONTROLLER_IDENTITY_PARTIAL);

    /* Populated: the Connect line supplies all three together. */
    assert(deneb_status_parse_marlin_line(&status,
        " MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"Jan 01 2000 00:00:00\"") ==
        DENEB_PARSE_VERSION);
    assert_api_identity(&status, "Jan 01 2000 00:00:00", "E2", 4, 1,
                        DENEB_CONTROLLER_IDENTITY_COMPLETE);

    /* Later partial reports cannot downgrade a complete report. */
    assert(deneb_status_parse_marlin_line(&status,
        " PCB_ID:4 BUILD:\"Apr  4 2022 13:13:25\"") == DENEB_PARSE_VERSION);
    assert(deneb_status_parse_marlin_line(&status, "FIRMWARE_NAME:Marlin") ==
           DENEB_PARSE_VERSION);
    assert_api_identity(&status, "Jan 01 2000 00:00:00", "E2", 4, 1,
                        DENEB_CONTROLLER_IDENTITY_COMPLETE);

    /* Any one field alone is partial; a placeholder board ID is not valid. */
    assert(!strcmp(deneb_printer_status_response_identity_state(NULL, NULL, 0),
                   DENEB_CONTROLLER_IDENTITY_UNKNOWN));
    assert(!strcmp(deneb_printer_status_response_identity_state("", "E2", 0),
                   DENEB_CONTROLLER_IDENTITY_PARTIAL));
    assert(!strcmp(deneb_printer_status_response_identity_state("", "", 1),
                   DENEB_CONTROLLER_IDENTITY_PARTIAL));
    assert(!strcmp(deneb_printer_status_response_identity_state("b", "", 1),
                   DENEB_CONTROLLER_IDENTITY_PARTIAL));
    assert(!deneb_printer_status_response_identity_complete("b", "E2", 0));
    assert(deneb_printer_status_response_identity_complete("b", "E2", 1));
}

/* A Connect identity line that arrives after the bounded M115 retries have
 * ended still updates the published identity, and sends nothing new. */
static void test_service_late_m115_updates_identity(void)
{
    static const char late[] =
        " MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"Jan 01 2000 00:00:00\"\n";
    deneb_print_service_t svc;
    int wire[2];
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;
    svc.status.state = DENEB_PRINT_STATE_IDLE;
    svc.startup_status_probe_pending = 1;
    svc.firmware_probe_pending = 1;

    test_monotonic_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    uint8_t version = expect_controller_command(wire[1], "M115");
    uint8_t temperature = expect_controller_command(wire[1], "M105");
    uint8_t position = expect_controller_command(wire[1], "M114");
    controller_acknowledge(wire[1], version, "FIRMWARE_NAME:Marlin\n");
    controller_acknowledge(wire[1], temperature, NULL);
    controller_acknowledge(wire[1], position, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.firmware_probe_pending);
    assert_api_identity(&svc.status, "Marlin", "", 0, 0,
                        DENEB_CONTROLLER_IDENTITY_PARTIAL);

    /* Stock 1.5.3 under simavr sends this two-field M115 response. Do
     * not borrow the missing machine name from a profile or PCB ID. */
    const char first[] = " PCB_ID:4 BUILD:\"Apr  4 ";
    controller_send(wire[1], first, sizeof(first) - 1);
    assert(deneb_print_service_poll_motion(&svc) >= 0);
    assert(!svc.status.pcb_id_valid);
    const char tail[] = "2022 13:13:25\"\n";
    controller_send(wire[1], tail, sizeof(tail) - 1);
    assert(deneb_print_service_poll_motion(&svc) >= 0);
    assert(svc.firmware_probe_pending);
    assert_api_identity(&svc.status, "Apr  4 2022 13:13:25", "", 4, 1,
                        DENEB_CONTROLLER_IDENTITY_PARTIAL);

    /* Retries are exhausted: the service stops asking. */
    svc.firmware_probe_attempts = 6;
    test_monotonic_ms = 500;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(!svc.firmware_probe_pending);
    expect_controller_quiet(wire[1]);

    controller_send(wire[1], late, sizeof(late) - 1);
    assert(deneb_print_service_poll_motion(&svc) >= 0);
    expect_controller_quiet(wire[1]);
    assert(!svc.firmware_probe_pending);
    assert_api_identity(&svc.status, "Jan 01 2000 00:00:00", "E2", 4, 1,
                        DENEB_CONTROLLER_IDENTITY_COMPLETE);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void acknowledge_status_probes(int fd, const char *temperature_report)
{
    uint8_t temperature = expect_controller_command(fd, "M105");
    uint8_t position = expect_controller_command(fd, "M114");
    expect_controller_quiet(fd);
    controller_acknowledge(fd, temperature, temperature_report);
    controller_acknowledge(fd, position, NULL);
}

static void test_service_idle_status_probe_ignores_rpc_wakes(void)
{
    deneb_print_service_t svc;
    int wire[2];
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;

    test_monotonic_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    for (int i = 0; i < 100; ++i)
        assert(deneb_print_service_poll_motion(&svc) == 0);
    test_monotonic_ms = 999;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    acknowledge_status_probes(wire[1], NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    expect_controller_quiet(wire[1]);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_service_active_and_heating_status_probes(void)
{
    deneb_print_service_t svc;
    int wire[2];
    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;

    test_monotonic_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    deneb_heater_wait_start(&svc.heater_wait, 60.0f, 210.0f, 1.0f);
    for (test_monotonic_ms = 1; test_monotonic_ms < 40; ++test_monotonic_ms)
        assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    assert(deneb_print_service_poll_motion(&svc) == 0);
    acknowledge_status_probes(wire[1], "T:48.0 /210.0 B:40.0 /60.0\n");
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(svc.heater_wait.active);
    assert(svc.status.head_t_cur == 48.0f && svc.status.bed_t_cur == 40.0f);
    expect_controller_quiet(wire[1]);

    svc.heater_wait.active = 0;
    svc.job_active = 1;
    test_monotonic_ms = 79;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    test_monotonic_ms = 80;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    acknowledge_status_probes(wire[1], NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    expect_controller_quiet(wire[1]);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_service_status_probe_waits_for_busy_flow(void)
{
    deneb_print_service_t svc;
    int wire[2];
    start_active_controller_fixture(&svc, wire);

    test_monotonic_ms = 0;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, "G1 X32") == 0);
    uint8_t move = expect_controller_command(wire[1], "G1 X32");
    test_monotonic_ms = 2000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    assert(deneb_flow_inflight(&svc.flow) == 1);

    controller_acknowledge(wire[1], move, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    acknowledge_status_probes(wire[1], NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    test_monotonic_ms = 2039;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    expect_controller_quiet(wire[1]);
    test_monotonic_ms = 2040;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    acknowledge_status_probes(wire[1], NULL);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_service_slow_status_probes_allow_job_progress(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char path[256];
    const char *tmp = getenv("TMPDIR");
    int length = snprintf(path, sizeof(path), "%s/deneb-slow-probes-XXXXXX",
                          tmp ? tmp : "/tmp");
    assert(length >= 0 && (size_t)length < sizeof(path));
    int fd = mkstemp(path);
    assert(fd >= 0);
    const char gcode[] = "G1 X1\nG1 X2\n";
    assert(write(fd, gcode, sizeof(gcode) - 1) == (ssize_t)(sizeof(gcode) - 1));
    assert(close(fd) == 0);

    start_active_controller_fixture(&svc, wire);
    assert(deneb_gcode_stream_open(&svc.job_stream, path) == 0);
    assert(unlink(path) == 0);

    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    uint8_t first_line = expect_controller_command(wire[1], "G1 X1");

    test_monotonic_ms = 1050;
    controller_acknowledge(wire[1], first_line, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    acknowledge_status_probes(wire[1], NULL);

    /* The serial ACKs reach the next IPC tick after the 40 ms deadline. */
    test_monotonic_ms = 1100;
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    uint8_t second_line = expect_controller_command(wire[1], "G1 X2");

    test_monotonic_ms = 1150;
    controller_acknowledge(wire[1], second_line, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    acknowledge_status_probes(wire[1], NULL);

    test_monotonic_ms = 1200;
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    assert(svc.finish_cleanup_pending);
    expect_controller_quiet(wire[1]);

    close(wire[1]);
    deneb_print_service_close(&svc);
    test_monotonic_ms = -1;
}

static void test_service_slow_status_probes_allow_cold_job_homing_drain(void)
{
    deneb_print_service_t svc;
    int wire[2];
    char path[256], frame[352], reply[128];
    const char *tmp = getenv("TMPDIR");
    int length = snprintf(path, sizeof(path), "%s/deneb-cold-job-XXXXXX",
                          tmp ? tmp : "/tmp");
    assert(length >= 0 && (size_t)length < sizeof(path));
    int fd = mkstemp(path);
    assert(fd >= 0);
    const char gcode[] = "G1 X1\n";
    assert(write(fd, gcode, sizeof(gcode) - 1) == (ssize_t)(sizeof(gcode) - 1));
    assert(close(fd) == 0);

    start_active_controller_fixture(&svc, wire);
    svc.job_active = 0;
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\",\"bedTset\":45,\"headTset\":180}", path);
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) == 0);
    assert(svc.heater_wait.active);

    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    uint8_t mode = expect_controller_command(wire[1], "G90");
    assert(deneb_print_service_poll_job(&svc) == 0);
    controller_acknowledge(wire[1], mode, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    static const char *const reset[] = {"M220 S100", "M221 S100", "M203 E45", "M206 X0 Y0 Z0"};
    for (size_t i = 0; i < sizeof(reset) / sizeof(reset[0]); ++i) {
        controller_acknowledge(wire[1], expect_controller_command(wire[1], reset[i]), NULL);
        assert(deneb_print_service_poll_motion(&svc) > 0);
    }
    assert(deneb_print_service_poll_job(&svc) == 1);
    uint8_t home = expect_controller_command(wire[1], "G28 X Y Z");
    assert(deneb_print_service_poll_job(&svc) == 0);

    test_monotonic_ms = 1010;
    controller_acknowledge(wire[1], home, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 1);
    uint8_t park = expect_controller_command(wire[1], "G0 X105 Y0 F9000");
    assert(deneb_print_service_poll_job(&svc) == 0);
    int homing_drain_stage = svc.job_prepare_stage;

    test_monotonic_ms = 1050;
    controller_acknowledge(wire[1], park, NULL);
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_prepare_stage == homing_drain_stage);
    acknowledge_status_probes(wire[1], "T:20.0 /180.0 B:20.0 /45.0\n");

    test_monotonic_ms = 1100;
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_prepare_stage != homing_drain_stage);
    assert(svc.heater_wait.active);
    assert(!deneb_heater_wait_ready(&svc.heater_wait, &svc.status));
    expect_controller_quiet(wire[1]);

    /* The next tick can collect temperatures even though heating blocks work. */
    test_monotonic_ms = 1110;
    assert(deneb_print_service_poll_motion(&svc) == 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    acknowledge_status_probes(wire[1], "T:180.0 /180.0 B:45.0 /45.0\n");

    test_monotonic_ms = 1160;
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(!svc.heater_wait.active);

    close(wire[1]);
    deneb_print_service_close(&svc);
    assert(unlink(path) == 0);
    test_monotonic_ms = -1;
}

static void test_heater_wait(void)
{
    deneb_heater_wait_t wait;
    deneb_status_t status;

    deneb_heater_wait_init(&wait);
    deneb_status_init(&status);
    deneb_heater_wait_start(&wait, 60.0f, 210.0f, 1.0f);
    deneb_heater_wait_apply_status(&wait, &status);
    assert(status.state == DENEB_PRINT_STATE_PREPARING);
    assert(status.bed_t_set == 60.0f);
    assert(status.head_t_set == 210.0f);
    status.bed_t_cur = 59.1f;
    status.head_t_cur = 209.2f;
    assert(deneb_heater_wait_ready(&wait, &status));
    status.head_t_cur = 200.0f;
    assert(!deneb_heater_wait_ready(&wait, &status));

    deneb_heater_wait_start(&wait, 0.0f, 200.0f, 1.0f);
    deneb_status_init(&status);
    status.head_t_cur = 199.2f;
    assert(deneb_heater_wait_ready(&wait, &status));
    status.head_t_cur = 198.0f;
    assert(!deneb_heater_wait_ready(&wait, &status));
}

static void test_sha256(void)
{
    deneb_sha256_t sha;
    uint8_t digest[32];
    char hex[65];

    deneb_sha256_init(&sha);
    deneb_sha256_update(&sha, (const uint8_t *)"abc", 3);
    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
}

static void test_motion_policy(void)
{
    deneb_motion_policy_t policy;

    deneb_motion_policy_abort(&policy, false);
    assert(policy.count == 8);
    assert(strcmp(policy.commands[0], "M401") == 0);
    assert(strcmp(policy.commands[1], "M104 S0") == 0);
    assert(strcmp(policy.commands[2], "M140 S0") == 0);
    assert(strcmp(policy.commands[3], DENEB_GCODE_FAN_OFF) == 0);
    assert(strcmp(policy.commands[4], DENEB_GCODE_WAIT_FOR_MOVES) == 0);
    assert(strcmp(policy.commands[5], DENEB_GCODE_ABSOLUTE_MODE) == 0);
    assert(strcmp(policy.commands[6], "M82") == 0);
    assert(strcmp(policy.commands[7], DENEB_GCODE_DISABLE_ALL_STEPPERS) == 0);
    assert(!deneb_motion_policy_contains_xy_home(&policy));

    /* The end of the print, heaters, then the reading and the position that
     * decide the moves. */
    deneb_motion_policy_finish(&policy);
    assert(policy.count == 5);
    assert(strcmp(policy.commands[0], DENEB_GCODE_WAIT_FOR_MOVES) == 0);
    assert(strcmp(policy.commands[1], "M104 S0") == 0);
    assert(strcmp(policy.commands[2], "M140 S0") == 0);
    assert(strcmp(policy.commands[3], "M105") == 0);
    assert(strcmp(policy.commands[4], "M114") == 0);
    static const char *const moves[] = {
        "G92 E0", "M221 S100", DENEB_GCODE_RELATIVE_MODE, "G1 X10 Y-10 E-6.5 F9000", "G1 Z3 F2400",
        "G28 X Y", "G1 E6.5 F900", DENEB_GCODE_ABSOLUTE_MODE, DENEB_GCODE_HOME_Z,
        DENEB_GCODE_FAN_OFF, DENEB_GCODE_WAIT_FOR_MOVES, DENEB_GCODE_DISABLE_ALL_STEPPERS};
    deneb_motion_policy_finish_moves(&policy, 210, true, 40, 200);
    assert(policy.count == sizeof(moves) / sizeof(moves[0]));
    for (size_t i = 0; i < policy.count; ++i)
        assert(strcmp(policy.commands[i], moves[i]) == 0);
    assert(deneb_motion_policy_contains_xy_home(&policy));
    deneb_motion_policy_finish_moves(&policy, 210, false, 40, 200);
    assert(strcmp(policy.commands[3], "G1 E-6.5 F2700") == 0);
    /* Too cold to give the filament back in time: no retract either. */
    deneb_motion_policy_finish_moves(&policy, 189, true, 40, 200);
    assert(policy.count == sizeof(moves) / sizeof(moves[0]) - 2);
    assert(strcmp(policy.commands[3], "G1 Z3 F2400") == 0);
    assert(strcmp(policy.commands[5], DENEB_GCODE_ABSOLUTE_MODE) == 0);

    deneb_motion_policy_pause(&policy);
    assert(policy.count == 2);
    assert(strcmp(policy.commands[0], "M400") == 0);
    assert(strcmp(policy.commands[1], "M104 S0") == 0);

    assert(deneb_motion_policy_resume(&policy, 210.0f) == 0);
    assert(policy.count == 2);
    assert(strcmp(policy.commands[0], "M104 S210") == 0);
    assert(strcmp(policy.commands[1], "M105") == 0);

    assert(deneb_motion_policy_resume(&policy, 189.25f) == 0);
    assert(strcmp(policy.commands[0], "M104 S189.25") == 0);

    const float invalid[] = {NAN, INFINITY, -1, 0, 0.01f, DENEB_GCODE_MAX_NOZZLE_TEMP_C + 1};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(deneb_motion_policy_resume(&policy, invalid[i]) < 0);
        assert(policy.count == 0);
    }
}

static void test_motion_firmware_cache(void)
{
    char dir[256], hex_path[sizeof(dir) + 16], cache_path[sizeof(dir) + 16];
    char programmer_path[sizeof(dir) + 16];
    const char *tmp = getenv("TMPDIR");
    int length = snprintf(dir, sizeof(dir), "%s/deneb-motion-fw-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    assert(length >= 0 && (size_t)length < sizeof(dir) && mkdtemp(dir));
    snprintf(hex_path, sizeof(hex_path), "%s/motion.hex", dir);
    snprintf(cache_path, sizeof(cache_path), "%s/motion.sha256", dir);
    snprintf(programmer_path, sizeof(programmer_path), "%s/programmer", dir);
    char hash[65];
    FILE *f = fopen(hex_path, "wb");
    assert(f != NULL);
    fputs(":00000001FF\n", f);
    fclose(f);

    assert(deneb_motion_firmware_hash_file(hex_path, hash) == 0);
    assert(strlen(hash) == 64);
    assert(deneb_motion_firmware_check_cache(hex_path, cache_path, hash) == DENEB_MOTION_FW_PROGRAM_REQUIRED);
    assert(deneb_motion_firmware_ensure(hex_path, cache_path, programmer_path, 0) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);
    assert(deneb_motion_firmware_ensure(hex_path, cache_path, programmer_path, 1) ==
           DENEB_MOTION_FW_ERROR);
    assert(deneb_motion_firmware_check_cache(hex_path, cache_path, hash) ==
           DENEB_MOTION_FW_PROGRAM_REQUIRED);

    static const char programmer[] =
        "#!/bin/sh\n[ \"$#\" -eq 1 ] && [ \"$1\" = \"${0%/*}/motion.hex\" ]\n";
    int fd = open(programmer_path, O_WRONLY | O_CREAT | O_EXCL, 0700);
    assert(fd >= 0);
    assert(write(fd, programmer, sizeof(programmer) - 1) == sizeof(programmer) - 1);
    assert(close(fd) == 0);
    assert(deneb_motion_firmware_ensure(hex_path, cache_path, programmer_path, 1) ==
           DENEB_MOTION_FW_PROGRAMMED);
    assert(unlink(programmer_path) == 0);
    assert(deneb_motion_firmware_check_cache(hex_path, cache_path, hash) == DENEB_MOTION_FW_CACHE_MATCH);
    assert(deneb_motion_firmware_ensure(hex_path, cache_path, programmer_path, 1) ==
           DENEB_MOTION_FW_CACHE_MATCH);
    assert(unlink(hex_path) == 0);
    assert(unlink(cache_path) == 0);
    assert(rmdir(dir) == 0);
}

static void test_pending_job_structure(void)
{
    char path[] = "/tmp/deneb-queue-shape-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && close(fd) == 0);
    deneb_pending_job_file_t job;
    deneb_pending_job_action_plan_t plan;
    const char *prefix = "[{\"deneb_tracker\":42,\"path\":\"first.gcode\",";
    const char *changes = "\"configuration_changes_required\":["
        "{\"type_of_change\":\"material_change\",\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]";
    FILE *f = fopen(path, "wb");
    assert(f);
    fprintf(f, "%s\"name\":\"configuration_changes_required\","
            "\"metadata\":{\"deneb_tracker\":99,\"path\":\"other\",\"configuration_changes_required\":[]},"
            "%s, \"status\" : \"wait_user_action\"}]", prefix, changes);
    assert(fclose(f) == 0);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(job.tracker == 42 && !strcmp(job.path, "first.gcode"));
    assert(job.material.required && !strcmp(job.material.target, "PETG"));
    assert(deneb_pending_job_file_plan_action(&job, DENEB_PRINT_REQ_PREPARE, &plan) == 0);

    /* A failed publish must leave the complete original record in place. */
    char staging[sizeof(path) + sizeof(".tmp")];
    snprintf(staging, sizeof(staging), "%s.tmp", path);
    assert(mkdir(staging, 0700) == 0);
    assert(deneb_pending_job_file_finish_action(path, &job, &plan) < 0);
    deneb_pending_job_file_t unchanged;
    assert(deneb_pending_job_file_load(path, &unchanged) == 0);
    assert(deneb_pending_job_file_matches(&job, &unchanged));
    assert(rmdir(staging) == 0);

    /* A reader opened before publication still sees the original record. */
    f = fopen(path, "rb");
    assert(f);
    assert(deneb_pending_job_file_finish_action(path, &job, &plan) == 0);
    char raw[1024];
    assert(fgets(raw, sizeof(raw), f) && fclose(f) == 0);
    assert(strstr(raw, changes) && strstr(raw, "\"wait_user_action\""));
    assert(deneb_pending_job_file_read_raw_array(path, raw, sizeof(raw), NULL) == 0);
    assert(strstr(raw, "\"configuration_changes_handled\"") && strstr(raw, "\"pre_print\""));
    struct stat st;
    assert(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    assert(access(staging, F_OK) < 0 && errno == ENOENT);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(!deneb_pending_job_file_has_conflict(&job));
    assert(!strcmp(job.name, "configuration_changes_required"));

    const char *bad[] = {
        "\"name\":\"unterminated",
        "\"name\":\"trailing\\",
        "\"configuration_changes_required\":[{\"origin_name\":\"unterminated",
        "\"metadata\":{}},{\"deneb_tracker\":7,\"configuration_changes_required\":["
            "{\"type_of_change\":\"material_change\",\"origin_name\":\"A\",\"target_name\":\"B\"}]}]",
        "\"deneb_tracker\":43}]",
        "\"path\":\"second.gcode\"}]",
        "\"metadata\":[[[[[[[[[[]]]]]]]]]]}]",
        "\"status\":\"wait_user_action\",\"metadata\":{\"configuration_changes_required\":[]}}]"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]) + 2; ++i) {
        f = fopen(path, "wb");
        assert(f);
        if (i < 2)
            fprintf(f, "%s%s,%s}]", prefix, changes,
                    i ? changes : "\"configuration_changes_required\":false");
        else
            fprintf(f, "%s%s", prefix, bad[i - 2]);
        assert(fclose(f) == 0);
        assert(deneb_pending_job_file_load(path, &job) == 0 && job.invalid_changes);
        assert(job.tracker == 42 && !strcmp(job.path, "first.gcode"));
        assert(!job.material.required && !job.nozzle.required);
        assert(deneb_pending_job_file_plan_action(&job, DENEB_PRINT_REQ_PREPARE, &plan) < 0);
        assert(deneb_pending_job_file_plan_action(&job, DENEB_COMMAND_VERB_ABORT, &plan) == 0);
    }
    assert(unlink(path) == 0);
    char lock[128];
    snprintf(lock, sizeof(lock), "%s.lock", path);
    assert(unlink(lock) == 0);
}

static void test_pending_job_file_contract(void)
{
    const char *path = "/tmp/deneb-pending-job-file-test.json";
    deneb_pending_job_file_t job;
    deneb_pending_job_action_plan_t plan;
    deneb_pending_job_upload_check_t upload;
    char raw[1024];
    char display[128];
    size_t raw_len = 0;
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    fputs("[{\"name\":\"Cube\",\"path\":\"/home/3D/cube.gcode\","
          "\"status\":\"wait_user_action\",\"deneb_tracker\":42,"
          "\"configuration_changes_required\":["
          "{\"type_of_change\":\"material_change\","
          "\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]}]\n", f);
    fclose(f);

    assert(deneb_pending_job_file_read_raw_array(path, raw, sizeof(raw), &raw_len) == 0);
    assert(raw_len > 0);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(job.tracker == 42);
    assert(strcmp(job.name, "Cube") == 0);
    assert(strcmp(job.path, "/home/3D/cube.gcode") == 0);
    assert(strcmp(job.material.loaded, "PLA") == 0);
    assert(strcmp(job.material.target, "PETG") == 0);
    assert(deneb_pending_job_file_is_pending(&job));
    assert(deneb_pending_job_file_has_path(&job));
    assert(deneb_pending_job_file_has_conflict(&job));
    assert(deneb_pending_job_file_plan_action(&job, DENEB_PRINT_REQ_PREPARE,
                                              &plan) == 0);
    assert(plan.kind == DENEB_PENDING_JOB_ACTION_START);
    assert(strcmp(plan.command, DENEB_COMMAND_VERB_JOB) == 0);
    assert(strcmp(plan.path, "/home/3D/cube.gcode") == 0);
    assert(strcmp(plan.source, DENEB_PRINT_DEFAULT_JOB_SOURCE) == 0);
    assert(strcmp(plan.uuid, DENEB_PRINT_DEFAULT_JOB_UUID) == 0);
    assert(plan.tracker == 42);
    assert(plan.mark_handled_after_success);
    assert(!plan.clear_after_success);
    assert(deneb_pending_job_file_finish_action(path, &job, &plan) == 0);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(deneb_pending_job_file_is_pending(&job));
    assert(deneb_pending_job_file_has_path(&job));
    assert(!deneb_pending_job_file_has_conflict(&job));

    assert(deneb_pending_job_file_plan_action(&job, DENEB_COMMAND_VERB_ABORT,
                                              &plan) == 0);
    assert(plan.kind == DENEB_PENDING_JOB_ACTION_ABORT);
    assert(strcmp(plan.command, DENEB_COMMAND_VERB_ABORT) == 0);
    assert(plan.tracker == 42);
    assert(!plan.mark_handled_after_success);
    assert(plan.clear_after_success);
    assert(deneb_pending_job_file_finish_action(path, &job, &plan) == 0);
    assert(deneb_pending_job_file_load(path, &job) != 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("[{\"deneb_tracker\":42,\"name\":\"Cube\","
          "\"path\":\"/home/3D/cube.gcode\","
          "\"status\":\"wait_user_action\","
          "\"configuration_changes_required\":["
          "{\"type_of_change\":\"material_change\","
          "\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}]}]\n", f);
    fclose(f);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(deneb_pending_job_file_plan_action(&job, "PAUSE", &plan) != 0);
    assert(deneb_pending_job_file_check_upload(&job, "/tmp/cube.gcode",
                                               "fallback.gcode",
                                               &upload) == 0);
    assert(upload.status == DENEB_PENDING_JOB_UPLOAD_DUPLICATE);
    assert(strcmp(upload.path, "/home/3D/cube.gcode") == 0);
    assert(strcmp(upload.display_name, "Cube") == 0);
    assert(upload.tracker == 42);
    assert(deneb_pending_job_file_check_upload(&job, "/tmp/other.gcode",
                                               "fallback.gcode",
                                               &upload) == 0);
    assert(upload.status == DENEB_PENDING_JOB_UPLOAD_BLOCKED);
    assert(strcmp(upload.path, "/home/3D/cube.gcode") == 0);
    assert(deneb_pending_job_file_same_path(job.path, "/tmp/cube.gcode"));
    assert(deneb_pending_job_file_display_name(&job, display, sizeof(display)) == 0);
    assert(strcmp(display, "Cube") == 0);
    assert(deneb_pending_job_file_display_value("/home/3D/cube.gcode",
                                                display, sizeof(display)) == 0);
    assert(strcmp(display, "cube.gcode") == 0);
    assert(deneb_pending_job_file_display_value("C:\\spool\\win.gcode",
                                                display, sizeof(display)) == 0);
    assert(strcmp(display, "win.gcode") == 0);
    assert(deneb_pending_job_file_display_value(DENEB_PRINT_NONE_VALUE,
                                                display, sizeof(display)) != 0);
    assert(display[0] == '\0');
    assert(deneb_pending_job_file_display_value("", display, sizeof(display)) != 0);
    assert(display[0] == '\0');

    assert(deneb_pending_job_file_clear(path) == 0);
    assert(deneb_pending_job_file_load(path, &job) != 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("[{\"name\":\"none\",\"path\":\"/home/3D/fallback.gcode\","
          "\"status\":\"pre_print\",\"deneb_tracker\":77}]\n", f);
    fclose(f);
    assert(deneb_pending_job_file_load(path, &job) == 0);
    assert(deneb_pending_job_file_display_name(&job, display, sizeof(display)) == 0);
    assert(strcmp(display, "fallback.gcode") == 0);

    job.tracker = -1;
    assert(!deneb_pending_job_file_is_pending(&job));
    assert(!deneb_pending_job_file_has_path(&job));
    assert(!deneb_pending_job_file_has_conflict(&job));
    assert(deneb_pending_job_file_check_upload(&job, "/tmp/fallback.gcode",
                                               "fallback.gcode",
                                               &upload) == 0);
    assert(upload.status == DENEB_PENDING_JOB_UPLOAD_CLEAR);

    assert(deneb_pending_job_file_clear(path) == 0);
}

static void test_print_history_array_reader(void)
{
    const char *path = "/tmp/deneb-print-history-test.json";
    char buf[2048];
    deneb_print_history_entry_t entry;
    FILE *f;

    remove(path);
    deneb_json_file_read_array_or_empty(path, buf, sizeof(buf));
    assert(strcmp(buf, "[]") == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs(" \n [{\"name\":\"cube.gcode\"}]\n", f);
    fclose(f);
    deneb_json_file_read_array_or_empty(path, buf, sizeof(buf));
    assert(strstr(buf, "\"cube.gcode\"") != NULL);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("{\"not\":\"array\"}", f);
    fclose(f);
    deneb_json_file_read_array_or_empty(path, buf, sizeof(buf));
    assert(strcmp(buf, "[]") == 0);

    f = fopen(path, "wb");
    assert(f != NULL);
    fputs("[{\"name\":\"too-long-for-buffer\"}]", f);
    fclose(f);
    deneb_json_file_read_array_or_empty(path, buf, 8);
    assert(strcmp(buf, "[]") == 0);

    remove(path);
    memset(&entry, 0, sizeof(entry));
    entry.name = "cube\"one.gcode";
    entry.uuid = "uuid\\one";
    entry.source = "Cura";
    entry.state = "completed";
    entry.time_total = 120;
    entry.time_elapsed = 115;
    entry.progress = 99.5f;
    entry.started_at = 1700000000LL;
    entry.finished_at = 1700000120LL;
    assert(deneb_print_history_append_entry(path, &entry) == 0);
    deneb_json_file_read_array_or_empty(path, buf, sizeof(buf));
    assert(strstr(buf, "\"name\":\"cube\\\"one.gcode\"") != NULL);
    assert(strstr(buf, "\"uuid\":\"uuid\\\\one\"") != NULL);
    assert(strstr(buf, "\"state\":\"completed\"") != NULL);
    assert(strstr(buf, "\"time_total\":120") != NULL);
    assert(strstr(buf, "\"time_elapsed\":115") != NULL);
    assert(strstr(buf, "\"progress\":99.5") != NULL);
    assert(strstr(buf, "\"started_at\":\"2023-11-14T22:13:20Z\"") != NULL);
    assert(strstr(buf, "\"finished_at\":\"2023-11-14T22:15:20Z\"") != NULL);

    entry.name = "second.gcode";
    entry.uuid = "uuid-two";
    entry.state = "stopped";
    assert(deneb_print_history_append_entry(path, &entry) == 0);
    deneb_json_file_read_array_or_empty(path, buf, sizeof(buf));
    assert(strstr(buf, "\"second.gcode\"") != NULL);
    assert(strstr(buf, "\"cube\\\"one.gcode\"") != NULL);
    remove(path);
}

static void test_build_volume_validation(void)
{
    deneb_print_job_file_metadata_t meta;
    char err[256];

    deneb_print_job_file_metadata_init(&meta);
    assert(!meta.has_bounds);
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) == 0);

    meta.has_bounds = 1;
    meta.bounds_field_mask = 0x3f;
    meta.min_x = 0; meta.min_y = 0; meta.min_z = 0;
    meta.max_x = 223; meta.max_y = 220; meta.max_z = 205;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) == 0);

    meta.max_x = 224;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "build volume") != NULL);

    /* The next representable value above a limit must remain distinct. */
    meta.max_x = nextafterf(223.0f, INFINITY);
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    const char *got = strstr(err, "X max 223 mm, got ");
    assert(got && strtof(got + strlen("X max 223 mm, got "), NULL) == meta.max_x);
    assert(deneb_print_job_file_check_build_volume(&meta, NULL, 0) != 0);
    char brief[16];
    assert(deneb_print_job_file_check_build_volume(&meta, brief, sizeof(brief)) != 0);
    assert(!strcmp(brief, "X above 223 mm"));
    assert(deneb_print_job_file_check_build_volume(&meta, brief, 11) != 0);
    assert(!strcmp(brief, "X too high"));
    assert(deneb_print_job_file_check_build_volume(&meta, brief, 1) != 0 && !brief[0]);

    meta.max_x = 223;
    meta.max_y = 221;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "Y max 220 mm, got 221 mm"));

    meta.max_y = 220;
    meta.max_z = 206;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "Z max 205 mm, got 206 mm"));

    meta.max_z = 205;
    meta.min_y = -FLT_MAX;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "Y min 0 mm, got -") && strlen(err) < 128);
    meta.min_y = 0;
    meta.min_z = -0.01f;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "Z min 0 mm, got -0.01 mm"));
    meta.min_z = 0;
    meta.min_x = -1;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);

    meta.min_x = 200;
    meta.max_x = 100;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "invalid") != NULL);

    meta.min_x = 0;
    meta.max_x = 223;
    meta.max_y = NAN;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "invalid") != NULL);

    meta.max_y = INFINITY;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "invalid") != NULL);

    meta.max_y = 220;
    assert(deneb_print_job_file_check_build_volume(&meta, NULL, 0) == 0);

    meta.bounds_invalid = 1;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "invalid") != NULL);
    meta.bounds_invalid = 0;

    meta.bounds_field_mask = 0x0f;
    assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
    assert(strstr(err, "incomplete") != NULL);
    meta.bounds_field_mask = 0x3f;

    {
        const char *path = "/tmp/deneb-build-volume-meta-test.gcode";
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fputs(";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
              ";PRINT.MAX.X:223.5\n;PRINT.MAX.Y:220\n;PRINT.MAX.Z:205\n",
              f);
        fclose(f);
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
        assert(meta.has_bounds);
        assert(meta.bounds_field_mask == 0x3f);
        assert(meta.max_x > 223.0f);
        assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
        remove(path);
    }

    {
        const char *path = "/tmp/deneb-build-volume-nan-test.gcode";
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fputs(";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
              ";PRINT.MAX.X:223\n;PRINT.MAX.Y:nan\n;PRINT.MAX.Z:205\n",
              f);
        fclose(f);
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
        assert(meta.has_bounds);
        assert(meta.bounds_field_mask == 0x3f);
        assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
        assert(strstr(err, "invalid") != NULL);
        remove(path);
    }

    {
        const char *path = "/tmp/deneb-build-volume-malformed-test.gcode";
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fputs(";PRINT.MIN.X:0\n;PRINT.MIN.Y:0\n;PRINT.MIN.Z:0\n"
              ";PRINT.MAX.X:223\n;PRINT.MAX.Y:abc\n;PRINT.MAX.Z:205\n",
              f);
        fclose(f);
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
        assert(meta.has_bounds);
        assert(meta.bounds_invalid);
        assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
        assert(strstr(err, "invalid") != NULL);
        remove(path);
    }

    {
        const char *path = "/tmp/deneb-build-volume-partial-test.gcode";
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fputs(";PRINT.MIN.X:0\n;PRINT.MAX.X:200\n;PRINT.MAX.Y:180\n",
              f);
        fclose(f);
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
        assert(meta.has_bounds);
        assert(meta.bounds_field_mask != 0x3f);
        assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) != 0);
        assert(strstr(err, "incomplete") != NULL);
        remove(path);
    }

    /* The names in the header that Cura writes for this printer. The size
     * comes after the material, nozzle and time. */
    static const struct { const char *max; int result; const char *reason; } cura[] = {
        {";PRINT.SIZE.MAX.X:223\n;PRINT.SIZE.MAX.Y:220\n;PRINT.SIZE.MAX.Z:205\n", 0, NULL},
        {";PRINT.SIZE.MAX.X:310\n;PRINT.SIZE.MAX.Y:215\n;PRINT.SIZE.MAX.Z:50.2\n", -1,
         "model exceeds build volume: X max 223 mm, got 310 mm"},
        {";PRINT.SIZE.MAX.X:200\n;PRINT.SIZE.MAX.Y:200\n;PRINT.SIZE.MAX.Z:300\n", -1,
         "model exceeds build volume: Z max 205 mm, got 300 mm"},
        {";PRINT.SIZE.MAX.X:200\n", -1, "model build-volume metadata is incomplete"},
    };
    for (size_t i = 0; i < sizeof(cura) / sizeof(*cura); i++) {
        const char *path = "/tmp/deneb-build-volume-cura-test.gcode";
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fprintf(f, ";START_OF_HEADER\n;FLAVOR:Griffin\n"
                ";EXTRUDER_TRAIN.0.MATERIAL.GUID:506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9\n"
                ";EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.4\n;PRINT.TIME:72\n;PRINT.GROUPS:1\n"
                ";PRINT.SIZE.MIN.X:9.5\n;PRINT.SIZE.MIN.Y:9.5\n;PRINT.SIZE.MIN.Z:0.27\n"
                "%s;END_OF_HEADER\nG0 X10 Y10\n", cura[i].max);
        fclose(f);
        deneb_print_job_file_metadata_init(&meta);
        assert(deneb_print_job_file_metadata_load(path, &meta) == 0);
        assert(meta.has_bounds && meta.min_x == 9.5f);
        assert(deneb_print_job_file_check_build_volume(&meta, err, sizeof(err)) == cura[i].result);
        assert(!cura[i].reason || !strcmp(err, cura[i].reason));
        remove(path);
    }
}
static void test_material_workflow_state_machine(void)
{
    deneb_material_workflow_t wf;

    deneb_material_workflow_init(&wf);
    assert(wf.operation == DENEB_MATERIAL_WORKFLOW_OP_NONE);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_IDLE);
    assert(!deneb_material_workflow_printing_blocked(&wf));

    assert(deneb_material_workflow_prepare(&wf, DENEB_MATERIAL_WORKFLOW_OP_LOAD) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_PREPARED);
    assert(deneb_material_workflow_printing_blocked(&wf));
    assert(wf.target_temp_c == DENEB_MATERIAL_WORKFLOW_DEFAULT_TEMP_C);
    assert(wf.accepted_target_temp_c == 0);

    assert(deneb_material_workflow_set_target(&wf, 205, 0) == 0);
    assert(wf.target_temp_c == 205);
    assert(wf.accepted_target_temp_c == 0);
    assert(!wf.target_sent);
    assert(deneb_material_workflow_status_for_state(&wf, 1, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_SET_TARGET);
    assert(deneb_material_workflow_set_target(&wf, 205, 1) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_BUSY);
    assert(wf.heating);
    assert(wf.target_sent);
    assert(wf.accepted_target_temp_c == 205);
    assert(deneb_material_workflow_status_for_state(&wf, 1, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_HEATING);
    assert(deneb_material_workflow_edit_target(&wf, 0) == 0);
    assert(wf.target_temp_c == 0);
    assert(wf.accepted_target_temp_c == 205);
    assert(wf.target_sent);
    assert(wf.heating);
    assert(deneb_material_workflow_status_for_state(&wf, 1, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_HEATING);
    assert(deneb_material_workflow_edit_target(&wf, 205) == 0);
    assert(wf.target_sent);
    assert(wf.accepted_target_temp_c == 205);
    assert(wf.heating);
    assert(deneb_material_workflow_begin_move(&wf,
               DENEB_MATERIAL_WORKFLOW_OP_UNLOAD) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_FINALIZING);
    assert(wf.moving);
    assert(wf.operation == DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
    assert(deneb_material_workflow_status_for_state(&wf, 1, 1) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_MOVING);
    assert(deneb_material_workflow_complete_move(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_BUSY);
    assert(!wf.moving);
    assert(wf.target_temp_c == 205);
    assert(wf.accepted_target_temp_c == 205);
    assert(deneb_material_workflow_set_target(&wf, 0, 0) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_PREPARED);
    assert(wf.accepted_target_temp_c == 0);
    assert(!wf.target_sent);
    assert(deneb_material_workflow_status_for_state(&wf, 1, 0) ==
           DENEB_MATERIAL_WORKFLOW_STATUS_SET_TARGET);
    assert(deneb_material_workflow_set_target(&wf, 210, 1) == 0);
    assert(deneb_material_workflow_cancel(&wf) == 0);
    assert(deneb_material_workflow_finalize(&wf) == 0);
    assert(deneb_material_workflow_prepare(&wf,
               DENEB_MATERIAL_WORKFLOW_OP_CHANGE) == 0);
    assert(deneb_material_workflow_set_target(&wf, 0, 0) == 0);
    assert(wf.target_temp_c == 0);
    assert(wf.accepted_target_temp_c == 0);
    assert(!wf.target_sent);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_PREPARED);
    assert(deneb_material_workflow_set_target(&wf, 210, 1) == 0);
    assert(deneb_material_workflow_start(&wf) != 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_BUSY);
    assert(wf.heating);

    assert(deneb_material_workflow_advance(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_FINALIZING);
    assert(wf.moving);
    assert(!wf.heating);

    assert(deneb_material_workflow_finalize(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_FINAL);
    assert(!deneb_material_workflow_printing_blocked(&wf));

    deneb_material_workflow_init(&wf);
    assert(deneb_material_workflow_prepare(&wf, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD) == 0);
    assert(deneb_material_workflow_cancel(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_CANCELLED);
    assert(!wf.heating);
    assert(deneb_material_workflow_finalize(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_FINAL);

    deneb_material_workflow_init(&wf);
    assert(deneb_material_workflow_prepare(&wf, DENEB_MATERIAL_WORKFLOW_OP_CHANGE) == 0);
    assert(deneb_material_workflow_start(&wf) == 0);
    assert(deneb_material_workflow_cancel(&wf) == 0);
    assert(wf.state == DENEB_MATERIAL_WORKFLOW_STATE_CANCELLED);
    assert(deneb_material_workflow_finalize(&wf) == 0);

    deneb_material_workflow_init(&wf);
    assert(deneb_material_workflow_start(&wf) != 0);
    assert(deneb_material_workflow_advance(&wf) != 0);
    assert(deneb_material_workflow_cancel(&wf) != 0);
    assert(deneb_material_workflow_finalize(&wf) != 0);

    assert(deneb_material_workflow_prepare(&wf, DENEB_MATERIAL_WORKFLOW_OP_NONE) != 0);
    assert(deneb_material_workflow_prepare(NULL, DENEB_MATERIAL_WORKFLOW_OP_LOAD) != 0);

    assert(strcmp(deneb_material_workflow_op_name(DENEB_MATERIAL_WORKFLOW_OP_LOAD),
                  "load") == 0);
    assert(strcmp(deneb_material_workflow_op_name(DENEB_MATERIAL_WORKFLOW_OP_UNLOAD),
                  "unload") == 0);
    assert(strcmp(deneb_material_workflow_op_name(DENEB_MATERIAL_WORKFLOW_OP_CHANGE),
                  "change") == 0);
    assert(strcmp(deneb_material_workflow_op_name(DENEB_MATERIAL_WORKFLOW_OP_NONE),
                  "none") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_IDLE),
                  "idle") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_PREPARED),
                  "prepared") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_BUSY),
                  "busy") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_FINALIZING),
                  "finalizing") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_CANCELLED),
                  "cancelled") == 0);
    assert(strcmp(deneb_material_workflow_state_name(DENEB_MATERIAL_WORKFLOW_STATE_FINAL),
                  "final") == 0);
}

static void test_buildplate_level_workflow(void)
{
    deneb_buildplate_level_workflow_t wf;
    deneb_buildplate_level_step_t next;

    deneb_buildplate_level_workflow_init(&wf);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_NONE);

    assert(deneb_buildplate_level_workflow_prepare(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_PREPARED);
    assert(wf.step_count == 0);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) == 0);
    assert(next == DENEB_BUILDPLATE_LEVEL_STEP_1);
    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_2) != 0);

    assert(deneb_buildplate_level_workflow_start(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING);
    assert(wf.current_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
    assert(wf.moving);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) != 0);
    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_2) != 0);

    assert(deneb_buildplate_level_workflow_complete_move(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET);
    assert(!wf.moving);
    assert(wf.step_count == 1);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) == 0);
    assert(next == DENEB_BUILDPLATE_LEVEL_STEP_2);
    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_FINISH) != 0);

    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_2) == 0);
    assert(wf.current_step == DENEB_BUILDPLATE_LEVEL_STEP_2);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING);
    assert(deneb_buildplate_level_workflow_complete_move(&wf) == 0);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) == 0);
    assert(next == DENEB_BUILDPLATE_LEVEL_STEP_3);

    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_3) == 0);
    assert(deneb_buildplate_level_workflow_complete_move(&wf) == 0);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) == 0);
    assert(next == DENEB_BUILDPLATE_LEVEL_STEP_4);

    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_4) == 0);
    assert(deneb_buildplate_level_workflow_complete_move(&wf) == 0);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) == 0);
    assert(next == DENEB_BUILDPLATE_LEVEL_STEP_FINISH);

    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_FINISH) == 0);
    assert(wf.current_step == DENEB_BUILDPLATE_LEVEL_STEP_FINISH);
    assert(deneb_buildplate_level_workflow_complete_move(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_FINAL);
    assert(!wf.moving);
    assert(wf.step_count == 5);
    assert(deneb_buildplate_level_workflow_next_step(&wf, &next) != 0);
    assert(deneb_buildplate_level_workflow_advance(&wf,
               DENEB_BUILDPLATE_LEVEL_STEP_FINISH) != 0);

    deneb_buildplate_level_workflow_init(&wf);
    assert(deneb_buildplate_level_workflow_prepare(&wf) == 0);
    assert(deneb_buildplate_level_workflow_start(&wf) == 0);
    assert(deneb_buildplate_level_workflow_cancel(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED);
    assert(!wf.moving);

    assert(deneb_buildplate_level_workflow_prepare(&wf) == 0);
    assert(wf.state == DENEB_BUILDPLATE_LEVEL_STATE_PREPARED);
    assert(wf.current_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
    assert(wf.step_count == 0);

    assert(deneb_buildplate_level_workflow_start(NULL) != 0);
    assert(deneb_buildplate_level_workflow_cancel(NULL) != 0);
    assert(deneb_buildplate_level_workflow_complete_move(NULL) != 0);
    assert(deneb_buildplate_level_workflow_next_step(NULL, &next) != 0);
    assert(deneb_buildplate_level_workflow_next_step(&wf, NULL) != 0);

    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_NONE), "none") == 0);
    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_PREPARED), "prepared") == 0);
    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_MOVING), "moving") == 0);
    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_AT_TARGET), "at_target") == 0);
    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_FINAL), "final") == 0);
    assert(strcmp(deneb_buildplate_level_state_name(
               DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED), "cancelled") == 0);
}

static void test_fault_auto_abort_policy(void)
{
    const deneb_error_code_t errors[] = {DENEB_ERROR_THERMAL, DENEB_ERROR_ENDSTOP,
        DENEB_ERROR_MARLIN_FAULT, DENEB_ERROR_STORAGE, DENEB_ERROR_SERIAL,
        DENEB_ERROR_COMMAND};
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        deneb_print_service_t svc;
        char reply[128];
        deneb_print_service_init(&svc);
        svc.job_active = 1;
        svc.pause_position_probe_pending = 1;
        svc.finish_cleanup_pending = 1;
        svc.gcode_queue_active = 1;
        svc.status.manual_state = DENEB_MANUAL_RUNNING;
        svc.status.state = DENEB_PRINT_STATE_ERROR;
        svc.status.fault = true;
        svc.status.error = deneb_error_make(errors[i], "latched fault");
        assert(deneb_print_service_poll_motion(&svc) < 0);
        assert(!svc.job_active && !svc.gcode_queue_active);
        assert(!svc.pause_position_probe_pending && !svc.finish_cleanup_pending);
        assert(!svc.abort_cleanup_pending);
        assert(svc.status.state == DENEB_PRINT_STATE_ERROR && svc.status.fault);
        assert(svc.status.manual_state == DENEB_MANUAL_ERROR);
        assert(svc.status.error.code == errors[i]);
        assert(deneb_print_service_poll_job(&svc) < 0);
        assert(deneb_flow_inflight(&svc.flow) == 0);
        assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
        assert(svc.status.fault);
    }
}

static uint64_t manual_id_from_new_process(const char *path)
{
    int output[2];
    assert(pipe(output) == 0);
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDOUT_FILENO) < 0)
            _exit(126);
        close(output[1]);
        execl("/proc/self/exe", "deneb-printsvc-tests", "--manual-operation-id",
              path, (char *)NULL);
        _exit(127);
    }
    close(output[1]);
    FILE *result = fdopen(output[0], "r");
    assert(result);
    uint64_t id = 0;
    assert(fscanf(result, "%" SCNu64, &id) == 1 && id > 0);
    fclose(result);
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    return id;
}

static void drain_manual_abort(deneb_print_service_t *svc)
{
    for (int guard = 0; svc->abort_cleanup_pending && guard < 20; ++guard) {
        assert(deneb_job_control_poll_abort_cleanup(svc) >= 0);
        uint8_t resend = 0;
        while (deneb_flow_inflight(&svc->flow))
            assert(deneb_flow_handle_response(&svc->flow, "ok", &resend) == 1);
    }
    assert(!svc->abort_cleanup_pending);
}

static void test_manual_operation_boundaries(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256], path[256];
    snprintf(path, sizeof(path), "%s/manual-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    int fd = mkstemp(path);
    assert(fd >= 0);
    const char *macro = "G90\nG1 X10\nM400\n";
    assert(write(fd, macro, strlen(macro)) == (ssize_t)strlen(macro));
    close(fd);
    deneb_print_service_init(&svc);
    int wire[2];
    assert(pipe(wire) == 0);
    svc.serial.fd = wire[1];
    svc.serial_ready = 1;
    assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) == 0);
    uint64_t first_id = svc.status.manual_id;
    assert(first_id > 0 && svc.status.manual_state == DENEB_MANUAL_RUNNING);
    assert(deneb_flow_inflight(&svc.flow) == 0);
    assert(deneb_command_parse("GCODE<[\"G1 X20\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) < 0);
    /* Make a small distinguishable time adjustment without a real wait. */
    svc.manual_deadline_ms -= 5000;
    long long deadline = svc.manual_deadline_ms;
    for (int guard = 0; svc.gcode_queue_active && guard < 20; ++guard) {
        assert(deneb_gcode_control_poll(&svc) >= 0);
        assert(svc.manual_deadline_ms == deadline);
        if (deneb_flow_inflight(&svc.flow)) {
            assert(svc.status.manual_state == DENEB_MANUAL_RUNNING);
            assert(deneb_gcode_control_poll(&svc) == 0);
            uint8_t resend = 0;
            while (deneb_flow_inflight(&svc.flow))
                assert(deneb_flow_handle_response(&svc.flow, "ok", &resend) == 1);
            svc.flow.moves_made = svc.move_check.waiting; /* so its report says */
        }
    }
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    assert(deneb_command_parse("GCODE<[\"M104 S180\"]", &cmd) == 0);
    assert(deneb_gcode_control_run(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(svc.status.manual_id == first_id && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    drain_manual_abort(&svc);
    assert(svc.status.manual_id == first_id && svc.status.manual_state == DENEB_MANUAL_COMPLETE);
    assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) == 0);
    assert(svc.status.manual_id != first_id);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
    assert(deneb_job_control_poll_abort_cleanup(&svc) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
    drain_manual_abort(&svc);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);
    for (size_t i = 0; i < svc.abort_cleanup_policy.count; ++i)
        assert(strncmp(svc.abort_cleanup_policy.commands[i], "G28", 3) != 0);
    assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) == 0);
    svc.manual_deadline_ms = 1;
    assert(deneb_gcode_control_poll(&svc) < 0);
    assert(svc.status.fault && svc.status.manual_state == DENEB_MANUAL_ERROR);
    assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) < 0);
    close(wire[0]);
    deneb_print_service_close(&svc);

    /* A transport loss after cleanup acceptance must fail even while a
     * barrier is still in flight. */
    deneb_print_service_init(&svc);
    assert(pipe(wire) == 0);
    svc.serial.fd = wire[1];
    svc.serial_ready = 1;
    assert(deneb_gcode_control_run_file(&svc, path, reply, sizeof(reply)) == 0);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    assert(deneb_job_control_poll_abort_cleanup(&svc) == 0);
    assert(deneb_flow_inflight(&svc.flow) > 0);
    close(wire[0]);
    close(wire[1]);
    svc.serial_ready = 0;
    assert(deneb_job_control_poll_abort_cleanup(&svc) < 0);
    assert(!svc.abort_cleanup_pending && svc.status.manual_state == DENEB_MANUAL_ERROR);

    uint64_t first_process_id = manual_id_from_new_process(path);
    assert(manual_id_from_new_process(path) != first_process_id);
    unlink(path);
}

static void test_manual_controller_failure(void)
{
    for (int cancelling = 0; cancelling <= 1; ++cancelling) {
        deneb_print_service_t svc;
        deneb_print_service_init(&svc);
        int wire[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire) == 0);
        svc.serial.fd = wire[0];
        svc.serial_ready = 1;
        char reply[256];
        assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"G1 X10\"]",
                                               reply, sizeof(reply)) == 0);
        if (cancelling) {
            assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
            assert(deneb_print_service_poll_motion(&svc) == 0);
            svc.manual_deadline_ms = 1;
        } else {
            assert(deneb_print_service_poll_job(&svc) == 0);
            char refusal[128];
            int n = format_refusal(1, 7, refusal, sizeof(refusal));
            assert(write(wire[1], refusal, (size_t)n) == n);
        }
        assert(deneb_flow_inflight(&svc.flow) > 0 && svc.flow.ack_count == 0);
        deneb_print_service_poll_motion(&svc);
        assert(svc.status.manual_state == DENEB_MANUAL_ERROR);
        assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
        assert(!svc.gcode_queue_active && !svc.abort_cleanup_pending);
        assert(svc.flow.ack_count == 0);
        close(wire[1]);
        deneb_print_service_close(&svc);
    }
}

static void test_manual_cancel_never_replays_motion(void)
{
    /* The controller asks for a resend of motion it never accepted after the
     * cancel was admitted. Replaying it would move after Cancel. */
    deneb_print_service_t svc;
    char reply[256], cancel[80], moved[DENEB_PRINTSVC_MAX_GCODE_LINE];
    char wire[1024], resend[32];
    uint8_t moved_sequence = 0;
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets) == 0);
    deneb_print_service_init(&svc);
    svc.manual_position = (deneb_manual_position_t){.known = {true, true, true}, .ready = true};
    svc.serial.fd = sockets[0];
    svc.serial_ready = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"G1 X10\"]",
                                           reply, sizeof(reply)) == 0);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(deneb_flow_inflight(&svc.flow) > 0 && svc.flow.ack_count == 0);
    moved[0] = '\0';
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; ++i) {
        if (svc.flow.slots[i].occupied && svc.flow.slots[i].send_order == 0) {
            snprintf(moved, sizeof(moved), "%s", svc.flow.slots[i].command);
            moved_sequence = svc.flow.slots[i].sequence;
        }
    }
    assert(strncmp(moved, "G1 ", 3) == 0);
    snprintf(cancel, sizeof(cancel), "CANCEL_MANUAL<{\"operation\":\"%" PRIu64 "\"}",
             svc.status.manual_id);
    assert(deneb_printsvc_ipc_handle_frame(&svc, cancel, reply, sizeof(reply)) == 0);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLING);
    while (read(sockets[1], wire, sizeof(wire)) > 0) {
    }

    snprintf(resend, sizeof(resend), "Resend: %u\n", (unsigned)moved_sequence);
    assert(write(sockets[1], resend, strlen(resend)) == (ssize_t)strlen(resend));
    test_monotonic_ms = 1000;
    assert(deneb_print_service_poll_motion(&svc) > 0);
    assert(read(sockets[1], wire, sizeof(wire)) < 0);
    test_monotonic_ms += 30;
    assert(deneb_print_service_poll_motion(&svc) < 0);
    test_monotonic_ms = -1;
    assert(svc.status.manual_state == DENEB_MANUAL_ERROR);
    assert(svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(!svc.gcode_queue_active && !svc.abort_cleanup_pending);
    ssize_t n = read(sockets[1], wire, sizeof(wire));
    assert(n > 0); /* best-effort heater shutdown only */
    size_t moved_len = strlen(moved);
    for (ssize_t i = 0; i + (ssize_t)moved_len <= n; ++i)
        assert(memcmp(wire + i, moved, moved_len) != 0);
    close(sockets[1]);
    deneb_print_service_close(&svc);
}

static void test_scoped_manual_cancel(void)
{
    deneb_print_service_t svc;
    char reply[256], cancel[80];
    deneb_print_service_init(&svc);
    int wire[2];
    assert(pipe(wire) == 0);
    svc.serial.fd = wire[1];
    svc.serial_ready = 1;

    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"G1 X10\"]",
                                           reply, sizeof(reply)) == 0);
    snprintf(cancel, sizeof(cancel), "CANCEL_MANUAL<{\"operation\":\"%" PRIu64 "\"}",
             svc.status.manual_id);
    assert(deneb_printsvc_ipc_handle_frame(&svc, "CANCEL_MANUAL<{}",
                                           reply, sizeof(reply)) < 0);
    assert(svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_RUNNING);
    assert(deneb_printsvc_ipc_handle_frame(&svc, cancel, reply, sizeof(reply)) == 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, cancel, reply, sizeof(reply)) == 0);
    drain_manual_abort(&svc);
    assert(svc.status.manual_state == DENEB_MANUAL_CANCELLED);

    assert(deneb_printsvc_ipc_handle_frame(&svc, "GCODE<[\"G1 X20\"]",
                                           reply, sizeof(reply)) == 0);
    assert(deneb_printsvc_ipc_handle_frame(&svc, cancel, reply, sizeof(reply)) < 0);
    assert(svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_RUNNING);
    assert(deneb_job_control_abort(&svc, reply, sizeof(reply)) == 0);
    drain_manual_abort(&svc);
    snprintf(cancel, sizeof(cancel), "CANCEL_MANUAL<{\"operation\":\"%" PRIu64 "\"}",
             svc.status.manual_id);
    svc.job_active = 1;
    assert(deneb_printsvc_ipc_handle_frame(&svc, cancel, reply, sizeof(reply)) < 0);
    assert(svc.job_active && !svc.abort_cleanup_pending);

    close(wire[0]);
    deneb_print_service_close(&svc);
}

static void test_oversized_manual_payload(void)
{
    deneb_print_service_t svc;
    deneb_print_service_init(&svc);
    char reply[256], frame[1024];
    /* This fits the REP buffer but the old parser truncated it at 511
     * payload bytes and admitted its first command. */
    snprintf(frame, sizeof(frame), "GCODE<[\"G1 X10\"%520s,\"G1 X20\"]", "");
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
    snprintf(frame, sizeof(frame), "GCODE<[\"G1 X10%256s\"]", "");
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
    strcpy(frame, "GCODE<[\"G1 X10\"");
    for (int i = 0; i < DENEB_PRINTSVC_MAX_COMMANDS; ++i)
        strcat(frame, ",\"G1 X10\"");
    strcat(frame, "]");
    assert(deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply)) < 0);
    assert(!svc.gcode_queue_active && svc.status.manual_state == DENEB_MANUAL_NONE);
}

static void test_operation_observation(void)
{
    assert(deneb_manual_id_parse("18446744073709551615") == UINT64_MAX);
    assert(deneb_manual_id_parse("18446744073709551616") == 0);
    assert(deneb_manual_id_parse("-1") == 0);
    assert(deneb_manual_id_parse("1x") == 0);
    deneb_status_payload_t payload;
    assert(deneb_status_payload_parse("{\"manualId\":\"18446744073709551615\"}", &payload) == 0);
    assert(payload.manual_id == UINT64_MAX);
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    state.connected = true;
    state.manual_id = 4;
    state.manual_state = DENEB_MANUAL_RUNNING;
    assert(deneb_status_state_manual_result(&state, 4, 0) == DENEB_MANUAL_RUNNING);
    assert(deneb_status_state_manual_result(&state, 4, DENEB_MANUAL_TIMEOUT_MS + 10000) ==
           DENEB_MANUAL_ERROR);
    state.manual_state = DENEB_MANUAL_COMPLETE;
    assert(deneb_status_state_manual_result(&state, 4, 100) == DENEB_MANUAL_COMPLETE);
    assert(deneb_status_state_manual_result(&state, 4, DENEB_MANUAL_TIMEOUT_MS + 10000) ==
           DENEB_MANUAL_COMPLETE);
    state.manual_id = 5;
    assert(deneb_status_state_manual_result(&state, 4, 5000) == DENEB_MANUAL_ERROR);
    state.manual_id = 0;
    assert(deneb_status_state_manual_result(&state, 4, 5000) == DENEB_MANUAL_ERROR);
    state.manual_id = 4;
    state.has_error = true;
    assert(deneb_status_state_manual_result(&state, 4, 100) == DENEB_MANUAL_ERROR);
    state.has_error = false;
    state.last_update_ms = UINT32_MAX - 1000;
    assert(!deneb_status_state_expire(&state, 1000));
    assert(deneb_status_state_expire(&state, 5000));
    assert(!state.connected);
    /* Lost observation keeps the operation pending within its own bound. */
    assert(deneb_status_state_manual_result(&state, 4, 100) == DENEB_MANUAL_RUNNING);
    state.manual_id = 5;
    assert(deneb_status_state_manual_result(&state, 4, 5000) == DENEB_MANUAL_RUNNING);
    assert(deneb_status_state_manual_result(&state, 4, DENEB_MANUAL_TIMEOUT_MS + 10000) ==
           DENEB_MANUAL_ERROR);
}

static void test_fault_never_replays_motion(void)
{
    deneb_print_service_t svc;
    deneb_command_t job = {0};
    char reply[128];
    char path[] = "/tmp/deneb-fault-stream-XXXXXX";
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    assert(fcntl(sockets[0], F_SETFL, O_NONBLOCK) == 0);
    assert(fcntl(sockets[1], F_SETFL, O_NONBLOCK) == 0);
    deneb_print_service_init(&svc);
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(close(fd) == 0);
    assert(deneb_gcode_stream_open(&svc.job_stream, path) == 0);
    int stream_fd = svc.job_stream.fd;
    unsigned int before_fault = gcode_stream_close_calls;
    svc.job_active = 1;
    svc.serial_ready = 1;
    svc.serial.fd = sockets[0];
    svc.status.head_t_set = 180;
    assert(deneb_motion_sender_send_gcode(&svc.flow, &svc.serial, 1, "G1 X9") == 0);
    const char *input = "Error:Thermal runaway\nResend: 0\n";
    assert(write(sockets[1], input, strlen(input)) == (ssize_t)strlen(input));
    assert(deneb_print_service_poll_motion(&svc) < 0);
    assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(!svc.job_active && svc.job_stream.fd == -1);
    assert(fcntl(stream_fd, F_GETFD) == -1 && errno == EBADF);
    assert(gcode_stream_close_calls == before_fault + 1);
    snprintf(job.file, sizeof(job.file), "%s", path);
    assert(deneb_job_control_accept(&svc, &job, reply, sizeof(reply)) < 0);
    assert(strstr(reply, "controller recovery required"));
    assert(svc.job_stream.fd == -1);
    assert(unlink(path) == 0);
    assert(svc.status.head_t_set == 180); /* submission is not cooling evidence */
    /* The shutdown takes the number that the controller waits for. */
    assert(deneb_flow_inflight(&svc.flow) == 3);
    assert(expect_controller_command(sockets[1], "G1 X9") == 0);
    assert(expect_controller_command(sockets[1], "M401") == 0);
    assert(expect_controller_command(sockets[1], "M104 S0") == 1);
    assert(expect_controller_command(sockets[1], "M140 S0") == 2);
    expect_controller_quiet(sockets[1]);
    static const char temperatures[] = "T:175.0 /180.0 B:55.0 /60.0\n";
    assert(write(sockets[1], temperatures, sizeof(temperatures) - 1) ==
           (ssize_t)(sizeof(temperatures) - 1));
    unsigned int after_fault = gcode_stream_close_calls;
    for (int tick = 0; tick < 10; ++tick) {
        assert(deneb_print_service_poll_motion(&svc) < 0);
        assert(deneb_print_service_poll_job(&svc) < 0);
    }
    unsigned int repeated_closes = gcode_stream_close_calls - after_fault;
    if (repeated_closes)
        fprintf(stderr, "latched fault stream cleanup: %u calls, %zu bytes cleared\n",
                repeated_closes, repeated_closes * sizeof(svc.job_stream));
    assert(repeated_closes == 0);
    assert(svc.status.fault && svc.status.state == DENEB_PRINT_STATE_ERROR);
    assert(svc.status.head_t_cur == 175.0f && svc.status.head_t_set == 180.0f);
    assert(svc.flow.sent_count == 4);
    close(sockets[1]);
    deneb_print_service_close(&svc);
}

static void test_live_heater_adjustment_keeps_heat_wait_owner(void)
{
    deneb_print_service_t svc;
    deneb_command_t cmd;
    char reply[256];
    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PREPARING;
    svc.status.bed_t_set = 60;
    svc.status.head_t_set = 200;
    deneb_heater_wait_start_bed(&svc.heater_wait, 60, 1);
    unsigned int sent = svc.flow.sent_count;

    /* The heat gate keeps testing its own target, so the controller must
     * not be given a different one for that heater. */
    assert(deneb_command_parse("GCODE<[\"M140 S40\"]", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(svc.flow.sent_count == sent && svc.status.bed_t_set == 60.0f);
    assert(svc.heater_wait.active && svc.heater_wait.bed_target == 60.0f);

    /* A heater the wait does not hold remains adjustable. */
    assert(deneb_command_parse("GCODE<[\"M104 S190\"]", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.flow.sent_count == sent + 1 && svc.status.head_t_set == 190.0f);

    /* Resume restores a paused wait, so it still owns its heater. */
    svc.heater_wait.active = 0;
    deneb_heater_wait_start_bed(&svc.paused_heater_wait, 60, 1);
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    assert(deneb_command_parse("GCODE<[\"M140 S0\"]", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) < 0);
    assert(svc.flow.sent_count == sent + 1 && svc.status.bed_t_set == 60.0f);

    /* Once printing again, the saved copy no longer owns anything. */
    svc.status.state = DENEB_PRINT_STATE_PRINTING;
    assert(deneb_command_parse("GCODE<[\"M140 S55\"]", &cmd) == 0);
    assert(deneb_print_service_handle_command(&svc, &cmd, reply, sizeof(reply)) == 0);
    assert(svc.flow.sent_count == sent + 2 && svc.status.bed_t_set == 55.0f);
}

static void test_pause_preparation_and_timeout(void)
{
    deneb_print_service_t svc;
    char reply[256];
    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.job_prepare_stage = 1;
    svc.status.state = DENEB_PRINT_STATE_PREPARING;
    svc.status.bed_t_set = 50;
    svc.status.head_t_set = 180;
    deneb_heater_wait_start(&svc.heater_wait, 50, 180, 1);
    assert(deneb_pause_resume_control_pause(&svc, reply, sizeof(reply)) == 0);
    assert(!svc.heater_wait.active && svc.paused_heater_wait.wait_bed);
    svc.pause_probe_deadline_ms = 1;
    assert(deneb_pause_resume_control_poll(&svc) < 0);
    assert(svc.status.fault && !svc.pause_position_probe_pending);

    deneb_print_service_init(&svc);
    svc.job_active = 1;
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    svc.job_prepare_stage = 3; /* HEAT: resume must preserve the cold-bed gate. */
    svc.paused_position_valid = 1;
    svc.status.position_report_count = 1;
    svc.paused_nozzle_setpoint = 180;
    svc.status.head_t_cur = 180;
    svc.status.bed_t_cur = 20;
    deneb_heater_wait_start(&svc.paused_heater_wait, 50, 180, 1);
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) == 0);
    confirm_resume(&svc, "M104 S180", "T0:180/180 B20/50@0\n", "T0:180/180 B50/50@0\n");
    assert(svc.status.state == DENEB_PRINT_STATE_PREPARING);
    assert(deneb_print_service_poll_job(&svc) == 0);
    assert(svc.job_prepare_stage == 4); /* STARTUP only after both targets. */

    /* An in-file M190 wait has the same obligation after preparation ended. */
    svc.job_prepare_stage = 0;
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    svc.paused_position_valid = 1;
    svc.status.bed_t_cur = 20;
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) == 0);
    confirm_resume(&svc, "M104 S180", "T0:180/180 B20/50@0\n", "T0:180/180 B50/50@0\n");
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING);

    /* Heaters that hold the highest targets also read a little above them. */
    svc.status.state = DENEB_PRINT_STATE_PAUSED;
    svc.paused_position_valid = 1;
    svc.paused_nozzle_setpoint = DENEB_GCODE_MAX_NOZZLE_TEMP_C;
    svc.status.bed_t_cur = 20;
    deneb_heater_wait_start(&svc.paused_heater_wait, DENEB_GCODE_MAX_BED_TEMP_C,
                            DENEB_GCODE_MAX_NOZZLE_TEMP_C, 1);
    assert(deneb_pause_resume_control_resume(&svc, reply, sizeof(reply)) == 0);
    confirm_resume(&svc, "M104 S260", "T0:260.8/260 B20/110@0\n",
                   "T0:264.5/260 B111.2/110@0\n");
    assert(svc.status.state == DENEB_PRINT_STATE_PRINTING && !svc.status.fault);
}

static void test_background_action_ownership(void)
{
    char dir[256], lock[sizeof(dir) + 16], log[sizeof(dir) + 16];
    const char *tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    int length = snprintf(dir, sizeof(dir), "%s/deneb-action-XXXXXX", tmp);
    assert(length >= 0 && (size_t)length < sizeof(dir) && mkdtemp(dir));
    snprintf(lock, sizeof(lock), "%s/action.lock", dir);
    snprintf(log, sizeof(log), "%s/action.log", dir);
    pid_t pid = 0, other = 0;
    assert(deneb_background_action_start(lock, "sleep 0.1; exit 0", log, &pid) == 0);
    assert(deneb_background_action_running(lock));
    assert(deneb_background_action_start(lock, "exit 0", log, &other) < 0);
    int rc = 0;
    for (int i = 0; i < 2000 && rc == 0; ++i) {
        rc = deneb_background_action_poll(&pid);
        if (rc == 0) usleep(1000);
    }
    assert(rc == 1 && !deneb_background_action_running(lock));
    assert(unlink(log) == 0);
    char retained[sizeof(dir) + 16];
    snprintf(retained, sizeof(retained), "%s/retained.log", dir);
    int saved = open(retained, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(saved >= 0 && write(saved, "keep", 4) == 4);
    assert(symlink("retained.log", log) == 0);
    assert(deneb_background_action_start(lock, "exit 0", log, &pid) < 0);
    struct stat st;
    char contents[4];
    assert(fstat(saved, &st) == 0 && st.st_size == 4);
    assert(pread(saved, contents, sizeof(contents), 0) == sizeof(contents));
    assert(memcmp(contents, "keep", sizeof(contents)) == 0);
    assert(close(saved) == 0);
    assert(unlink(log) == 0 && unlink(retained) == 0);
    assert(deneb_background_action_start(lock, "exit 7", log, &pid) == 0);
    rc = 0;
    for (int i = 0; i < 2000 && rc == 0; ++i) {
        rc = deneb_background_action_poll(&pid);
        if (rc == 0) usleep(1000);
    }
    assert(rc == -1);
    unlink(lock);
    unlink(log);
    assert(rmdir(dir) == 0);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--sample-mixed") == 0) {
        test_repeated_jobs_release_terminal_state(1, 1);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--sample-cleanup") == 0) {
        test_repeated_jobs_release_terminal_state(1, 0);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "--manual-operation-id") == 0) {
        deneb_print_service_t svc;
        char reply[256];
        deneb_print_service_init(&svc);
        if (deneb_gcode_control_run_file(&svc, argv[2], reply, sizeof(reply)) != 0)
            return 1;
        printf("%" PRIu64 "\n", svc.status.manual_id);
        return 0;
    }
    test_manual_operation_boundaries();
    test_manual_controller_failure();
    test_manual_cancel_never_replays_motion();
    test_scoped_manual_cancel();
    test_oversized_manual_payload();
    test_operation_observation();
    test_fault_never_replays_motion();
    test_pause_preparation_and_timeout();
    test_live_heater_adjustment_keeps_heat_wait_owner();
    test_background_action_ownership();
    test_command_parse();
    test_command_format_round_trip();
    test_command_reply_helpers();
    test_command_dispatch_policy();
    test_standalone_heat();
    test_frame_light_status();
    test_line_reading();
    test_gcode_control_policy();
    test_pause_resume_control_policy();
    test_command_audit_policy();
    test_error_mapping();
    test_print_control_contract();
    test_pause_resume_policy();
    test_job_lifecycle_policy();
    test_job_name();
    test_job_control_policy();
    test_job_streamer_policy();
    test_gcode_stream_rewrite_policy();
    test_runtime_diagnostics_policy();
    test_motion_sender_policy();
    test_native_reply_acceptance();
    test_motion_observer_policy();
    test_serial_transport_buffers_partial_lines();
    test_serial_transport_preserves_replies_after_long_line();
    test_serial_transport_retries_nonblocking_writes();
    test_motion_runtime_policy();
    test_macro_runner_policy();
    test_macro_control_policy();
    test_print_state_rules();
    test_print_job_summary();
    test_printer_status_response();
    test_json_field_helpers();
    test_status_payload_filename_resolution();
    test_media_filename();
    test_status_payload_pending_file_opens();
    test_gcode_command_helpers();
    test_frame_light_helpers();
    test_parse_int_helpers();
    test_diagnostics_export_helpers();
    test_diagnostics_export_redaction_and_bound();
    test_diagnostics_log_extract();
    test_manual_motion_helpers();
    test_buildplate_level_helpers();
    test_material_workflow_helpers();
    test_json_string_helpers();
    test_status_payload_helpers();
    test_status_state_helpers();
    test_print_profile_helpers();
    test_printer_identity_helpers();
    test_print_backend_route_contract();
    test_pending_job_metadata();
    test_pending_job_metadata_write_file();
    test_pending_job_dispatch_helpers();
    test_pending_job_upload_default_check();
    test_nondefault_nozzle_registration();
    test_unconfirmed_material_registration();
    test_pending_job_registration_policy();
    test_print_job_file_metadata();
    test_slicer_estimate();
    test_material_catalog_helpers();
    test_material_catalog_scan_boundaries();
    test_first_temperature_reports();
    test_status_frame();
    test_status_frame_job_run_limit();
    test_crc_and_packet();
    test_macro_safety();
    test_system_language_helpers();
    test_diagnostics_log_side_by_side_fields();
    test_diagnostics_log_throttles_hot_path_counters();
    test_diagnostics_log_truncates_oversized_file();
    test_abort_clears_status();
    test_latched_abort_uses_service_cleanup();
    test_job_accepts_without_blocking();
    test_service_context_policy();
    test_service_command_policy();
    test_ipc_frame_policy();
    test_job_poll_streams_after_preheat();
    test_job_completion_waits_for_finish_cleanup();
    test_repeated_jobs_release_terminal_state(0, 0);
    test_repeated_jobs_release_terminal_state(0, 1);
    test_standalone_heat_stop_and_fault();
    test_manual_material_stop();
    test_shutdown_once_per_fault();
    test_faulted_temperatures_stay_live();
    test_fault_after_silence_hides_old_readings();
    test_unconfirmed_shutdown_stays_quiet();
    test_shutdown_needs_a_report();
    test_startup_fault_reports_temperatures();
    test_stationary_pause_wire_protocol();
    test_resume_requires_fresh_heat_confirmation();
    test_rejected_pause_position();
    test_resume_latches_position_change();
    test_pause_after_nozzle_off();
    test_cancelled_print_never_replays();
    test_pause_rejects_periodic_position_report();
    test_pause_drains_before_capturing_position();
    test_abort_during_unacknowledged_pause_drain();
    test_pause_handshake_yields_to_abort_and_fault();
    test_pause_gates_active_job_streaming();
    test_pause_during_preheat_resumes_to_preparing();
    test_pause_waits_for_nozzle_target();
    test_pause_works_in_a_later_plate_wait();
    test_status_parser();
    test_home_distance_parser();
    test_flow_control();
    test_service_poll_motion_stub();
    test_service_startup_status_probe();
    test_service_firmware_probe_retries_until_bounded();
    test_controller_identity_states();
    test_service_late_m115_updates_identity();
    test_service_idle_status_probe_ignores_rpc_wakes();
    test_service_active_and_heating_status_probes();
    test_service_status_probe_waits_for_busy_flow();
    test_service_slow_status_probes_allow_job_progress();
    test_service_slow_status_probes_allow_cold_job_homing_drain();
    test_service_desync_ends_active_job();
    test_heater_wait();
    test_sha256();
    test_motion_policy();
    test_motion_firmware_cache();
    test_pending_job_structure();
    test_pending_job_file_contract();
    test_print_history_array_reader();
    test_build_volume_validation();
    test_material_workflow_state_machine();
    test_buildplate_level_workflow();
    test_fault_auto_abort_policy();
    puts("deneb-printsvc tests passed");
    return 0;
}
