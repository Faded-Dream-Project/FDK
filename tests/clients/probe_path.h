#ifndef FDK_PROBE_PATH_H
#define FDK_PROBE_PATH_H
#include <stdio.h>
#include <stdlib.h>

/* Probes are single-threaded. Consume the path before the next call. */
static inline const char *probe_path(const char *file)
{
    static char path[4096];
    const char *dir = getenv("TMPDIR");
    int n = snprintf(path, sizeof path, "%s/%s", dir && *dir ? dir : "/tmp", file);
    if (n < 0 || (size_t)n >= sizeof path)
        exit(EXIT_FAILURE);
    return path;
}
#endif
