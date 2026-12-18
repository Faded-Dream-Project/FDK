/*
 * openuri_test — the fdk_open_uri regression driver.
 *
 * The selftest puts a fake xdg-open first on PATH (it logs its argv
 * to $FDK_XDG_LOG and stays alive for a second — long enough to
 * outlive the launcher's watching window). Two properties:
 *
 *   1. a URI beginning with '-' must arrive AFTER a "--"
 *      end-of-options marker, never as an option of its own;
 *   2. the opener must be launched through a double fork: once the
 *      fake opener exits, THIS process must have no unreaped child
 *      for it (the old code left a zombie behind for every opener
 *      that outlived the 300 ms poll).
 *
 * No display needed — this is a pure system-integration unit test.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fdk/fdk.h"

static int fails;

static void check(const char *name, int ok)
{
    printf("%s: %s\n", name, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
}

int main(void)
{
    /* 1. the opener receives "--" then the leading-'-' URI */
    int rc = fdk_open_uri("-fdk-evil-uri");
    check("fdk_open_uri returns 0 with the fake opener", rc == 0);

    const char *logpath = getenv("FDK_XDG_LOG");
    FILE *f = logpath && *logpath ? fopen(logpath, "r") : NULL;
    char lines[3][128] = { 0 };
    int got = 0;
    if (f) {
        for (int i = 0; i < 3; i++) {
            if (!fgets(lines[i], sizeof(lines[i]), f))
                break;
            got++;
        }
        fclose(f);
    }
    check("the opener got exactly '--' then the URI",
          got == 2 && strcmp(lines[0], "--\n") == 0
          && strcmp(lines[1], "-fdk-evil-uri\n") == 0);

    /* 2. no zombie: the fake opener exits ~1 s after the call. This
     * process must never hold an unreaped child for it — reaping
     * here finds nothing (the old code left one) */
    sleep(2);
    int st = 0;
    pid_t z = waitpid(-1, &st, WNOHANG);
    check("no zombie opener left behind", z <= 0);

    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
