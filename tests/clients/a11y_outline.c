/* Accessibility outline demo (Phase 4): builds a real widget tree,
 * prints it as an accessibility outline (roles, names, states,
 * geometry — the surface a screen-reader bridge consumes), then
 * drives the keyboard navigation: TAB cycles focus through the
 * interactive widgets, ENTER/SPACE work the focused button/checkbox
 * like a click. Prints every focus change and activation for tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fdk/fdk.h"

static const char *role_name(fdk_widget_type t)
{
    switch (t) {
    case FDK_W_CONTAINER: return "container";
    case FDK_W_BUTTON: return "button";
    case FDK_W_LABEL: return "label";
    case FDK_W_ENTRY: return "entry";
    case FDK_W_CHECKBOX: return "checkbox";
    case FDK_W_RADIO: return "radio";
    case FDK_W_TEXTVIEW: return "textview";
    case FDK_W_LIST: return "list";
    case FDK_W_SCROLLBAR: return "scrollbar";
    case FDK_W_TEXTEDIT: return "textedit";
    case FDK_W_MENUBAR: return "menubar";
    case FDK_W_IMAGE: return "image";
    case FDK_W_OVERLAY: return "overlay";
    case FDK_W_FLOW: return "flow";
    case FDK_W_SLIDER: return "slider";
    case FDK_W_PROGRESS: return "progress";
    case FDK_W_SPIN: return "spin";
    case FDK_W_COMBO: return "combo";
    case FDK_W_SWITCH: return "switch";
    case FDK_W_SPINNER: return "spinner";
    case FDK_W_SEPARATOR: return "separator";
    case FDK_W_GROUPBOX: return "groupbox";
    case FDK_W_STATUSBAR: return "statusbar";
    case FDK_W_TOOLBAR: return "toolbar";
    case FDK_W_EXPANDER: return "expander";
    case FDK_W_LINK: return "link";
    case FDK_W_SPLIT: return "split";
    case FDK_W_TREE: return "tree";
    case FDK_W_TABLE: return "table";
    case FDK_W_CALENDAR: return "calendar";
    case FDK_W_TABS: return "tabs";
    case FDK_W_LEVELBAR: return "levelbar";
    case FDK_W_LCD: return "lcd";
    case FDK_W_INFOBAR: return "infobar";
    case FDK_W_RICHTEXT: return "richtext";
    case FDK_W_TOGGLE: return "toggle";
    case FDK_W_MENUBUTTON: return "menubutton";
    case FDK_W_SPLITBUTTON: return "splitbutton";
    case FDK_W_BUTTONBOX: return "buttonbox";
    case FDK_W_COLORBUTTON: return "colorbutton";
    case FDK_W_FONTBUTTON: return "fontbutton";
    case FDK_W_FILEBUTTON: return "filebutton";
    case FDK_W_DIAL: return "dial";
    case FDK_W_RANGESLIDER: return "rangeslider";
    case FDK_W_KEYSEQ: return "keyseq";
    case FDK_W_STACK: return "stack";
    case FDK_W_REVEALER: return "revealer";
    case FDK_W_FORM: return "form";
    case FDK_W_EMOJICHOOSER: return "emoji";
    case FDK_W_CUSTOM: return "custom";
    }
    return "widget";
}

static void print_outline(fdk_window *win)
{
    int n = fdk_a11y_count(win);
    for (int i = 0; i < n; i++) {
        fdk_a11y_node node;
        if (!fdk_a11y_get(win, i, &node))
            continue;
        char state[96] = "";
        if (!node.enabled)
            snprintf(state + strlen(state), sizeof state - strlen(state),
                     " disabled");
        if (node.focused)
            snprintf(state + strlen(state), sizeof state - strlen(state),
                     " focused");
        if (node.checked)
            snprintf(state + strlen(state), sizeof state - strlen(state),
                     " checked");
        if (node.selected)
            snprintf(state + strlen(state), sizeof state - strlen(state),
                     " selected");
        printf("outline: %*s%s '%s'%s\n", node.depth * 2, "",
               role_name(node.type), node.name, state);
    }
    fflush(stdout);
}

/* the focused node, by tree walk (polled each loop iteration) */
static bool focused_node(fdk_window *win, char out[288])
{
    int n = fdk_a11y_count(win);
    for (int i = 0; i < n; i++) {
        fdk_a11y_node node;
        if (fdk_a11y_get(win, i, &node) && node.focused) {
            snprintf(out, 288, "%s '%s'", role_name(node.type), node.name);
            return true;
        }
    }
    return false;
}

