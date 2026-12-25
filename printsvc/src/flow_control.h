/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_FLOW_CONTROL_H
#define DENEB_PRINTSVC_FLOW_CONTROL_H

#include "config.h"
#include "position_tracker.h"

#include <stddef.h>
#include <stdint.h>

#define DENEB_FLOW_WINDOW 32
#define DENEB_FLOW_INITIAL_SEQUENCE 0
#define DENEB_FLOW_RESEND_ATTEMPT_LIMIT 8
/* At 250000 baud the controller refuses a packet and says so in less than 10 ms,
 * and it throws away what else has arrived by then. So the resend waits until
 * all packets of the window are through, and one is enough for all of them. */
#define DENEB_FLOW_RESEND_QUIET_MS 30
/* A packet with a damaged start gets no answer, and no other may follow it when
 * the window is full. After this time a temperature request brings an answer: a
 * controller that a long command keeps busy takes it afterwards, and one that
 * misses a packet refuses it and names that packet. */
#define DENEB_FLOW_SILENCE_MS 250

typedef struct {
    uint8_t sequence;
    char command[DENEB_PRINTSVC_MAX_GCODE_LINE];
    int occupied;
    int acknowledged;
    int barrier;
    int cancelled;
    unsigned int send_order;
    unsigned int resend_attempts;
    bool exact; /* deneb_position_tracker_exact() when it went out */
} deneb_flow_slot_t;

typedef struct {
    uint8_t next_sequence;
    uint8_t last_proto_expected_sequence; /* in the last refusal */
    int named_sequence; /* one more than in the reason for it, which comes first, or 0 */
    uint8_t controller_free_space;
    int controller_free_space_known;
    int rest_sequence; /* one more than the number that starts with no move waiting, or 0 */
    int handling_resend; /* since a refusal, until the packets go out again */
    int unsynced; /* it is not known yet which number the controller expects */
    long long quiet_since_ms; /* the last answer, or when nothing waited for one */
    long long silence_ms;     /* since then, until the next request goes out */
    deneb_flow_slot_t slots[DENEB_FLOW_WINDOW];
    unsigned int sent_count;
    unsigned int ack_count;
    unsigned int resend_count;
    unsigned int reject_count;
    deneb_position_tracker_t position; /* follows the commands sent here */
    int ignored_moves; /* so many position reports in a row show that it made none */
    bool moves_made;   /* the last one shows no such thing, or none can tell */
} deneb_flow_control_t;

void deneb_flow_init(deneb_flow_control_t *flow);
void deneb_flow_clear_inflight(deneb_flow_control_t *flow);
int deneb_flow_prepare_packet(deneb_flow_control_t *flow, const char *command,
                              uint8_t *out, size_t out_sz, size_t *written,
                              uint8_t *sequence);
/* A temperature request, for when no other packet may go out. After eight without
 * an answer the last one goes out again, so they never fill the window. Not
 * earlier: a controller that was only busy refuses the copy afterwards, and throws
 * away what waits behind it, perhaps the heater shutdown. */
#define DENEB_FLOW_REQUEST_LIMIT 8
int deneb_flow_prepare_check(deneb_flow_control_t *flow, uint8_t *out, size_t out_sz,
                             size_t *written);
/* Whether the controller answers this command only after all moves before it. */
int deneb_flow_waits_for_moves(const char *command);
int deneb_flow_matches_ack(const char *line, uint8_t sequence);
/* 1: a packet was taken. 2: a waiting packet was refused, so it and all later
 * ones have to go out again. 3: the controller expects a number that no waiting
 * packet has, or has refused one too often. Below 0: an unreadable answer or
 * an error. 0: anything else. */
int deneb_flow_handle_response(deneb_flow_control_t *flow, const char *line,
                               uint8_t *resend_sequence);
void deneb_flow_resync_to_expected(deneb_flow_control_t *flow);
int deneb_flow_get_resend_packet(deneb_flow_control_t *flow, uint8_t sequence,
                                 uint8_t *out, size_t out_sz, size_t *written);
size_t deneb_flow_inflight(const deneb_flow_control_t *flow);
/* The first packet that still waits for its answer, or NULL. */
const deneb_flow_slot_t *deneb_flow_oldest(const deneb_flow_control_t *flow);
int deneb_flow_can_send(deneb_flow_control_t *flow);
int deneb_flow_has_pending_barrier(const deneb_flow_control_t *flow);
void deneb_flow_cancel_inflight(deneb_flow_control_t *flow);
int deneb_flow_has_pending_cancelled(const deneb_flow_control_t *flow);

#endif
