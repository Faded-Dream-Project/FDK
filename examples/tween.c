/*
 * tween.c — property animation, an animated state machine and a
 * coordinated layout change, on public headers only.
 *
 * A knob object (an fdk_object with numeric properties) holds where a
 * ball sits (x, 0..1) and how opaque it is (opacity, 0..1). "Move"
 * tweens both on the window's frame clock: every step is an ordinary
 * property write, so the "notify" handler that repaints the stage sees
 * the ball travel. A state machine with three states (dim, bright, off)
 * assigns the opacity and the count of lit lamps; its transitions
 * animate, and a click on a lamp button sends the machine an event.
 * "Collapse" folds the side panel: the layout animation moves the stage
 * and the panel on one clock. Reduced motion (FDK_REDUCE_MOTION=1)
 * ends every animation at once.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include <fdk/fdk.h>

#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the knob: an object with tweenable properties ------------------- */

typedef struct {
    fdk_object object;
} knob;

static bool unit(fdk_value *v, void *user)
{
    (void)user;
    if (v->v.d < 0)
        v->v.d = 0;
    if (v->v.d > 1)
        v->v.d = 1;
    return true;
}

static fdk_type_id knob_type(void)
{
    static fdk_type_id id = FDK_TYPE_INVALID;
    if (id == FDK_TYPE_INVALID) {
        id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION, .name = "example_knob",
            .parent = FDK_TYPE_OBJECT, .instance_size = sizeof(knob) });
        if (id == FDK_TYPE_INVALID)
            return id;
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "x", .type = FDK_VALUE_DOUBLE,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE, .validate = unit });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "opacity", .type = FDK_VALUE_DOUBLE,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE, .validate = unit });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "lamps", .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE });
    }
    return id;
}

static double knob_double(fdk_object *o, const char *name)
{
    fdk_value v;
    if (fdk_object_get_property(o, name, &v) != 0)
        return 0;
    double d = fdk_value_as_double(&v);
    fdk_value_clear(&v);
    return d;
}

static void knob_set(fdk_object *o, const char *name, double d)
{
    fdk_value v;
    fdk_value_set_double(&v, d);
    fdk_object_set_property(o, name, &v);
}

/* ---- the application --------------------------------------------------- */

typedef struct {
    fdk_window *win;
    fdk_widget *stage, *panel, *status;
    fdk_object *knob;
    fdk_tween *tween;
    fdk_state_machine *machine;
    int panel_width; /* the side panel's measured width */
    bool collapsed;
    double target;   /* where "Move" sends the ball */
} app;

static app a;

static void status_line(const char *text)
{
    fdk_widget_set_text(a.status, text);
}

/* the stage: a ball at the knob's x, as opaque as the knob says */
static void stage_measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w; (void)user;
    *width = 200;
    *height = 120;
}

static void stage_draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)user;
    int x, y, width, height;
    fdk_widget_rect(w, &x, &y, &width, &height);
    fdk_canvas_fill_rect(cv, x, y, width, height, FDK_RGB(0x1c, 0x1c, 0x24));
    double px = knob_double(a.knob, "x"), opacity = knob_double(a.knob, "opacity");
    int cx = x + 20 + (int)((width - 40) * px), cy = y + height / 2;
    fdk_canvas_set_opacity(cv, 0.25 + 0.75 * opacity);
    fdk_canvas_fill_circle(cv, cx, cy, 14, FDK_RGB(0x40, 0x80, 0xff));
    fdk_canvas_set_opacity(cv, 1);
    /* the lamps: as many as the state says, lit */
    int lamps = (int)knob_double(a.knob, "lamps");
    for (int i = 0; i < 5; i++)
        fdk_canvas_fill_circle(cv, x + 20 + i * 18, y + height - 16, 5,
                               i < lamps ? FDK_RGB(0xf0, 0xc0, 0x30) : FDK_RGB(0x50, 0x50, 0x58));
    if (focused)
        fdk_canvas_draw_rect(cv, x, y, width, height, FDK_RGB(255, 215, 95));
}

