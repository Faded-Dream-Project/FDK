/* Built-in Compose engine (dead keys / Multi_key sequences, Phase 4):
 * parses the system Compose file and runs it on the keysym stream.
 * XIM stays the preferred path when an input-method server is
 * reachable; this engine makes dead keys work without one. */
#ifndef FDK_COMPOSE_H
#define FDK_COMPOSE_H

#include "fdk/fdk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct fdk_compose fdk_compose;

/* feed() results */
#define FDK_COMPOSE_REJECT (-1) /* not a sequence: process the key normally */
#define FDK_COMPOSE_PARTIAL 0   /* consumed: a sequence is pending */
#define FDK_COMPOSE_RESULT 1    /* out holds the completed sequence result */

/* Load the Compose sequences. resolve turns a keysym name (dead_acute,
 * Multi_key, a single character ...) into its keysym value — X11's
 * XStringToKeysym; unknown names and unsupported lines are skipped.
 * Returns NULL when no usable Compose file exists (dead keys off). */
FDK_API fdk_compose *fdk_compose_open(uint32_t (*resolve)(const char *name));

FDK_API void fdk_compose_close(fdk_compose *c);

/* Feed one KeyPress keysym:
 * - FDK_COMPOSE_RESULT: a sequence completed; out (cap bytes) holds its
 *   NUL-terminated UTF-8 result
 * - FDK_COMPOSE_PARTIAL: consumed (a pending dead key or Multi_key);
 *   emit nothing, keep the key for the sequence
 * - FDK_COMPOSE_REJECT: nothing pending / not a sequence: the caller
 *   processes the key normally. A pending sequence that the key does
 *   not continue is dropped and the key itself gets one fresh chance
 *   to start a sequence (XIM semantics). */
FDK_API int fdk_compose_feed(fdk_compose *c, uint32_t keysym, char *out,
                     size_t cap);

#endif
