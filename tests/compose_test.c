/* Built-in compose engine unit test: parse a generated mini Compose
 * file (XCOMPOSEFILE) and run dead keys, Multi_key sequences,
 * interruptions and resets — deterministic, no system file involved. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "fdk/fdk_compose.h"

static int fails;

static void check(const char *name, bool ok)
{
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        fails++;
}

/* a minimal keysym-name resolver: the names the test file uses */
static uint32_t resolve(const char *name)
{
    if (strcmp(name, "dead_acute") == 0)
        return 0xfe51;
    if (strcmp(name, "dead_grave") == 0)
        return 0xfe50;
    if (strcmp(name, "Multi_key") == 0)
        return 0xff20;
    if (strcmp(name, "space") == 0)
        return 0x20;
    if (strcmp(name, "e") == 0)
        return 'e';
    if (strcmp(name, "a") == 0)
        return 'a';
    if (strcmp(name, "A") == 0)
        return 'A';
    if (strcmp(name, "Escape") == 0)
        return 0xff1b;
    if (strcmp(name, "unknown_name") == 0)
        return 0;
    return 0;
}

int main(void)
{
    const char *dir = getenv("TESTDIR");
    if (!dir)
        dir = ".";
    char path[512];
    snprintf(path, sizeof path, "%s/compose_test_input", dir);
    FILE *f = fopen(path, "w");
    if (!f) {
        printf("compose_test: cannot write %s\n", path);
        return 1;
    }
    fputs("# a generated mini Compose file (deterministic)\n"
          "<dead_acute> <e> : \"\xC3\xA9\" eacute\n"
          "<dead_acute> <a> : \"\xC3\xA1\" aacute\n"
          "<dead_acute> <dead_acute> : \"\xC2\xB4\" acute\n"
          "<Multi_key> <a> <e> : \"\xC3\xA6\" ae\n"
          "<Multi_key> <A> <E> : \"\xC3\x86\" AE\n"
          "<dead_grave> <space> : \"`\" grave\n"
          "<unknown_name> <e> : \"nope\"\n"
          "<dead_acute> <x> : \"x-not-really-a-thing-skipped\"\n"
          "<dead_acute> <e> <z> : \"long\"\n",
          f);
    fclose(f);

    setenv("XCOMPOSEFILE", path, 1);
    fdk_compose *c = fdk_compose_open(resolve);
    if (!c) {
        printf("compose_test: engine did not load\n");
        return 1;
    }

    char out[8];
    /* dead_acute + e -> é (0xC3 0xA9) */
    check("dead_acute is partial", fdk_compose_feed(c, 0xfe51, out, sizeof out)
                                      == FDK_COMPOSE_PARTIAL);
    check("e completes to U+00E9",
          fdk_compose_feed(c, 'e', out, sizeof out) == FDK_COMPOSE_RESULT
              && strcmp(out, "\xC3\xA9") == 0);
    /* Multi_key needs three keys */
    check("Multi_key is partial",
          fdk_compose_feed(c, 0xff20, out, sizeof out) == FDK_COMPOSE_PARTIAL);
    check("Multi_key a is partial",
          fdk_compose_feed(c, 'a', out, sizeof out) == FDK_COMPOSE_PARTIAL);
    check("Multi_key a e completes to U+00E6",
          fdk_compose_feed(c, 'e', out, sizeof out) == FDK_COMPOSE_RESULT
              && strcmp(out, "\xC3\xA6") == 0);
    /* a plain key after a fresh start is rejected (processed normally) */
    check("plain x rejects",
          fdk_compose_feed(c, 'x', out, sizeof out) == FDK_COMPOSE_REJECT);
    /* an interrupted sequence: dead_acute then Escape drops the dead
     * key, the Escape itself is processed normally */
    check("dead then Escape: Escape rejects (dead key lost)",
          fdk_compose_feed(c, 0xfe51, out, sizeof out) == FDK_COMPOSE_PARTIAL
              && fdk_compose_feed(c, 0xff1b, out, sizeof out)
                     == FDK_COMPOSE_REJECT);
    /* an interrupted sequence restarts: dead_acute then 'x' (no
     * sequence) — the x itself must be REJECTED here since x starts
     * nothing, but a following dead_acute+a must still work */
    check("dead_acute resets cleanly",
          fdk_compose_feed(c, 0xfe51, out, sizeof out) == FDK_COMPOSE_PARTIAL
              && fdk_compose_feed(c, 'x', out, sizeof out)
                     == FDK_COMPOSE_REJECT
              && fdk_compose_feed(c, 0xfe51, out, sizeof out)
                     == FDK_COMPOSE_PARTIAL
              && fdk_compose_feed(c, 'a', out, sizeof out)
                     == FDK_COMPOSE_RESULT
              && strcmp(out, "\xC3\xA1") == 0);
    /* dead_grave + space -> backtick */
    check("dead_grave space -> `",
          fdk_compose_feed(c, 0xfe50, out, sizeof out) == FDK_COMPOSE_PARTIAL
              && fdk_compose_feed(c, 0x20, out, sizeof out)
                     == FDK_COMPOSE_RESULT
              && strcmp(out, "`") == 0);

    fdk_compose_close(c);
    /* the engine must close and reopen cleanly (valgrind territory,
     * but at least no crash) */
    c = fdk_compose_open(resolve);
    check("engine reopens", c != NULL);
    if (c) {
        check("reopen still composes",
              fdk_compose_feed(c, 0xfe51, out, sizeof out)
                      == FDK_COMPOSE_PARTIAL
                  && fdk_compose_feed(c, 'e', out, sizeof out)
                         == FDK_COMPOSE_RESULT);
        fdk_compose_close(c);
    }

    printf(fails ? "compose_test: %d FAILURES\n"
                 : "compose_test: all compose checks passed\n",
           fails);
    return fails ? 1 : 0;
}
