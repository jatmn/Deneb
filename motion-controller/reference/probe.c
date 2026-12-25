/* SPDX-FileCopyrightText: 2026 Deneb contributors
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* ATmega2560 simulation. Only the planner build permits virtual X steps. */
#include "marlin_packet.h"
#include <sim_avr.h>
#include <sim_io.h>
#include <avr_adc.h>
#include <avr_ioport.h>
#include <avr_twi.h>
#include <avr_uart.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IRQ(bus, index) avr_io_getirq(cpu, (bus), (index))
static avr_t *cpu;
static char reply[2048];
static size_t used;

#ifdef DENEB_TEST_PLANNER
#include "flow_control.h"
#include "motion_policy.h"
#include <avr_eeprom.h>
#include <math.h>
static unsigned pulses;
static int counting;
#endif

static void output(avr_irq_t *irq, uint32_t value, void *param)
{
    (void)irq;
    (void)param;
    if (!value || value > 127 || used + 1 >= sizeof(reply))
        exit(1);
    if (value != '\r')
        reply[used++] = (char)value;
}

static void unsafe(avr_irq_t *irq, uint32_t value, void *param)
{
    if (value & 1) {
#ifdef DENEB_TEST_PLANNER
        if (param == &pulses && counting) {
            ++pulses;
            return;
        }
#else
        (void)param;
#endif
        fprintf(stderr, "Unexpected active step or heater pin %s\n", irq->name);
        exit(1);
    }
}

static void strap(char port, unsigned mask, unsigned bits)
{
    avr_ioport_external_t ext = {.name = port, .mask = mask, .value = bits};
    avr_ioctl(cpu, AVR_IOCTL_IOPORT_SET_EXTERNAL(port), &ext);
    for (int i = 0; i < 8; i++)
        if (mask & (1u << i))
            avr_raise_irq(IRQ(AVR_IOCTL_IOPORT_GETIRQ(port), i), (bits >> i) & 1);
}

static void supply(avr_irq_t *irq, uint32_t value, void *param)
{
    (void)irq;
    (void)param;
    avr_adc_mux_t mux = {0};
    memcpy(&mux, &value, sizeof(value));
    /* MUX5 selects the high bank. ADC13 senses the 24 V rail via
     * a divider when PA2 enables it. Other inputs are unused. */
    if (mux.src != 5 || !(cpu->data[0x7b] & 8))
        exit(1);
    avr_raise_irq(IRQ(AVR_IOCTL_ADC_GETIRQ, mux.src), cpu->data[0x22] & 4 ? 4330 : 0);
}

static void spi(avr_irq_t *irq, uint32_t value, void *input)
{
    (void)irq;
    (void)value;
    avr_raise_irq(input, 0);
}

/* ADS101x at 0x49. The initial two-byte sample is the 956-count
 * reference. Subsequent channels all see a fixed 23.1 C. */
static void sensor(avr_irq_t *irq, uint32_t value, void *input)
{
    (void)irq;
    static int sample = 956, byte;
    avr_twi_msg_irq_t event = {.u.v = value};
    avr_twi_msg_t m = event.u.twi;
    if (m.addr >> 1 != 0x49)
        return;
    if (m.msg & TWI_COND_START)
        byte = 0;
    if (m.msg & (TWI_COND_START | TWI_COND_WRITE))
        avr_raise_irq(input, avr_twi_irq_msg(TWI_COND_ACK, m.addr, 1));
    if (m.msg & TWI_COND_READ) {
        uint16_t raw = (uint16_t)(sample * 16);
        avr_raise_irq(input, avr_twi_irq_msg(TWI_COND_READ, m.addr, byte ? raw & 255 : raw >> 8));
        if (++byte == 2)
            sample = -1645;
    }
}

