/*
 * notify_probe — drives the Phase 7 notification path for the tests:
 * with no session bus (as in the self-test environment) fdk_notify
 * shows the self-drawn toast and closes it after the timeout. Prints
 * the outcome the suite asserts.
 */
#include <stdio.h>

#include "fdk/fdk.h"

int main(void)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    int rc = fdk_notify(NULL, "FDK says hello", "toast body", 400);
    printf("toast: shown rc=%d\n", rc);
    fflush(stdout);
    fdk_shutdown();
    return 0;
}
