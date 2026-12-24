/* SPDX-License-Identifier: MPL-2.0 */
/* The end of a job, from its last line to Complete, over the serial link. */
#include "fake_connect.h"

static const char path[] = "finish.gcode";

typedef struct {
    double x, y;
    const char *after; /* lines after the last move */
    double nozzle;     /* 210 if zero */
    bool relative_e, hide_position;
    bool straight, kept; /* no sideways move, no retract at all */
} finish_case_t;

static size_t print_job(fake_connect_t *f, deneb_print_service_t *svc, const char *last)
{
    char frame[128], reply[256];
    snprintf(frame, sizeof(frame),
             "JOB<{\"file\":\"%s\"}", path);
    assert(!fake_send(svc, frame, reply, sizeof(reply)));
    size_t from = f->count;
    for (int i = 0; i < 400 && svc->status.state != DENEB_PRINT_STATE_COMPLETE; ++i) {
        fake_turn(f, svc, 50);
        fake_heat(f);
        assert(svc->status.state != DENEB_PRINT_STATE_ERROR);
    }
    assert(svc->status.state == DENEB_PRINT_STATE_COMPLETE);
    size_t end = fake_find(f, from, last);
    assert(end < f->count);
    return end + 1;
}

/* Finish one job and follow each step. */
static void check_job(fake_connect_t *f, deneb_print_service_t *svc, const finish_case_t *c)
{
    char last[64];
    FILE *file = fopen(path, "w");
    assert(file);
    snprintf(last, sizeof(last), "G1 X%g Y%g Z10 E1.5", c->x, c->y);
    fprintf(file, "M190 S60\nM109 S%g\nG1 Z10 F9000\n%s\n%s\n%s", c->nozzle ? c->nozzle : 210,
            c->relative_e ? "M83" : "M82", last, c->after ? c->after : "");
    assert(!fclose(file));
    f->hide_position = c->hide_position;
    double fed = f->fed;
    size_t i = fake_find(f, print_job(f, svc, last), "M400");
    /* The next job starts with the filament where this one left it, with or
     * without a prime of its own, and nothing ran past the end of an axis. */
    assert(fabs(f->fed - fed - 1.5) < 0.001);
    assert(f->least[0] >= 0 && f->least[1] >= 0 && f->most[0] <= 223 && f->most[1] <= 220);

    /* Once more up to the end of the print. */
    fake_connect_t head = {.current = {200}, .feed = 1500};
    char none[128];
    assert(i < f->count);
    for (size_t n = 0; n <= i; ++n)
        fake_run(&head, f->log[n], none, sizeof(none));
    double x = head.at[0], y = head.at[1];
    head.seconds = 0;
    assert(head.at[2] == 10);
    /* The queued moves of the print end while the nozzle is still hot. Then
     * both heaters go off before anything else moves. */
    assert(!strcmp(f->log[i + 1], "M104 S0") && !strcmp(f->log[i + 2], "M140 S0"));
    /* Then the filament comes back while the head moves aside. */
    size_t home = fake_find(f, i, "G28 X Y"), pull = i + 3;
    assert(home < f->count);
    while (pull < home && !strchr(f->log[pull], 'E'))
        fake_run(&head, f->log[pull++], none, sizeof(none));
    if (c->kept) {
        /* Too cold to give the filament back, so it stays where it is. */
        assert(pull == home && head.at[0] == x && head.at[1] == y && head.at[2] == 13);
    } else {
        assert(pull < home && head.at[0] == x && head.at[1] == y && head.at[2] == 10);
        head.fed = 0;
        fake_run(&head, f->log[pull], none, sizeof(none));
        assert(fabs(head.fed + 6.5) < 0.001 && head.at[2] == 10);
        if (c->straight) {
            assert(head.at[0] == x && head.at[1] == y);
        } else {
            assert(fabs(head.at[0] - x) >= 5 && fabs(head.at[1] - y) >= 5);
            assert(head.at[0] >= 0 && head.at[0] <= 223);
            assert(head.at[1] >= 0 && head.at[1] <= 220);
        }
        /* The plate drops 3 mm before the head crosses the part to go home. */
        for (size_t n = pull + 1; n < home; ++n)
            fake_run(&head, f->log[n], none, sizeof(none));
        assert(head.at[2] == 13 && head.fed < -6);
    }
    /* The file's last speed never sets the pace of the way out. */
    assert(head.seconds < 1);
    assert(fake_find(f, home, "G28 Z") < f->count);
    assert(!strcmp(f->log[f->count - 1], "M84") && !f->relative);
    assert(!f->target[0] && !f->target[1]);
}

static void check_finish(finish_case_t c)
{
    fake_connect_t f;
    deneb_print_service_t svc;
    fake_start(&f, &svc);
    f.idle_loss = 19;
    check_job(&f, &svc, &c);
    fake_stop(&f, &svc);
}

/* The next job homes, so what the last one did to the origin is gone. */
static void check_next_job(void)
{
    fake_connect_t f;
    deneb_print_service_t svc;
    fake_start(&f, &svc);
    check_job(&f, &svc, &(finish_case_t){.x = 223, .y = 105, .after = "G92 X0\n", .straight = true});
    check_job(&f, &svc, &(finish_case_t){.x = 223, .y = 105});
    fake_stop(&f, &svc);
}

int main(void)
{
    char dir[] = "./finish-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    static const finish_case_t cases[] = {
        {.x = 0, .y = 0},
        {.x = 223, .y = 0, .relative_e = true},
        {.x = 0, .y = 220},
        {.x = 223, .y = 220, .relative_e = true},
        {.x = 110, .y = 105},
        {.x = 30, .y = 3, .relative_e = true},
        {.x = 110, .y = 105, .hide_position = true, .straight = true},
        /* A shifted origin hides which way the middle is. */
        {.x = 223, .y = 105, .after = "G92 X0\n", .straight = true},
        {.x = 110, .y = 220, .after = "G92Y0 E0\n", .straight = true},
        {.x = 223, .y = 105, .after = "G92 X0\nG28 Y\n", .straight = true},
        {.x = 223, .y = 105, .after = "G28 X200\n", .straight = true},
        {.x = 223, .y = 220, .after = "G92 E0\n"},
        {.x = 223, .y = 220, .after = "G92\n"},
        /* The controller reads capital letters only. */
        {.x = 223, .y = 220, .after = "G92 x0\n"},
        {.x = 223, .y = 105, .after = "G92 X0\nG28 X\n"},
        {.x = 223, .y = 105, .after = "G92 X0 Y0\nG28\nG1 Z10\n"},
        /* The controller feeds nothing below 170, and homing takes time. */
        {.x = 110, .y = 105, .nozzle = 190},
        {.x = 110, .y = 105, .nozzle = 189, .kept = true},
        {.x = 110, .y = 105, .nozzle = 180, .kept = true},
        {.x = 110, .y = 105, .nozzle = 189, .after = "G1 F6\n", .kept = true},
        {.x = 223, .y = 105, .after = "G92 X0\nG1 F6\n", .straight = true},
        {.x = 110, .y = 105, .after = "G1 F6\n"},
        /* As Cura ends a file: the nozzle cools before the last moves end. */
        {.x = 110, .y = 105, .nozzle = 205, .after = "M104 S0\n", .kept = true},
        {.x = 110, .y = 105, .nozzle = 215, .after = "M104 S0\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        check_finish(cases[i]);
    check_next_job();
    assert(!unlink(path) && !chdir("..") && !rmdir(dir));
    return 0;
}