static void connect_board(void)
{
    strap('D', 0xc0, 0);
    strap('J', 0xa0, 0xa0); /* E2 board 4, nPWR_FAIL high */
    static const char ports[] = "ACCLEG";
    static const int pins[] = {3, 5, 2, 6, 4, 5}; /* X, Y, Z, E0, nozzle, bed */
    for (int i = 0; ports[i]; i++) {
        void *counter = NULL;
#ifdef DENEB_TEST_PLANNER
        if (!i)
            counter = &pulses;
#endif
        avr_irq_register_notify(IRQ(AVR_IOCTL_IOPORT_GETIRQ(ports[i]), pins[i]), unsafe, counter);
    }

    /* simavr 1.6 has only eight sample slots. Route the high bank
     * to the low slots before any conversion, without changing flash. */
    for (avr_io_t *io = cpu->io_port; io; io = io->next) {
        if (strcmp(io->kind, "adc"))
            continue;
        avr_adc_t *adc = (avr_adc_t *)io;
        for (int i = 0; i < 64; i++)
            if (adc->muxmode[i].kind == ADC_MUX_SINGLE)
                adc->muxmode[i].src &= 7;
    }
    avr_irq_register_notify(IRQ(AVR_IOCTL_ADC_GETIRQ, ADC_IRQ_OUT_TRIGGER), supply, NULL);
    avr_irq_register_notify(IRQ(AVR_IOCTL_TWI_GETIRQ(0), TWI_IRQ_OUTPUT), sensor,
                            IRQ(AVR_IOCTL_TWI_GETIRQ(0), TWI_IRQ_INPUT));
    uint32_t flags = 0;
    for (char n = '0'; n <= '3'; ++n)
        avr_ioctl(cpu, AVR_IOCTL_UART_SET_FLAGS(n), &flags);
    avr_irq_register_notify(IRQ(AVR_IOCTL_UART_GETIRQ('1'), UART_IRQ_OUTPUT), spi,
                            IRQ(AVR_IOCTL_UART_GETIRQ('1'), UART_IRQ_INPUT));
    avr_irq_register_notify(IRQ(AVR_IOCTL_UART_GETIRQ('2'), UART_IRQ_OUTPUT), output, NULL);
}

static void run(unsigned cycles)
{
    avr_cycle_count_t end = cpu->cycle + cycles;
    while (cpu->cycle < end) {
        int state = avr_run(cpu);
        if (state == cpu_Done || state == cpu_Crashed)
            exit(1);
    }
    if (strstr(reply, "Error:"))
        exit(1);
}

static void send_frame(unsigned seq, const char *command)
{
    uint8_t frame[64];
    size_t size;
    if (deneb_marlin_packet_encode(seq, command, frame, sizeof(frame), &size))
        exit(1);
    memset(reply, 0, sizeof(reply));
    used = 0;
    for (size_t i = 0; i < size; i++) {
        avr_raise_irq(IRQ(AVR_IOCTL_UART_GETIRQ('2'), UART_IRQ_INPUT), frame[i]);
        run(1400);
    }
}

#ifdef DENEB_TEST_PLANNER
static void command(const char *text)
{
    static unsigned sequence = 3; /* after the three probes */
    send_frame(sequence, text);
    avr_cycle_count_t limit = cpu->cycle + 2 * cpu->frequency;
    while (cpu->cycle < limit) {
        if (used >= 8 && reply[used - 1] == '\n' &&
            (used == 8 || reply[used - 9] == '\n')) {
            char ack[8] = {0};
            memcpy(ack, reply + used - 8, 7);
            if (deneb_flow_matches_ack(ack, sequence)) {
                printf("ACK %s at X step %u\n", text, pulses);
                sequence++;
                return;
            }
        }
        run(800);
    }
    fprintf(stderr, "Missing ACK %u for %s: %s\n", sequence, text, reply);
    exit(1);
}

/* G92 changes coordinates without a move. At 80 steps/mm X10 sets the
 * counter to 800. Halving only the scale makes the same count read X20. */
static void check_scale(double expected)
{
    command("M114");
    const char *actual = strstr(reply, "count X:");
    double x, count;
    if (!actual || sscanf(reply, "X:%lf", &x) != 1 ||
        sscanf(actual, "count X:%lf", &count) != 1 || x != 10 || count != expected) {
        fprintf(stderr, "Expected X10 with counted X%.2f: %s\n", expected, reply);
        exit(1);
    }
    printf("Logical X%.2f, counted X%.2f\n", x, count);
}

/* Both Connect programs acknowledge the proposed reset pair without
 * restoring the scale. Never treat their ACK as proof of factory defaults. */
static void check_defaults(void)
{
    uint8_t before[4096] = {0}, after[sizeof(before)];
    avr_eeprom_desc_t ee = {.ee = before, .size = sizeof(before)};
    if (cpu->e2end + 1 != sizeof(before) || counting)
        exit(1);
    command("G92 X10");
    check_scale(10);
    command("M92 X40");
    check_scale(20);
    avr_ioctl(cpu, AVR_IOCTL_EEPROM_GET, &ee);
    const char *pair[] = {"M502", "M500"};
    for (unsigned i = 0; i < 2; ++i) {
        command(pair[i]);
        run(cpu->frequency);
        check_scale(20);
        /* A skipped or short simulator read must also fail the comparison. */
        for (size_t j = 0; j < sizeof(before); ++j)
            after[j] = (uint8_t)~before[j];
        ee.ee = after;
        avr_ioctl(cpu, AVR_IOCTL_EEPROM_GET, &ee);
        if (memcmp(before, after, sizeof(before))) {
            fprintf(stderr, "EEPROM comparison failed after %s\n", pair[i]);
            exit(1);
        }
        printf("%s: scale still changed, %zu EEPROM bytes unchanged\n", pair[i], sizeof(before));
    }
}

