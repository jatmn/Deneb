/* SPDX-License-Identifier: MPL-2.0 */
/* Host only. No controller, firmware image or serial port is used. */
#include "../../common/tests/fixture_host.h"
#include "crc.h"
#include "flow_control.h"
#include "gcode_command.h"
#include "gcode_rewrite.h"
#include "marlin_packet.h"
#include "motion_observer.h"
#include "status_parser.h"

#include <ctype.h>

static const char *fixture;
static unsigned row;

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%u: %s failed at test line %d\n", fixture, row, #expr, __LINE__); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

FIXTURE_SEQUENCE(void read_table(const char *name, const char *header, unsigned rows,
                       void (*check)(char **)), name && header && rows && rows < UINT_MAX && check,
    char line[512],
    fixture = name;
    row = 1;
    FILE *f = fopen(name, "r");
    CHECK(f && fgets(line, sizeof(line), f) && !strcmp(line, header));
    while (fgets(line, sizeof(line), f)) {
        char *field[4];
        COUNT_EVENT(row, CHECK(row <= rows + 1));
        char *p = line;
        for (size_t i = 0; i < 4; i++) {
            field[i] = p;
            p = strpbrk(p, "\t\r\n");
            CHECK(p && p != field[i] && *p == (i == 3 ? '\n' : '\t'));
            *p++ = '\0';
        }
        check(field);
    }
    CHECK(!ferror(f) && row == rows + 1);
    CHECK(fclose(f) == 0))

/* A response only advances its own flow. Keep the packet and result
 * with the next observation, including the old capacity after a duplicate. */
#define CHECK_REPLY(link, packet, sequence, comparison, effect) do { \
    CHECK(deneb_flow_handle_response((link), (packet), (sequence)) comparison); \
    CHECK((effect) && "after " #packet); \
} while (0)

static void check_packet(char **field)
{
    char *end;
    long expected = strtol(field[0], &end, 10);
    CHECK(!*end && expected >= 0 && expected < 255);
    const char *command = field[1];
    /* Stay inside the published Connect receiver envelope. These tests
     * measure the codec, not admission of arbitrary slicer input. */
    CHECK(DENEB_GCODE_CONNECT_MAX_COMMAND_BYTES == 96);
    CHECK(strlen(command) >= 1 && strlen(command) <= DENEB_GCODE_CONNECT_MAX_COMMAND_BYTES);
    for (const char *p = command; *p; ++p)
        CHECK(*p >= ' ' && *p <= '~');
    char formatted[32];
    if (!strncmp(command, "M142 ", 5)) {
        CHECK(deneb_gcode_format_frame_light(100, TEXT_BUFFER(formatted)) == 0);
        CHECK(!strcmp(command, formatted));
    }
    if (!strncmp(command, "M12030 ", 7)) {
        CHECK(deneb_gcode_format_air_manager_fan(1, TEXT_BUFFER(formatted)) == 0);
        CHECK(!strcmp(command, formatted));
    }
    if (!strcmp(command, "M401"))
        CHECK(!strcmp(command, DENEB_GCODE_STOP_MATERIAL));

    FIXTURE_INIT(deneb_flow_control_t, flow, deneb_flow_init);
    flow.next_sequence = (uint8_t)expected;
    uint8_t wire[128], seq;
    size_t n;
    CHECK(deneb_flow_prepare_packet(&flow, command, wire, sizeof(wire), &n, &seq) == 0);
    CHECK(seq == expected && flow.next_sequence == (expected + 1) % 255);
    CHECK(n == strlen(command) + 6 && strlen(field[2]) == 2 * n);
    for (size_t i = 0; i < n; i++) {
        char *hex = fixture_text(3, "%02X", (unsigned)wire[i]);
        CHECK(!memcmp(hex, field[2] + 2 * i, 2));
    }
    uint8_t direct[256];
    size_t written = 0;
    CHECK(deneb_marlin_packet_encode(seq, command, direct, sizeof(direct), &written) == 0);
    CHECK(written == n && !memcmp(direct, wire, n));
    CHECK((direct[n - 2] << 8 | direct[n - 1]) == deneb_crc16_ccitt(direct + 2, n - 4));

    CHECK(deneb_marlin_packet_encode(seq, command, wire, n, &n) == 0);
    CHECK(deneb_marlin_packet_encode(seq, command, wire, n - 1, &n) < 0);

    char *ack = field[3];
    CHECK(strlen(ack) == 7 && ack[0] == 'o');
    char saved = ack[6];
    WITH_OVERRIDE(ack[6], saved == '0' ? '1' : '0', saved,
        CHECK_REPLY(&flow, ack, NULL, < 0, deneb_flow_inflight(&flow) == 1 && !flow.controller_free_space_known));
    CHECK_REPLY(&flow, ack, NULL, == 1, flow.controller_free_space == 15 && deneb_flow_inflight(&flow) == 0);
    CHECK(flow.ack_count == 1);
    CHECK_REPLY(&flow, ack, NULL, == 0, flow.ack_count == 1 && deneb_flow_inflight(&flow) == 0);
}

