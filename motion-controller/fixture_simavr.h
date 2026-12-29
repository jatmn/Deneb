/* SPDX-FileCopyrightText: 2026 Deneb contributors
 * SPDX-License-Identifier: GPL-3.0-or-later */
/* Both probes run a single Mega2560. Each provides its own UART reply bound. */
#include <simavr/sim_avr.h>
#include <simavr/sim_io.h>
#include <simavr/avr_adc.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_uart.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IRQ(bus, index) avr_io_getirq(cpu, (bus), (index))
static avr_t *cpu;
static char reply[REPLY_CAP];
static size_t used;

static int load_mega(const char *image, const uint32_t *watch_pc)
{
    FILE *app = fopen(image, "rb");
    cpu = avr_make_mcu_by_name("atmega2560");
    if ((watch_pc && !*watch_pc) || !app || !cpu || avr_init(cpu)) return 1;
    cpu->frequency = 16000000;
    cpu->vcc = cpu->avcc = cpu->aref = 5000;
    cpu->codeend = fread(cpu->flash, 1, cpu->flashend + 1, app);
    return (watch_pc && *watch_pc >= cpu->codeend) || !feof(app) || ferror(app) || fclose(app);
}

/* simavr 1.6 has eight analog samples. Route the high bank into unused
 * low slots before conversion without changing the simulated flash. */
static void map_adc(void)
{
    for (avr_io_t *io = cpu->io_port; io; io = io->next) {
        if (strcmp(io->kind, "adc")) continue;
        avr_adc_t *adc = (avr_adc_t *)io;
        for (size_t i = 0; i < sizeof(adc->muxmode) / sizeof(adc->muxmode[0]); ++i)
            if (adc->muxmode[i].kind == ADC_MUX_SINGLE)
                adc->muxmode[i].src &= 7;
    }
}

static void receive(avr_irq_t *irq, uint32_t value, void *user)
{
    (void)irq;
    (void)user;
    if (!value || value > 127 || used + 1 >= sizeof(reply))
        exit(1);
    if (value != '\r') reply[used++] = (char)value;
    reply[used] = 0;
}

static void run_instruction(void)
{
    int state = avr_run(cpu);
    if (state == cpu_Done || state == cpu_Crashed) exit(1);
}
