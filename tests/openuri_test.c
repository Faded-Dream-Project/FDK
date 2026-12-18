/* Verify spawn errors, argv and child reaping with a delayed opener. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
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
    int rc = fdk_open_uri("-foo");
    check("fdk_open_uri returns 0 with the fake opener", rc == 0);

    /* The opener writes asynchronously and exits after one second. */
    sleep(2);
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
          && strcmp(lines[1], "-foo\n") == 0);

    char path[128];
    snprintf(path, sizeof path, "%s.pid", logpath);
    f = fopen(path, "r");
    long pid = 0;
    check("opener recorded its pid", f && fscanf(f, "%ld", &pid) == 1 && pid > 0);
    if (f)
        fclose(f);
#ifdef __linux__
    snprintf(path, sizeof path, "/proc/%ld/stat", pid);
    check("opener gone from proc", access(path, F_OK) < 0 && errno == ENOENT);
#endif
    check("no zombie opener left behind",
          waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    check("missing opener fails", setenv("PATH", "/dev/null", 1) == 0
          && fdk_open_uri("-foo") == -1);

    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
