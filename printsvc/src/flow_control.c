/* SPDX-License-Identifier: MPL-2.0 */
#include "flow_control.h"
#include "crc.h"
#include "marlin_packet.h"

#include <stdio.h>
#include <string.h>

#define DENEB_FLOW_SEQUENCE_MODULO 255
#define PLANNER_PLACES 15 /* free ones when no move waits */

static int command_starts_with(const char *command, const char *prefix)
{
    size_t len;

    if (!command || !prefix)
        return 0;
    len = strlen(prefix);
    return strncmp(command, prefix, len) == 0 &&
           (command[len] == '\0' || command[len] == ' ' ||
            command[len] == '\t');
}

static int command_is_barrier(const char *command)
{
    return command_starts_with(command, "G28") ||
           command_starts_with(command, "G90") ||
           command_starts_with(command, "G91") ||
           command_starts_with(command, "G92") ||
           command_starts_with(command, "M400") ||
           command_starts_with(command, "M82") ||
           command_starts_with(command, "M83") ||
           command_starts_with(command, "M109") ||
           command_starts_with(command, "M190");
}

int deneb_flow_waits_for_moves(const char *command)
{
    return command_starts_with(command, "G28") ||
           command_starts_with(command, "G92") ||
           command_starts_with(command, "M400") ||
           command_starts_with(command, "M18") ||
           command_starts_with(command, "M84");
}

void deneb_flow_init(deneb_flow_control_t *flow)
{
    memset(flow, 0, sizeof(*flow));
    flow->next_sequence = DENEB_FLOW_INITIAL_SEQUENCE;
}

void deneb_flow_clear_inflight(deneb_flow_control_t *flow)
{
    if (!flow)
        return;

    memset(flow->slots, 0, sizeof(flow->slots));
    flow->controller_free_space = 0;
    flow->controller_free_space_known = 0;
    flow->handling_resend = 0;
}

void deneb_flow_resync_to_expected(deneb_flow_control_t *flow)
{
    if (!flow)
        return;

    deneb_flow_clear_inflight(flow);
    flow->next_sequence = flow->last_proto_expected_sequence;
}

static deneb_flow_slot_t *slot_for_sequence(deneb_flow_control_t *flow, uint8_t sequence)
{
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (flow->slots[i].occupied && flow->slots[i].sequence == sequence)
            return &flow->slots[i];
    }
    return NULL;
}

static deneb_flow_slot_t *pending_slot_for_sequence(deneb_flow_control_t *flow,
                                                    uint8_t sequence)
{
    deneb_flow_slot_t *slot = slot_for_sequence(flow, sequence);
    if (!slot || slot->acknowledged)
        return NULL;
    return slot;
}

static deneb_flow_slot_t *first_free_slot(deneb_flow_control_t *flow)
{
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (!flow->slots[i].occupied)
            return &flow->slots[i];
    }
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (flow->slots[i].acknowledged)
            return &flow->slots[i];
    }
    return NULL;
}

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

static int parse_hex_byte(const char *text, uint8_t *out)
{
    int hi;
    int lo;

    if (!text || !out)
        return 0;
    hi = hex_value(text[0]);
    lo = hex_value(text[1]);
    if (hi < 0 || lo < 0)
        return 0;
    *out = (uint8_t)((hi << 4) | lo);
    return 1;
}

static int parse_sync_packet(const char *line, char *code, uint8_t *sequence,
                             uint8_t *free_space)
{
    uint8_t crc;
    uint8_t expected;

    if (!line || !code || !sequence || !free_space)
        return 0;
    if (strlen(line) != 7 || (line[0] != 'o' && line[0] != 'r' && line[0] != 'q'))
        return 0;
    if (!parse_hex_byte(line + 1, sequence) ||
        !parse_hex_byte(line + 3, free_space) ||
        !parse_hex_byte(line + 5, &crc))
        return 0;

    expected = deneb_crc8((const uint8_t *)line, 5);
    if (crc != expected)
        return -1;

    *code = line[0];
    return 1;
}

