/*
 * async_demo — timers and jobs inside the event loop.
 *
 * The loop waits forever (fdk_wait_event(&ev, -1)) and still animates: a
 * 16 ms timer changes the state from its callback, and every time it
 * fired the wait returns an FDK_EVENT_TICK — the loop's cue to draw.
 * A job counts primes on a worker thread; its callback stores the result
 * and the tick that follows it puts that on screen, while the window
 * keeps animating. Click to run the job again; Escape quits.
 *
 * --frames N exits once the timer fired N times (the self-test checks
 * the knob at the position this prints and the job's result).
 */
#include "args.h"

#define BG      FDK_RGB(0x0E, 0x0E, 0x14)
#define TEXT    FDK_RGB(0xEC, 0xEC, 0xF0)
#define DIM     FDK_RGB(0x8A, 0x8A, 0x98)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define TRACK   FDK_RGB(0x24, 0x24, 0x30)
#define BUSY    FDK_RGB(0xF0, 0xB4, 0x29)
#define DONE    FDK_RGB(0x3F, 0xD0, 0x68)

#define BAR_X 24
#define BAR_Y 124 /* the knob's centre line */
#define BAR_W 592
#define KNOB_R 8
#define DOT_X  32
#define DOT_Y  200
#define LIMIT  2000000

/* the timer's state: changed on the main thread from its callback */
static unsigned ticks;

/* the job: the worker fills count, the callback (main thread) copies it
 * out and frees the request — FDK frees the job itself after the
 * callback (see fdk_job_run), so the handle is never kept */
struct primes {
    int limit;
    int id;
    int count;
};

static struct {
    int id, limit, count, ms;
    uint64_t started;
    bool running, ran;
} result;

static void on_frame(void *user)
{
    (void)user;
    ticks++;
}

static void count_primes(void *user) /* worker thread */
{
    struct primes *p = user;
    unsigned char *sieve = calloc((size_t)p->limit, 1);
    if (!sieve) {
        p->count = -1;
        return;
    }
    int n = 0;
    for (int i = 2; i < p->limit; i++) {
        if (sieve[i])
            continue;
        n++;
        /* Windows' long is 32-bit: i*i overflows past ~46340 and the
         * sign-extended sieve index walks far outside the allocation */
        for (long long j = (long long)i * i; j < p->limit; j += i)
            sieve[j] = 1;
    }
    free(sieve);
    p->count = n;
}

static void on_primes(void *user) /* main thread */
{
    struct primes *p = user;
    result.id = p->id;
    result.limit = p->limit;
    result.count = p->count;
    result.ms = (int)(fdk_time_ms() - result.started);
    result.running = false;
    result.ran = true;
    free(p);
}

static void start_job(void)
{
    struct primes *p = malloc(sizeof(*p));
    if (!p)
        return;
    p->limit = LIMIT;
    p->id = result.id + 1;
    p->count = -1;
    result.running = true;
    result.started = fdk_time_ms();
    if (!fdk_job_run(count_primes, on_primes, p)) {
        free(p);
        result.running = false;
    }
}

/* the knob's centre: one 3 px step per tick, wrapping every 200 */
static double knob_x(void)
{
    return BAR_X + KNOB_R + (ticks % 200) * 3;
}

static void draw(fdk_window *win, fdk_font *title, fdk_font *text)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_canvas_clear(cv, BG);
    int top;
    fdk_window_content_rect(win, NULL, &top, NULL, NULL);

    fdk_canvas_draw_text(cv, title, BAR_X, top + 46, "Timers and jobs", -1, TEXT);
    fdk_canvas_draw_text(cv, text, BAR_X, top + 80,
                         "The loop waits forever: a 16 ms timer's tick "
                         "redraws. Click runs the job again.", -1, DIM);

    char line[96];
    snprintf(line, sizeof(line), "tick %u", ticks);
    fdk_canvas_draw_text(cv, text, BAR_X, top + 106, line, -1, ACCENT);

    fdk_canvas_fill_round_rect(cv, BAR_X, top + BAR_Y - 3, BAR_W, 6, 3, TRACK);
    fdk_canvas_fill_disc(cv, knob_x(), top + BAR_Y, KNOB_R, ACCENT);

    fdk_canvas_draw_text(cv, text, BAR_X, top + 170,
                         "A job on a worker thread counts primes:", -1,
                         DIM);
    fdk_canvas_fill_disc(cv, DOT_X, top + DOT_Y, 7, result.running ? BUSY : DONE);
    if (result.running)
        snprintf(line, sizeof(line), "counting the primes below %d ...",
                 result.limit);
    else if (!result.ran)
        snprintf(line, sizeof(line), "click to count the primes below %d",
                 LIMIT);
    else
        snprintf(line, sizeof(line), "%d primes below %d in %d ms (job %d)",
                 result.count, result.limit, result.ms, result.id);
    fdk_canvas_draw_text(cv, text, BAR_X + 26, top + DOT_Y + 5, line, -1,
                         result.running ? BUSY : TEXT);
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_window_desc desc = {
        .width = 640,
        .height = 300,
        .min_width = 640, .min_height = 240,
        .title = "FDK async: timers and jobs",
        .app_id = "org.fadeddream.fdk.async",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    fdk_font *title = args.font ? fdk_font_load(args.font, 0, 22)
                                : fdk_font_load_default(22);
    fdk_font *text = args.font ? fdk_font_load_px(args.font, 0, 15)
                               : fdk_font_load_default_px(15);
    if (!title || !text) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }

    printf("backend: %s\n", fdk_backend_name());

    /* every 16 ms: the wait returns a tick each time this fired */
    fdk_timer timer = fdk_timer_every(16, on_frame, NULL);
    if (timer == FDK_TIMER_NONE) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(title);
        fdk_font_destroy(text);
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    start_job();

    unsigned frames = 0;
    while (!fdk_window_should_close(win)) {
        draw(win, title, text);
        fdk_window_present(win);
        frames++;
        if (args.frames > 0 && !args.wait_close && ticks >= (unsigned)args.frames)
            break;

        fdk_event ev;
        if (!fdk_wait_event(&ev, -1)) /* until the next tick or input */
            break;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
        if (ev.type == FDK_EVENT_POINTER_BUTTON && ev.as.button.down &&
            ev.as.button.button == FDK_BUTTON_LEFT && !result.running)
            start_job();
    }
    fdk_timer_cancel(timer);

    printf("async: ticks %u, frames %u, job %s\n", ticks, frames,
           result.ran ? "done" : "still running");
    if (result.ran)
        printf("async: %d primes below %d in %d ms\n", result.count,
               result.limit, result.ms);
    printf("knob %d %d\n", (int)(knob_x() + 0.5), BAR_Y);
    printf("dot %d %d\n", DOT_X, DOT_Y);

    bool ok = true;
    if (args.dump &&
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        ok = false;
    }
    fdk_font_destroy(title);
    fdk_font_destroy(text);
    fdk_window_destroy(win);
    fdk_shutdown();
    return ok ? 0 : 1;
}
