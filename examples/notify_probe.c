/*
 * notify_probe — drives the Phase 7 notification path for the tests:
 * with no session bus (as in the self-test environment) fdk_notify
 * shows the self-drawn toast and closes it after the timeout. Prints
 * the outcome the suite asserts.
 *
 * The toast lives long enough to be seen when the example is opened
 * normally; --timeout keeps the self-test quick.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

int main(int argc, char **argv)
{
    int timeout_ms = 4000;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]);
        } else {
            fprintf(stderr, "usage: %s [--timeout MS]\n", argv[0]);
            return 2;
        }
    }

    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    int rc = fdk_notify(NULL, "FDK says hello", "toast body", timeout_ms);
    printf("toast: shown rc=%d\n", rc);
    fflush(stdout);
    fdk_shutdown();
    return 0;
}