static void stage_describe(fdk_widget *w, fdk_a11y_node *node, void *user)
{
    (void)w; (void)user;
    snprintf(node->name, sizeof node->name, "Ball at %d%%, opacity %d%%",
             (int)(knob_double(a.knob, "x") * 100), (int)(knob_double(a.knob, "opacity") * 100));
}

/* every property write repaints the stage (the tween's steps included) */
static void knob_notify(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_property_event *ev = event;
    if (strcmp(ev->name, "x") == 0 || strcmp(ev->name, "opacity") == 0 ||
        strcmp(ev->name, "lamps") == 0)
        fdk_widget_invalidate(a.stage);
}

static void tween_done(fdk_tween *t, void *user)
{
    (void)t; (void)user;
    char line[96];
    snprintf(line, sizeof line, "The ball reached %d%%", (int)(knob_double(a.knob, "x") * 100));
    status_line(line);
}

/* the side panel: a narrow strip when collapsed, a label when not */
static void panel_measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w; (void)user;
    *width = a.panel_width;
    *height = 60;
}

static void panel_draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)user;
    int x, y, width, height;
    fdk_widget_rect(w, &x, &y, &width, &height);
    fdk_canvas_fill_rect(cv, x, y, width, height, FDK_RGB(0x2a, 0x2a, 0x38));
    if (focused)
        fdk_canvas_draw_rect(cv, x, y, width, height, FDK_RGB(255, 215, 95));
}

static void on_move(fdk_widget *w, void *user)
{
    (void)w; (void)user;
    a.target = a.target > 0.5 ? 0.1 : 0.9;
    fdk_tween_to(a.tween, a.knob, "x", a.target);
    fdk_tween_to(a.tween, a.knob, "opacity", a.target > 0.5 ? 1 : 0.4);
    fdk_tween_run(a.tween, 0.6, (fdk_curve){ 0, 0, 0.2, 1 }); /* decelerate */
    status_line("Moving");
}

/* the machine's event for a button: "dim", "bright" or "off" */
static void on_state(fdk_widget *w, void *user)
{
    (void)w;
    fdk_state_machine_send(a.machine, user);
    char line[96];
    snprintf(line, sizeof line, "State: %s%s", fdk_state_machine_state(a.machine),
             fdk_state_machine_animating(a.machine) ? " (animating)" : "");
    status_line(line);
}

static void on_collapse(fdk_widget *w, void *user)
{
    (void)w; (void)user;
    a.collapsed = !a.collapsed;
    a.panel_width = a.collapsed ? 12 : 110;
    fdk_widget_invalidate(a.panel);
    fdk_widget_set_text(w, a.collapsed ? "Expand" : "Collapse");
    status_line(a.collapsed ? "The panel folds away" : "The panel comes back");
}

