/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DF_TEST_BRIDGE_FIXTURE_H
#define DENEB_DF_TEST_BRIDGE_FIXTURE_H

static void publish_request(void *socket, const char *source, const char *target)
{
    FIXTURE_OUTPUT(mp_buf_t key = {0}, mp_put_u8(&key, 0x83) == 0);
    assert(mp_put_str(&key, "action") == 0);
    assert(mp_put_str(&key, "rpc-request") == 0);
    assert(mp_put_str(&key, "source") == 0);
    assert(mp_put_str(&key, source) == 0);
    assert(mp_put_str(&key, "target") == 0);
    /* The Web bridge uses a str8 header for connector service names. */
    FIXTURE_RESULT(size_t target_len, strlen(target), target_len <= UINT8_MAX);
    assert(mp_put_u8(&key, 0xd9) == 0);
    assert(mp_put_u8(&key, (uint8_t)target_len) == 0);
    assert(mp_write(&key, target, target_len) == 0);
    assert(zmq_send(socket, key.buf, key.len, ZMQ_SNDMORE) == (int)key.len);
    assert(zmq_send(socket, "", 0, 0) == 0);
    free(key.buf);
}

static void expect_reply(void *output, const char *bridge)
{
    FIXTURE_OUTPUT(zmq_msg_t reply, zmq_msg_init(&reply) == 0);
    assert(zmq_msg_recv(&reply, output, 0) > 0 && zmq_msg_more(&reply));
    char action[32] = "", source[128] = "", target[160] = "", expected[160];
    assert(read_key_parts(&reply, action, sizeof(action), source, sizeof(source),
                          target, sizeof(target)) == 0);
    assert(snprintf(expected, sizeof(expected), "%s/rpc@reply|D1", bridge) > 0);
    assert(!strcmp(action, "rpc-reply") && !strcmp(source, SOURCE) && !strcmp(target, expected));
    assert(zmq_msg_recv(&reply, output, 0) == 11 && !zmq_msg_more(&reply));
    assert(!memcmp(zmq_msg_data(&reply), "\x81\xa8" "accepted\xc3", 11));
    assert(!zmq_msg_close(&reply));
    FIXTURE_OUTPUT(char extra, zmq_recv(output, &extra, 1, ZMQ_DONTWAIT) < 0 && errno == EAGAIN);
}
#endif