int deneb_flow_matches_ack(const char *line, uint8_t sequence)
{
    uint8_t seq, free_space;
    char code;
    return parse_sync_packet(line, &code, &seq, &free_space) == 1 &&
           code == 'o' && seq == sequence;
}

static int sequence_is_not_newer(uint8_t sequence, uint8_t acknowledged)
{
    unsigned int seq = sequence;
    unsigned int ack = acknowledged;
    unsigned int diff;

    if (seq >= DENEB_FLOW_SEQUENCE_MODULO ||
        ack >= DENEB_FLOW_SEQUENCE_MODULO)
        return sequence == acknowledged;

    diff = ack >= seq ? ack - seq : ack + DENEB_FLOW_SEQUENCE_MODULO - seq;
    return diff < DENEB_FLOW_WINDOW;
}

static uint8_t next_sequence(uint8_t sequence)
{
    sequence++;
    return sequence >= DENEB_FLOW_SEQUENCE_MODULO ? 0 : sequence;
}

static void acknowledge_through(deneb_flow_control_t *flow, uint8_t sequence,
                                int include_sequence)
{
    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        deneb_flow_slot_t *slot = &flow->slots[i];
        if (!slot->occupied || slot->acknowledged)
            continue;
        if (slot->sequence == sequence) {
            if (!include_sequence)
                continue;
        } else if (!sequence_is_not_newer(slot->sequence, sequence)) {
            continue;
        }
        slot->acknowledged = 1;
        flow->ack_count++;
    }
}

/* The controller refused a packet and named the number that it expects. It has
 * taken all before that one. Until the resend it refuses all others that were on
 * the wire as well, with the same number. */
static int handle_refusal(deneb_flow_control_t *flow, uint8_t expected,
                          uint8_t *resend_sequence)
{
    deneb_flow_slot_t *slot = pending_slot_for_sequence(flow, expected);

    flow->reject_count++;
    if (slot && flow->handling_resend && expected == flow->last_proto_expected_sequence)
        return 0;
    flow->last_proto_expected_sequence = expected;
    if (!slot && expected != flow->next_sequence) {
        flow->handling_resend = 1;
        return 3;
    }
    unsigned int taken = flow->ack_count;
    acknowledge_through(flow, expected, 0);
    flow->handling_resend = slot != NULL;
    if (!slot)
        return flow->ack_count != taken;
    flow->resend_count++;
    if (resend_sequence)
        *resend_sequence = expected;
    return ++slot->resend_attempts > DENEB_FLOW_RESEND_ATTEMPT_LIMIT ? 3 : 2;
}

size_t deneb_flow_inflight(const deneb_flow_control_t *flow)
{
    size_t count = 0;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        if (flow->slots[i].occupied && !flow->slots[i].acknowledged)
            count++;
    }

    return count;
}

const deneb_flow_slot_t *deneb_flow_oldest(const deneb_flow_control_t *flow)
{
    const deneb_flow_slot_t *oldest = NULL;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        const deneb_flow_slot_t *slot = &flow->slots[i];
        if (slot->occupied && !slot->acknowledged &&
            (!oldest || slot->send_order < oldest->send_order))
            oldest = slot;
    }
    return oldest;
}

int deneb_flow_can_send(deneb_flow_control_t *flow)
{
    if (!flow || flow->handling_resend || flow->unsynced ||
        (flow->controller_free_space_known && flow->controller_free_space == 0))
        return 0;
    return first_free_slot(flow) != NULL;
}

int deneb_flow_has_pending_barrier(const deneb_flow_control_t *flow)
{
    if (!flow)
        return 0;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        const deneb_flow_slot_t *slot = &flow->slots[i];
        if (slot->occupied && !slot->acknowledged && slot->barrier)
            return 1;
    }

    return 0;
}