static void check_response(char **field)
{
    const char *sample = field[3], *kind = field[2];
    FIXTURE_INIT(deneb_status_t, s, deneb_status_init);
    deneb_status_parse_result_t parsed = deneb_status_parse_marlin_line(&s, sample);
    if (!strcmp(kind, "sensors")) {
        CHECK(parsed == DENEB_PARSE_TEMPERATURE && s.head_t_cur == 23.5f && !s.head_t_set);
        CHECK(s.bed_t_cur == 24.5f && !s.bed_t_set);
        CHECK(s.topcap_present && s.topcap_t_cur == 31);
    } else if (!strcmp(kind, "absent")) {
        CHECK(parsed == DENEB_PARSE_TEMPERATURE && s.head_t_cur == 185 && s.head_t_set == 190);
        CHECK(s.bed_t_cur == 44.5f && s.bed_t_set == 45 && !s.topcap_present);
    } else if (!strcmp(kind, "logical")) {
        CHECK(parsed == DENEB_PARSE_POSITION && s.position_report_count == 1);
        CHECK(s.x == 1.25f && s.y == 2.5f && s.z == 3.75f && s.e == -1.5f);
    } else if (!strcmp(kind, "build")) {
        CHECK(parsed == DENEB_PARSE_VERSION && !strcmp(s.machine_type, "E2"));
        CHECK(s.pcb_id_valid && s.pcb_id == 4 && !strcmp(s.firmware, "Jan 01 2000 00:00:00"));
    } else if (!strcmp(kind, "axes")) {
        CHECK(parsed == DENEB_PARSE_HOME_DISTANCE && s.home_distance_valid);
        CHECK(s.home_x == 1.5f && s.home_y == 2.5f && s.home_z == 3.5f);
    } else if (!strcmp(kind, "fault")) {
        CHECK(parsed == DENEB_PARSE_FAULT && s.fault && s.state == DENEB_PRINT_STATE_ERROR);
    } else {
        /* A raw unlabelled value or M401 report cannot satisfy the M114
         * position probe. Keep gaps visible until explicitly supported. */
        CHECK(!strcmp(kind, "unparsed") && parsed == DENEB_PARSE_NO_MATCH);
        CHECK(!s.position_report_count && !s.home_distance_valid);
    }
}

