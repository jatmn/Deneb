/* SPDX-FileCopyrightText: 2026 Deneb contributors
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial timing on the upstream Mega2560 sample in simavr. No serial
 * device, motion command, heater command or controller programming. */
#include "marlin_reply.h"
#include <simavr/sim_avr.h>
#include <simavr/sim_io.h>
#include <simavr/avr_adc.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_uart.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IRQ(bus, index) avr_io_getirq(cpu, (bus), (index))
static avr_t *cpu;
static char output[4096];
static size_t used;
static uint32_t stop_pc;
static uint64_t stop_cycle;
static unsigned stops;
static bool advanced;

static void receive(avr_irq_t *irq, uint32_t value, void *user)
{
    (void)irq;
    (void)user;
    if (!value || value > 127 || used + 1 >= sizeof(output))
        exit(1);
    if (value != '\r') output[used++] = (char)value;
    output[used] = 0;
}

static void watch_pin(avr_irq_t *irq, uint32_t value, void *user)
{
    (void)user;
    if (value & 1) {
        fprintf(stderr, "Unexpected heater or step pulse at %s\n", irq->name);
        exit(1);
    }
}

static void advance(unsigned cycles)
{
    avr_cycle_count_t end = cpu->cycle + cycles;
    while (cpu->cycle < end) {
        if (cpu->pc == stop_pc) {
            if (!stops++) stop_cycle = cpu->cycle;
        }
        int state = avr_run(cpu);
        if (state == cpu_Done || state == cpu_Crashed) exit(1);
    }
}

static void setup(void)
{
    /* RAMPS 1.4 EFB steps D54,60,46,26, heaters D10 and D8 */
    const char ports[] = "FFLABH";
    const int pins[] = {0, 6, 3, 4, 4, 5};
    for (unsigned i = 0; ports[i]; ++i)
        avr_irq_register_notify(IRQ(AVR_IOCTL_IOPORT_GETIRQ(ports[i]), pins[i]), watch_pin, NULL);

    /* simavr 1.6 has eight analog sample slots. Map ADC13 and ADC14
     * into unused low-bank slots, close to 25 C. */
    for (avr_io_t *io = cpu->io_port; io; io = io->next) {
        if (strcmp(io->kind, "adc")) continue;
        avr_adc_t *adc = (avr_adc_t *)io;
        for (size_t i = 0; i < sizeof(adc->muxmode) / sizeof(adc->muxmode[0]); ++i)
            if (adc->muxmode[i].kind == ADC_MUX_SINGLE)
                adc->muxmode[i].src &= 7;
    }
    for (int i = 5; i <= 6; ++i)
        avr_raise_irq(IRQ(AVR_IOCTL_ADC_GETIRQ, i), 4780);
    uint32_t flags = 0;
    avr_ioctl(cpu, AVR_IOCTL_UART_SET_FLAGS('0'), &flags);
    avr_irq_register_notify(IRQ(AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_OUTPUT), receive, NULL);
}

static void send_text(const char *request)
{
    for (; *request; ++request) {
        avr_raise_irq(IRQ(AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_INPUT), *request);
        advance(1000);
    }
}

static void exchange(const char *command, unsigned cycles)
{
    used = 0;
    output[0] = 0;
    send_text(command);
    advance(cycles);
    printf("%s%s", command, output);
}

/* Check all replies in order, including queue depth while a dwell fills
 * the four-slot ring. A planner with no moves reports 15 free slots. */
static void expect_acks(int line, const char *depths)
{
    assert(!strstr(output, "Error:"));
    const char *p = output;
    while (*p) {
        const char *end = strchr(p, '\n');
        assert(end);
        size_t n = (size_t)(end + 1 - p);
        if (!strncmp(p, "ok", 2)) {
            assert(*depths);
            deneb_marlin_reply_t r = deneb_marlin_parse_reply(p, n);
            if (advanced) {
                assert(r.kind == DENEB_MARLIN_ADVANCED_OK);
                assert(r.has_line == (line != 0) && r.line == line);
                assert(r.planner_free == 15 && r.command_free == *depths - '0');
            } else {
                assert(r.kind == DENEB_MARLIN_PLAIN_OK);
            }
            ++depths;
        }
        p += n;
    }
    assert(!*depths);
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    advanced = !strcmp(argv[3], "advanced");
    stop_pc = strtoul(argv[2], NULL, 16);
    FILE *app = fopen(argv[1], "rb");
    cpu = avr_make_mcu_by_name("atmega2560");
    if (!stop_pc || !app || !cpu || avr_init(cpu)) return 1;
    cpu->frequency = 16000000;
    cpu->vcc = cpu->avcc = cpu->aref = 5000;
    cpu->codeend = fread(cpu->flash, 1, cpu->flashend + 1, app);
    if (stop_pc >= cpu->codeend || !feof(app) || ferror(app) || fclose(app)) return 1;
    setup();
    advance(1000000);
    /* simavr 1.6 can lose the read-only data-register-empty bit when
     * Marlin selects double speed. Restore it once on an idle USART0
     * before the first transmit. Subsequent bytes use normal UART timing. */
    if (!used && (cpu->data[0xc1] & 8)) cpu->data[0xc0] |= 0x20;
    advance(39000000);
    assert(!strncmp(output, "start\n", 6) && strstr(output, "Marlin 2.1.2.8\n"));
    assert(!strstr(output, "Error:"));

    exchange("N1 M115*39\n", 1300000);
    assert(strstr(output, advanced ? "Cap:EMERGENCY_PARSER:1\n" : "Cap:EMERGENCY_PARSER:0\n"));
    expect_acks(1, "3");
    exchange("N1 M115*39\n", 1300000);
    assert(!used); /* Recently accepted duplicate is silently dropped. */
    exchange("N2 M114*0\n", 1300000);
    assert(!strcmp(output, "Error:checksum mismatch, Last Line: 1\nResend: 2\nok\n"));
    const char *resend = strstr(output, "Resend:");
    const char *trailer = strchr(resend, '\n') + 1;
    deneb_marlin_reply_t r = deneb_marlin_parse_reply(resend, (size_t)(trailer - resend));
    assert(r.kind == DENEB_MARLIN_RESEND && r.line == 2);
    assert(deneb_marlin_parse_reply(trailer, strlen(trailer)).kind == DENEB_MARLIN_PLAIN_OK);
    exchange("N2 M114*37\n", 1300000);
    assert(strstr(output, "X:0.00 Y:0.00 Z:0.00 E:0.00 "));
    expect_acks(2, "3");
    exchange("M105\n", 1300000);
    assert(!strcmp(output, "ok T:25.00 /0.00 B:25.00 /0.00 @:0 B@:0\n"));
    assert(deneb_marlin_parse_reply(output, used).kind == DENEB_MARLIN_UNKNOWN);

    exchange("G4 P100\n", 160000);
    assert(!used);
    exchange("M114\nM114\nM114\n", 4000000);
    expect_acks(0, "0123");

    exchange("G4 P500\n", 320000);
    assert(!used);
    exchange("M114\nM114\nM114\n", 80000);
    assert(!used);
    send_text("M410");
    assert(!stops);
    uint64_t start = cpu->cycle;
    exchange("\n", 52000000);
    assert(stop_cycle > start);
    double ms = (stop_cycle - start) / 16000.0;
    printf("%s M410 newline to first Planner::quick_stop entry %.4f ms (%u calls)\n",
           argv[3], ms, stops);
    assert(advanced ? ms < 10 : (ms > 400 && ms < 550));
    expect_acks(0, "00123");
    avr_terminate(cpu);
    return 0;
}
