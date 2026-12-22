/* Run with "copy", then run a second instance with "paste". */
#include <fdk/fdk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    size_t n = 2 * 1024 * 1024 + 19;
    char *text = malloc(n + 1);
    if (!text || argc != 2 || fdk_init(FDK_PLATFORM_AUTO)) return 2;
    for (size_t i = 0; i < n; i++) text[i] = 'a' + i % 23;
    text[n] = 0;
    fdk_window *window=NULL;
    if (!strcmp(fdk_backend_name(),"wayland")) {
        fdk_window_desc desc={.title="Clipboard peer",.width=320,.height=200};
        window=fdk_window_create(&desc);
        if (!window) return 2;
        uint64_t deadline=fdk_time_ms()+4000;
        fdk_event e;
        bool focused=false;
        while (!focused && fdk_time_ms()<deadline) {
            if (!fdk_wait_event(&e,100)) continue;
            if (e.type==FDK_EVENT_WINDOW_EXPOSE) fdk_window_present(window);
            if (e.type==FDK_EVENT_WINDOW_FOCUS_IN) focused=true;
        }
        if (!focused) return 2;
    }
    int result = 1;
    if (!strcmp(argv[1], "copy")) {
        result = fdk_clipboard_set_text(text);
        if (!result) {
            puts("ready");
            fflush(stdout);
            uint64_t end = fdk_time_ms() + 15000;
            fdk_event e;
            while (fdk_time_ms() < end) fdk_wait_event(&e, 100);
        }
    } else {
        char *buf = fdk_clipboard_read_text(5000);
        int got = buf ? (int)strlen(buf) : 0;
        result = got != (int)n || memcmp(buf, text, n + 1);
        printf("received %d of %zu bytes\n", got, n);
        free(buf);
    }
    if (window) fdk_window_destroy(window);
    free(text);
    fdk_shutdown();
    return result;
}