static void check_move(int stop)
{
    deneb_motion_policy_t policy;
    if (stop)
        deneb_motion_policy_abort(&policy, false);
    else
        deneb_motion_policy_pause(&policy);
    if (!policy.count || strcmp(policy.commands[0], stop ? "M401" : "M400"))
        exit(1);

    /* Two simulated millimetres at 80 steps/mm. Intervene 200 ms into
     * the second-long move, well after the move's own early ACK. */
    unsigned start = pulses;
    counting = 1;
    command(stop ? "G1 X4 F120" : "G1 X2 F120");
    unsigned early = pulses;
    run(cpu->frequency / 5);
    if (pulses <= early || pulses >= start + 160) {
        fprintf(stderr, "Expected active X move, steps %u -> %u -> %u\n", start, early, pulses);
        exit(1);
    }
    printf("TX %s at X step %u\n", policy.commands[0], pulses);
    command(policy.commands[0]);
    counting = 0;
    if (stop ? pulses >= start + 160 : pulses != start + 160) {
        fprintf(stderr, "Unexpected %s completion after %u steps\n",
                policy.commands[0], pulses - start);
        exit(1);
    }
    for (size_t i = 1; i < policy.count; i++)
        command(policy.commands[i]);

    /* Check the logical and counted positions immediately and again
     * after the original move would have finished. */
    for (unsigned i = 0; i < 2; i++) {
        command("M114");
        const char *actual = strstr(reply, "count X:");
        double x, count;
        if (!actual || sscanf(reply, "X:%lf", &x) != 1 ||
            sscanf(actual, "count X:%lf", &count) != 1 ||
            !(fabs(x * 80 - pulses) <= 0.41 && fabs(count * 80 - pulses) <= 0.41)) {
            fprintf(stderr, "Position mismatch at step %u: %s\n", pulses, reply);
            exit(1);
        }
        if (!i)
            run(cpu->frequency);
    }
}
#endif

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "stock") && strcmp(argv[1], "reference")))
        return 2;
    int stock = !strcmp(argv[1], "stock");
    FILE *app = fopen(stock ? "stock.bin" : "reference.bin", "rb");
    cpu = avr_make_mcu_by_name("atmega2560");
    if (!app || !cpu || avr_init(cpu))
        return 1;
    cpu->frequency = 16000000;
    cpu->vcc = cpu->avcc = cpu->aref = 5000;
    cpu->codeend = fread(cpu->flash, 1, cpu->flashend + 1, app);
    if (!feof(app) || ferror(app) || fclose(app))
        return 1;
    connect_board();
    run(40000000);
    puts(reply);
    if (!strstr(reply, "LOG:Marlin started\n") || !strstr(reply, "\nq000F98\n"))
        return 1;

    const char *commands[] = {"M115", "M105", "M114"};
    const char *expected[] = {
        stock ? " PCB_ID:4 BUILD:\"Apr  4 2022 13:13:25\"\n" :
                " MACHINE_TYPE:E2 PCB_ID:4 BUILD:\"Feb 19 2021 07:44:53\"\n",
        "T0:23.1/0.0@0f65535/0 B23.1/0.0@0t1/23\n",
        stock ? "X:0.00 Y:0.00 Z:0.00 E:0.00 R0:0.000 count " :
                "X:0.00Y:0.00Z:0.00E:0.00 count "
    };
    const char *acks[] = {"\no000FF8\n", "\no010F93\n", "\no020F2E\n"};
    for (unsigned seq = 0; seq < 3; ++seq) {
        send_frame(seq, commands[seq]);
        run(2000000);
        printf("%s\n%s", commands[seq], reply);
        if (strncmp(reply, expected[seq], strlen(expected[seq])) || !strstr(reply, acks[seq]))
            return 1;
    }
#ifdef DENEB_TEST_PLANNER
    command("G90");
    check_move(0);
    check_move(1);
    check_defaults();
#endif
    avr_terminate(cpu);
    return 0;
}