static void check_stop(char **field)
{
    static const char *const reasons[] = {
        "1:MAXTEMP_0", "2:MINTEMP_0", "3:MAXTEMP_BED", "4:HEATER_ERROR_0",
        "5:Z_ENDSTOP_BROKEN_ERROR", "6:Z_ENDSTOP_STUCK_ERROR",
        "7:XY_ENDSTOP_BROKEN_ERROR", "8:XY_ENDSTOP_STUCK_ERROR", "10:I2C_COMM_ERROR",
        "12:GCODE", "13:SERIAL_INPUT_TIMEOUT", "14:POSITION_ERROR",
        "15:PCB_INIT_POWERFAIL_N", "17:HP_SW_VOLTAGE_LOW", "18:I2C_BED_COMM_ERROR",
        "19:UNSUPPORTED_BOARD_ID", "20:24HP_CHECK_FAILED", "51:MAXTEMP_1",
        "52:MINTEMP_1", "54:HEATER_ERROR_1"
    };
    char *key = fixture_text(64, "%s:%s", field[0], field[1]);
    CHECK(row - 2 < sizeof(reasons) / sizeof(reasons[0]));
    CHECK(!strcmp(key, reasons[row - 2]));
    if (!strcmp(key, "12:GCODE")) {
        CHECK(!strcmp(field[2], "silent") && !strcmp(field[3], "-"));
        return;
    }
    FIXTURE_INIT(deneb_status_t, status, deneb_status_init);
    CHECK(deneb_status_parse_marlin_line(&status, field[3]) == DENEB_PARSE_FAULT);
    CHECK(status.fault && status.state == DENEB_PRINT_STATE_ERROR);
    CHECK(!strcmp(status.error.category, field[2]));
}

