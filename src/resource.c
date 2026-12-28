/*
 * Embedded resources: a table of named byte blocks compiled into the
 * program (tools/fdkres writes it), looked up by name.
 */
#include "fdk_internal.h"

#include <string.h>

const fdk_resource *fdk_resource_find(const fdk_resource *table, size_t count, const char *name)
{
    if (!table || !name)
        return NULL;
    for (size_t i = 0; i < count; i++)
        if (table[i].name && !strcmp(table[i].name, name))
            return &table[i];
    return NULL;
}