/* Unacknowledged packets keep their sequence numbers, but motion retired by
 * an admitted cancel must never be written again on a resend request. */
void deneb_flow_cancel_inflight(deneb_flow_control_t *flow)
{
    if (!flow)
        return;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        deneb_flow_slot_t *slot = &flow->slots[i];
        if (slot->occupied && !slot->acknowledged)
            slot->cancelled = 1;
    }
}

int deneb_flow_has_pending_cancelled(const deneb_flow_control_t *flow)
{
    if (!flow)
        return 0;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        const deneb_flow_slot_t *slot = &flow->slots[i];
        if (slot->occupied && !slot->acknowledged && slot->cancelled)
            return 1;
    }

    return 0;
}

static int prepare_packet(deneb_flow_control_t *flow, const char *command,
                          uint8_t *out, size_t out_sz, size_t *written,
                          uint8_t *sequence)
{
    deneb_flow_slot_t *slot;
    uint8_t seq;

    slot = first_free_slot(flow);
    if (!slot)
        return -2;

    seq = flow->next_sequence;
    if (deneb_marlin_packet_encode(seq, command, out, out_sz, written) != 0)
        return -1;
    flow->next_sequence = next_sequence(seq);

    memset(slot, 0, sizeof(*slot));
    slot->occupied = 1;
    slot->sequence = seq;
    snprintf(slot->command, sizeof(slot->command), "%s", command);
    slot->barrier = command_is_barrier(command);
    slot->send_order = flow->sent_count;
    slot->exact = deneb_position_tracker_exact(&flow->position);
    flow->sent_count++;
    *sequence = seq;
    return 0;
}

int deneb_flow_prepare_packet(deneb_flow_control_t *flow, const char *command,
                              uint8_t *out, size_t out_sz, size_t *written,
                              uint8_t *sequence)
{
    if (!flow || !command || !out || !written || !sequence)
        return -1;
    if (!deneb_flow_can_send(flow))
        return -2;
    int rc = prepare_packet(flow, command, out, out_sz, written, sequence);
    if (rc == 0 && flow->controller_free_space_known)
        flow->controller_free_space--;
    return rc;
}

int deneb_flow_prepare_check(deneb_flow_control_t *flow, uint8_t *out, size_t out_sz,
                             size_t *written)
{
    uint8_t sequence = (flow->next_sequence ? flow->next_sequence : DENEB_FLOW_SEQUENCE_MODULO) - 1;
    const deneb_flow_slot_t *last = pending_slot_for_sequence(flow, sequence);
    int requests = 0;

    for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
        const deneb_flow_slot_t *slot = &flow->slots[i];
        requests += slot->occupied && !slot->acknowledged && !slot->cancelled &&
                    !strcmp(slot->command, "M105");
    }
    /* While the number is not known, another one could be right by chance. */
    if (last && !last->cancelled && !strcmp(last->command, "M105") &&
        (flow->unsynced || requests >= DENEB_FLOW_REQUEST_LIMIT))
        return deneb_flow_get_resend_packet(flow, sequence, out, out_sz, written);
    return prepare_packet(flow, "M105", out, out_sz, written, &sequence);
}

/* The number that the controller expects, as the reason for a refusal names it, or
 * -1. After a character that is not allowed it only names the place in the packet. */
static int number_in_reason(const char *reason)
{
    const char *packet = strstr(reason, "packet with sequence number:");
    unsigned number;

    if (packet) {
        if (sscanf(packet, "packet with sequence number: %u", &number) != 1)
            return -1;
    } else if (sscanf(reason, "ProtoError:Sequence number is unexpected (received, expected): "
                              "%*u,%u", &number) != 1) {
        return -1;
    }
    return number < DENEB_FLOW_SEQUENCE_MODULO ? (int)number : -1;
}