static void check_flow(void)
{
    fixture = "flow";
    row = 0;
    CHECK(deneb_crc16_ccitt((const uint8_t *)"123456789", 9) == 0x29b1);
    char ack[] = "o070FEE";
    check_packet((char *[]){"7", "M105", "FFFF07044D31303589BB", ack});
    deneb_flow_control_t flow;
    FIXTURE_INIT(deneb_status_t, status, deneb_status_init);
    FIXTURE_INIT(deneb_heater_wait_t, wait, deneb_heater_wait_init);
    deneb_flow_init(&flow);
    uint8_t a[64], b[64], seq;
    size_t n, m;
    CHECK(deneb_flow_prepare_packet(&flow, "M115", a, sizeof(a), &n, &seq) == 0 && seq == 0);
    CHECK_REPLY(&flow, "o0000BD", NULL, == 1, !deneb_flow_can_send(&flow));
    CHECK_REPLY(&flow, "q0003D5", NULL, < 0, !deneb_flow_can_send(&flow));
    CHECK_REPLY(&flow, "q0003D4", NULL, == 0, flow.controller_free_space == 3 && deneb_flow_can_send(&flow));
    CHECK(deneb_flow_prepare_packet(&flow, "M105", a, sizeof(a), &n, &seq) == 0 && seq == 1);
    /* A delayed duplicate must not overwrite newer capacity information. */
    CHECK_REPLY(&flow, "o0000BD", NULL, == 0, flow.controller_free_space == 2 && deneb_flow_inflight(&flow) == 1);
    CHECK_REPLY(&flow, "r01050C", &seq, < 0, flow.resend_count == 0 && deneb_flow_inflight(&flow) == 1);
    CHECK(deneb_flow_handle_response(&flow, "r01050B", &seq) == 2 && seq == 1);
    CHECK(flow.controller_free_space == 5 && flow.resend_count == 1);
    CHECK(deneb_flow_get_resend_packet(&flow, seq, b, sizeof(b), &m) == 0);
    CHECK(n == m && !memcmp(a, b, n));
    /* A delayed ACK for retired sequence 0 says nothing about the resend
     * of sequence 1. A second request for 1 must still be suppressed. */
    CHECK_REPLY(&flow, "o0000BD", NULL, == 0,
                flow.handling_resend && flow.controller_free_space == 5 && flow.ack_count == 1);
    CHECK(deneb_flow_handle_response(&flow, "q0003D4", NULL) == 0);
    CHECK_REPLY(&flow, "r01050B", &seq, == 0, flow.controller_free_space == 3);
    CHECK(flow.handling_resend && flow.resend_count == 1 && deneb_flow_inflight(&flow) == 1);
    CHECK(deneb_motion_observer_handle_line(&status, &wait, &flow,
                                            "Error:24V power check failed", NULL) < 0);
    CHECK(status.fault && deneb_flow_inflight(&flow) == 1);
    CHECK(deneb_motion_observer_handle_line(&status, &wait, &flow, "o010F93", NULL) == 1);
    CHECK(status.fault && status.state == DENEB_PRINT_STATE_ERROR && !deneb_flow_inflight(&flow));
    CHECK(!flow.handling_resend && flow.ack_count == 2);
    /* After its ACK a controller cannot miss sequence 1 any more, unless it
     * has lost count. The service must not go on as if nothing happened. */
    CHECK(deneb_flow_handle_response(&flow, "q0003D4", NULL) == 0);
    CHECK_REPLY(&flow, "r01050B", &seq, == 3, flow.controller_free_space == 3 && flow.resend_count == 1);

    deneb_flow_init(&flow);
    CHECK(deneb_flow_handle_response(&flow,
        "ProtoError:Sequence number is unexpected (received, expected): 4,254", NULL) == 0);
    CHECK(flow.last_proto_expected_sequence == 0);
    CHECK(deneb_flow_handle_response(&flow, "rFE0581", NULL) == 3);
    deneb_flow_resync_to_expected(&flow);
    CHECK(deneb_flow_prepare_packet(&flow, "M105", a, sizeof(a), &n, &seq) == 0 && seq == 254);
    CHECK(deneb_flow_prepare_packet(&flow, "M114", a, sizeof(a), &n, &seq) == 0 && seq == 0);
    CHECK_REPLY(&flow, "o000FF8", NULL, == 1, flow.ack_count == 2 && !deneb_flow_inflight(&flow));

    /* After eight requests without an answer the last one is repeated as the same
     * packet, also with the last number before zero. One that Stop has retired
     * never goes out again. */
    deneb_flow_init(&flow);
    flow.next_sequence = 247;
    for (int i = 247; i <= 254; ++i)
        CHECK(deneb_flow_prepare_check(&flow, a, sizeof(a), &n) == 0 && a[2] == i);
    CHECK(deneb_flow_prepare_check(&flow, b, sizeof(b), &m) == 0);
    CHECK(n == m && !memcmp(a, b, n) && deneb_flow_inflight(&flow) == 8);
    deneb_flow_cancel_inflight(&flow);
    CHECK(deneb_flow_prepare_check(&flow, b, sizeof(b), &m) == 0 && b[2] == 0);
    CHECK(deneb_flow_inflight(&flow) == 9);
    /* Before the first answer it is always the same one. */
    deneb_flow_init(&flow);
    DRIVE_VALUE(flow.unsynced, 1, CHECK(deneb_flow_prepare_check(&flow, a, sizeof(a), &n) == 0));
    CHECK(deneb_flow_prepare_check(&flow, b, sizeof(b), &m) == 0);
    CHECK(n == m && !memcmp(a, b, n) && deneb_flow_inflight(&flow) == 1);
    deneb_flow_cancel_inflight(&flow);
    CHECK(deneb_flow_prepare_check(&flow, b, sizeof(b), &m) == 0 && memcmp(a, b, n));
}

FIXTURE_MEASUREMENT(int valid_prime_command(const char *line),
    const char *p = line + strspn(line, " \t"),
    if (*p == 'N' || *p == 'n') {
        p++;
        p += strspn(p, " \t");
        size_t digits = strspn(p, "0123456789");
        if (!digits)
            return 0;
        p += digits;
        p += strspn(p, " \t");
    }
    if (toupper((unsigned char)*p) != 'G')
        return 0;
    p++;
    p += strspn(p, " \t");
    if (!isdigit((unsigned char)*p))
        return 0;
    unsigned long code = strtoul(p, NULL, 10),
    code == 0 || code == 1 || code == 90 || code == 91 || code == 92)