static fdk_widget *g_status;

/* the focused widget, echoed in a label at the top: what a screen
 * reader announces, visible in the demo itself */
static void show_focus(const char *desc)
{
    char buf[320];
    snprintf(buf, sizeof buf, "Focus: %s", desc);
    fdk_widget_set_text(g_status, buf);
}

static void on_click(fdk_widget *w, void *user)
{
    (void)user;
    printf("click: '%s'\n", fdk_widget_text(w));
    fflush(stdout);
}

static void on_change(fdk_widget *w, void *user)
{
    (void)user;
    printf("check: '%s' %d\n", fdk_widget_text(w),
           fdk_widget_checked(w) ? 1 : 0);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
            dump = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            frames = atoi(argv[++i]);
    }

    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = {
        .width = 380,
        .height = 380,
        .title = "FDK a11y outline",
        .app_id = "fdk.a11y_outline",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 8, 6);
    fdk_widget_handlers h = { .on_click = on_click, .on_change = on_change };

    g_status = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(g_status, "Focus: (nothing yet)");
    fdk_widget *label = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(label, "Keyboard: TAB cycles, ENTER/SPACE activate");
    fdk_widget *entry = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_text(entry, "");
    fdk_widget_set_handlers(entry, &h, NULL);
    fdk_widget *ok = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(ok, "OK");
    fdk_widget_set_handlers(ok, &h, NULL);
    fdk_widget *cancel = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(cancel, "Cancel");
    fdk_widget_set_handlers(cancel, &h, NULL);
    fdk_widget *box = fdk_widget_add(root, FDK_W_CHECKBOX);
    fdk_widget_set_text(box, "Remember me");
    fdk_widget_set_handlers(box, &h, NULL);
    fdk_widget *r1 = fdk_widget_add(root, FDK_W_RADIO);
    fdk_widget_set_text(r1, "Low");
    fdk_widget_set_handlers(r1, &h, NULL);
    fdk_widget *r2 = fdk_widget_add(root, FDK_W_RADIO);
    fdk_widget_set_text(r2, "High");
    fdk_widget_set_handlers(r2, &h, NULL);
    fdk_widget *list = fdk_widget_add(root, FDK_W_LIST);
    fdk_widget_list_add(list, "Red");
    fdk_widget_list_add(list, "Green");
    fdk_widget_list_add(list, "Blue");
    fdk_widget_set_size(list, 200, 70);
    fdk_widget *tv = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_text(tv, "A read-only multi-line text view.\nLines wrap.");

    if (getenv("AT_SPI_BUS_ADDRESS")) {
        const char *name = fdk_atspi_export(win,getenv("AT_SPI_BUS_ADDRESS"));
        if (!name) return 1;
        printf("AT-SPI %s\n",name);
        fflush(stdout);
    }
    print_outline(win);

    char last_focus[288] = "";
    fdk_event ev;
    int presented = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        presented++;
        if (frames > 0 && presented >= frames)
            break;
        if (!fdk_wait_event(&ev, frames > 0 ? 16 : -1))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
        }
        char now[288] = "";
        focused_node(win, now);
        if (now[0] && strcmp(now, last_focus) != 0) {
            printf("focus: %s\n", now);
            fflush(stdout);
            snprintf(last_focus, sizeof last_focus, "%s", now);
            show_focus(now);
        }
    }

    if (dump && fdk_canvas_write_ppm(fdk_window_canvas(win), dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