static int parse_response_sequence(const char *line, uint8_t *sequence)
{
    unsigned int value;

    if (!line || !sequence)
        return 0;

    if (sscanf(line, "ok N%u", &value) == 1 ||
        sscanf(line, "ok %u", &value) == 1 ||
        sscanf(line, "Resend:%u", &value) == 1 ||
        sscanf(line, "Resend: %u", &value) == 1 ||
        sscanf(line, "rs N%u", &value) == 1 ||
        sscanf(line, "rs %u", &value) == 1) {
        *sequence = (uint8_t)value;
        return 1;
    }

    return 0;
}

int deneb_flow_handle_response(deneb_flow_control_t *flow, const char *line,
                               uint8_t *resend_sequence)
{
    uint8_t seq = 0;
    uint8_t free_space = 0;
    char code = '\0';
    deneb_flow_slot_t *slot;
    int sync_rc;

    if (!flow || !line)
        return -1;
    if (resend_sequence)
        *resend_sequence = 0;

    sync_rc = parse_sync_packet(line, &code, &seq, &free_space);
    int named = flow->named_sequence;
    if (sync_rc != 0)
        flow->named_sequence = 0;
    if (sync_rc < 0) {
        flow->reject_count++;
        /* If no packet waits, it was about a copy, and the controller has all. */
        if (line[0] == 'r' && named && deneb_flow_inflight(flow)) {
            flow->last_proto_expected_sequence = (uint8_t)(named - 1);
            flow->handling_resend = 1;
        }
        return -1;
    }
    if (sync_rc > 0) {
        /* Only a new ACK or resend for an outstanding command can update
         * capacity. A standalone queue report has no associated slot. */
        slot = pending_slot_for_sequence(flow, seq);
        if (code == 'q' || (slot && !(code == 'r' && flow->handling_resend))) {
            flow->controller_free_space = free_space;
            flow->controller_free_space_known = 1;
        }
        if (code == 'r')
            return handle_refusal(flow, seq, resend_sequence);
        if (code == 'q' || !slot)
            return 0;
        acknowledge_through(flow, seq, 1);
        flow->rest_sequence = free_space == PLANNER_PLACES ? next_sequence(seq) + 1 : 0;
        if (!pending_slot_for_sequence(flow, flow->last_proto_expected_sequence))
            flow->handling_resend = 0;
        return 1;
    }

    /* This only says why a packet was refused. The request to resend follows,
     * and that one has a checksum. If it is damaged, the work ends, and the
     * number here is the best guess for the heater shutdown. */
    const char *reason = strstr(line, "ProtoError:");
    if (reason) {
        flow->named_sequence = number_in_reason(reason) + 1;
        return 0;
    }

    if (strstr(line, "Resend") || strstr(line, "rs ") || strstr(line, "rs N")) {
        if (parse_response_sequence(line, &seq))
            return handle_refusal(flow, seq, resend_sequence);
        flow->reject_count++;
        return 1;
    }

    if (strncmp(line, "ok", 2) == 0) {
        if (parse_response_sequence(line, &seq)) {
            slot = slot_for_sequence(flow, seq);
            if (slot) {
                slot->acknowledged = 1;
                flow->ack_count++;
            }
        } else {
            for (size_t i = 0; i < DENEB_FLOW_WINDOW; i++) {
                if (flow->slots[i].occupied && !flow->slots[i].acknowledged) {
                    flow->slots[i].acknowledged = 1;
                    flow->ack_count++;
                    break;
                }
            }
        }
        return 1;
    }

    if (strstr(line, "Error")) {
        flow->reject_count++;
        return -1;
    }

    return 0;
}

int deneb_flow_get_resend_packet(deneb_flow_control_t *flow, uint8_t sequence,
                                 uint8_t *out, size_t out_sz, size_t *written)
{
    deneb_flow_slot_t *slot;

    if (!flow || !out || !written)
        return -1;

    slot = slot_for_sequence(flow, sequence);
    if (!slot)
        return -1;

    return deneb_marlin_packet_encode(slot->sequence, slot->command, out, out_sz,
                                      written);
}