static void check_host_commands(void)
{
    fixture = "rewrites";
    row = 0;
    deneb_gcode_rewrite_t r;
    CHECK(deneb_gcode_rewrite_special("M109 S190", 1, &r) == 1);
    CHECK(r.count == 1 && !strcmp(r.commands[0], "M104 S190"));
    CHECK(r.wait_for_nozzle && !r.wait_for_bed && r.wait_target == 190);
    CHECK(deneb_gcode_rewrite_special("M190 S45", 1, &r) == 1);
    CHECK(r.count == 1 && !strcmp(r.commands[0], "M140 S45"));
    CHECK(r.wait_for_bed && !r.wait_for_nozzle && r.wait_target == 45);
    CHECK(deneb_gcode_rewrite_special("M117 Example", 1, &r) == 1 && r.count == 0);
    CHECK(deneb_gcode_rewrite_special("G280 S1", 1, &r) == 1);
    CHECK(r.count == 1 && !strcmp(r.commands[0], "G92 E-16.5"));
    static const char *const primes[][3] = {
        {"G1 E7.65 F46.88", "G1 E8.5 Z6 F93.75", "G1 E-6.5 F375"},
        {"G1 E7.65 F75", "G1 E8.5 Z6 F150", "G1 E-6.5 F600"},
        {"G1 E7.65 F150", "G1 E8.5 Z6 F300", "G1 E-6.5 F1200"}
    };
    static const float nozzles[] = {0.25f / 0.4f, 1, 0.8f / 0.4f};
    for (row = 0; row < 3; row++) {
        CHECK(deneb_gcode_rewrite_special("G280", nozzles[row], &r) == 1 && r.count == 13);
        RUN_SLICE(size_t, i, r.commands, 0, r.count, CHECK(valid_prime_command(r.commands[i])));
        CHECK(!strcmp(r.commands[2], primes[row][0]));
        CHECK(!strcmp(r.commands[3], primes[row][1]));
        CHECK(!strcmp(r.commands[6], primes[row][2]));
    }
    /* No generated number may have an exponent, however large or small. */
    static const struct { const char *line, *rewritten; } waits[] = {
        {"M109 S1200", "M104 S1200"}, {"M190 S99.96", "M140 S100"}, {"M109 S1e6", "M104 S1000000"},
        {"M190 S0.00005", "M140 S0.0000500"}, {"M109 S210.4", "M104 S210"}
    };
    for (row = 0; row < sizeof(waits) / sizeof(*waits); row++) {
        CHECK(deneb_gcode_rewrite_special(waits[row].line, 1, &r) == 1 && r.count == 1);
        CHECK(!strcmp(r.commands[0], waits[row].rewritten));
    }
    for (row = 1; row <= 100; row++) {
        CHECK(deneb_gcode_rewrite_special("G280", row * 0.1f, &r) == 1);
        RUN_SLICE(size_t, i, r.commands, 0, r.count, CHECK(!strchr(r.commands[i], 'e')));
        CHECK(!strcmp(r.commands[9], "G0 Y10 F1200") && !strcmp(r.commands[11], "G0 Z2 F1200"));
    }
    row = 0;
    CHECK(valid_prime_command("n3 g01 X1"));
    CHECK(!valid_prime_command("g10"));
    CHECK(!valid_prime_command("g11"));
    CHECK(!valid_prime_command("N1 G10"));
    CHECK(!valid_prime_command("n2g011"));
}

int main(void)
{
    read_table("packets.tsv", "sequence\tcommand\tframe_hex\tack\n", 11, check_packet);
    read_table("responses.tsv", "code\tresponse\thost_result\tsample\n", 16, check_response);
    read_table("stops.tsv", "number\treason\thost_category\tsample\n", 20, check_stop);
    check_flow();
    check_host_commands();
    puts("Connect v1 host contract passed");
    return EXIT_SUCCESS;
}