static void on_transition(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_machine_event *ev = event;
    char line[96];
    snprintf(line, sizeof line, "%s --%s--> %s", ev->from, ev->event, ev->to);
    status_line(line);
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
        .title = "FDK tweens",
        .width = 560,
        .height = 300,
        .app_id = "org.fadeddream.fdk.tween",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    a.win = win;
    a.panel_width = 110;

    /* the knob starts at the left, half opaque, two lamps */
    a.knob = fdk_object_new(knob_type());
    if (!a.knob) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    knob_set(a.knob, "x", 0.1);
    knob_set(a.knob, "opacity", 0.5);
    knob_set(a.knob, "lamps", 2);
    fdk_signal_connect(a.knob, "notify", knob_notify, NULL);

    /* the tree: a row of buttons, then [panel][stage], then the status */
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 10);
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_START, 8, 0);
    fdk_widget *move = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(move, "Move");
    fdk_widget_set_handlers(move, &(fdk_widget_handlers){ .on_click = on_move }, NULL);
    const char *events[] = { "dim", "bright", "off" };
    for (int i = 0; i < 3; i++) {
        fdk_widget *b = fdk_widget_add(row, FDK_W_BUTTON);
        fdk_widget_set_text(b, events[i]);
        fdk_widget_set_handlers(b, &(fdk_widget_handlers){ .on_click = on_state },
                                (void *)events[i]);
    }
    fdk_widget *collapse = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(collapse, "Collapse");
    fdk_widget_set_handlers(collapse, &(fdk_widget_handlers){ .on_click = on_collapse }, NULL);
    fdk_widget *body = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(body, FDK_DIR_H, FDK_ALIGN_FILL, 8, 0);
    a.panel = fdk_widget_add(body, FDK_W_CUSTOM);
    fdk_custom_hooks panel_hooks = { .measure = panel_measure, .draw = panel_draw };
    fdk_widget_set_custom(a.panel, &panel_hooks, NULL);
    a.stage = fdk_widget_add(body, FDK_W_CUSTOM);
    fdk_custom_hooks stage_hooks = { .measure = stage_measure, .draw = stage_draw,
                                     .describe = stage_describe };
    fdk_widget_set_custom(a.stage, &stage_hooks, NULL);
    fdk_widget_set_expand(a.stage, true);
    a.status = fdk_widget_add(root, FDK_W_LABEL);
    status_line("Move the ball, change the state, fold the panel");

    /* the animations */
    a.tween = fdk_tween_new(win);
    fdk_tween_on_done(a.tween, tween_done, NULL);
    a.machine = fdk_state_machine_new("dim");
    fdk_state_machine_add(a.machine, "dim", "bright", "bright");
    fdk_state_machine_add(a.machine, "bright", "off", "off");
    fdk_state_machine_add(a.machine, "off", "dim", "dim");
    fdk_state_machine_add(a.machine, "*", "dim", "dim");
    fdk_state_machine_add(a.machine, "dim", "off", "off");
    fdk_state_machine_add(a.machine, "off", "bright", "bright");
    fdk_state_machine_add(a.machine, "bright", "dim", "dim");
    fdk_state_machine_assign(a.machine, "dim", a.knob, "opacity",
                             &(fdk_value){ .type = FDK_VALUE_DOUBLE, .v.d = 0.25 });
    fdk_state_machine_assign(a.machine, "dim", a.knob, "lamps",
                             &(fdk_value){ .type = FDK_VALUE_INT, .v.i = 2 });
    fdk_state_machine_assign(a.machine, "bright", a.knob, "opacity",
                             &(fdk_value){ .type = FDK_VALUE_DOUBLE, .v.d = 1 });
    fdk_state_machine_assign(a.machine, "bright", a.knob, "lamps",
                             &(fdk_value){ .type = FDK_VALUE_INT, .v.i = 5 });
    fdk_state_machine_assign(a.machine, "off", a.knob, "opacity",
                             &(fdk_value){ .type = FDK_VALUE_DOUBLE, .v.d = 0 });
    fdk_state_machine_assign(a.machine, "off", a.knob, "lamps",
                             &(fdk_value){ .type = FDK_VALUE_INT, .v.i = 0 });
    fdk_state_machine_set_animation(a.machine, 0.5, (fdk_curve){ 0, 0, 0.2, 1 }, win);
    fdk_signal_connect((fdk_object *)a.machine, "transition", on_transition, NULL);
    fdk_window_set_layout_animation(win, 300, (fdk_curve){ 0, 0, 0.2, 1 });

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
                if (ev.as.key.sym == FDK_KEY_ESCAPE)
                    fdk_window_request_close(win);
                else if (ev.as.key.codepoint == 'm')
                    on_move(move, NULL);
                else if (ev.as.key.codepoint == 'c')
                    on_collapse(collapse, NULL);
                else if (ev.as.key.codepoint == '1')
                    fdk_state_machine_send(a.machine, "bright");
                else if (ev.as.key.codepoint == '2')
                    fdk_state_machine_send(a.machine, "off");
                else if (ev.as.key.codepoint == '3')
                    fdk_state_machine_send(a.machine, "dim");
            } else {
                fdk_widget_dispatch(win, &ev);
            }
        } while (fdk_next_event(&ev));
    }
    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    fdk_tween_free(a.tween);
    fdk_object_unref((fdk_object *)a.machine);
    fdk_object_unref(a.knob);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
