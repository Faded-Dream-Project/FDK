/*
 * fdkres — turn files into a C resource table for FDK.
 *
 *   fdkres out.c out.h name=file [name=file ...]
 *
 * writes a source file with one byte array per file and the table
 *   const fdk_resource fdk_resources[] = { { "name", bytes, size }, ... };
 *   const size_t fdk_resource_count = N;
 * and a header declaring them. Link the source into the program and
 * decode an entry with fdk_image_load_mem or fdk_font_load_mem.
 *
 * A name is everything before the first '=' of its argument; any bytes
 * are allowed (they are escaped in the C string) and every name must
 * be different. The files are read before anything is written, and the
 * output is written to temporary files that replace out.c and out.h
 * only once both are complete: a failed run (a full disk, say) leaves
 * no partial output behind and keeps what was there. An output that
 * exists must be a regular file.
 */
#define _POSIX_C_SOURCE 200809L /* lstat */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* the name as a C string literal: printable ASCII as it is, and a
 * quote, a backslash, control and other bytes escaped */
static void put_name(FILE *out, const char *name, size_t len)
{
    fputc('"', out);
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == '"' || ch == '\\')
            fprintf(out, "\\%c", ch);
        else if (ch < 0x20 || ch >= 0x7f)
            fprintf(out, "\\%03o", ch);
        else
            fputc(ch, out);
    }
    fputc('"', out);
}

/* close a finished output; false when a write or the close failed */
static bool finish(FILE *f, const char *path)
{
    bool ok = !ferror(f);
    if (fclose(f) != 0)
        ok = false;
    if (!ok)
        fprintf(stderr, "fdkres: cannot write %s: %s\n", path, strerror(errno));
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s out.c out.h name=file [name=file ...]\n", argv[0]);
        return 2;
    }
    if (!strcmp(argv[1], argv[2])) {
        fprintf(stderr, "fdkres: the source and the header cannot be the same file\n");
        return 2;
    }
    /* an existing output is replaced by renaming a file over it, which
     * must not happen to anything but a regular file */
    for (int i = 1; i <= 2; i++) {
        struct stat st;
        if (lstat(argv[i], &st) == 0 && !S_ISREG(st.st_mode)) {
            fprintf(stderr, "fdkres: %s is not a regular file\n", argv[i]);
            return 1;
        }
    }
    /* read every file first: nothing is written when one is missing */
    size_t n = (size_t)(argc - 3);
    unsigned char **data = calloc(n, sizeof *data);
    size_t *sizes = calloc(n, sizeof *sizes);
    size_t *name_len = calloc(n, sizeof *name_len);
    if (!data || !sizes || !name_len)
        return 1;
    for (size_t i = 0; i < n; i++) {
        const char *eq = strchr(argv[3 + i], '=');
        if (!eq || eq == argv[3 + i] || !eq[1]) {
            fprintf(stderr, "%s: expected name=file, got %s\n", argv[0], argv[3 + i]);
            return 2;
        }
        name_len[i] = (size_t)(eq - argv[3 + i]);
        for (size_t k = 0; k < i; k++) {
            if (name_len[k] == name_len[i] && !memcmp(argv[3 + k], argv[3 + i], name_len[i])) {
                fprintf(stderr, "%s: the name %.*s is given twice\n", argv[0], (int)name_len[i],
                        argv[3 + i]);
                return 2;
            }
        }
        FILE *f = fopen(eq + 1, "rb");
        if (!f) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1, strerror(errno));
            return 1;
        }
        /* the whole file, from its size; a file without a size (a pipe)
         * or without a byte is not a resource */
        if (fseek(f, 0, SEEK_END) != 0) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1, strerror(errno));
            fclose(f);
            return 1;
        }
        long size = ftell(f);
        if (size <= 0 || fseek(f, 0, SEEK_SET) != 0) {
            fprintf(stderr, "%s: %s is empty or not a regular file\n", argv[0], eq + 1);
            fclose(f);
            return 1;
        }
        data[i] = malloc((size_t)size);
        if (!data[i] || fread(data[i], 1, (size_t)size, f) != (size_t)size) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1,
                    data[i] ? strerror(errno) : "out of memory");
            fclose(f);
            return 1;
        }
        fclose(f);
        sizes[i] = (size_t)size;
    }
    /* the output goes to temporary files beside the targets and
     * replaces them only when both are complete */
    char *tmp_c = malloc(strlen(argv[1]) + 32), *tmp_h = malloc(strlen(argv[2]) + 32);
    if (!tmp_c || !tmp_h)
        return 1;
    snprintf(tmp_c, strlen(argv[1]) + 32, "%s.tmp.%d", argv[1], (int)getpid());
    snprintf(tmp_h, strlen(argv[2]) + 32, "%s.tmp.%d", argv[2], (int)getpid());
    FILE *c = fopen(tmp_c, "wbx");
    FILE *h = fopen(tmp_h, "wbx");
    if (!c || !h) {
        fprintf(stderr, "fdkres: cannot write %s: %s\n", !c ? argv[1] : argv[2], strerror(errno));
        if (c)
            fclose(c);
        if (h)
            fclose(h);
        remove(tmp_c);
        remove(tmp_h);
        return 1;
    }
    fprintf(c, "/* Generated by fdkres; edit the inputs, not this file. */\n#include \"fdk/fdk.h\"\n\n");
    for (size_t i = 0; i < n; i++) {
        fprintf(c, "static const unsigned char fdk_res_%zu[] = {", i);
        for (size_t b = 0; b < sizes[i]; b++)
            fprintf(c, "%s%u,", b % 16 ? "" : "\n    ", (unsigned)data[i][b]);
        fprintf(c, "\n};\n\n");
    }
    fprintf(c, "const fdk_resource fdk_resources[] = {\n");
    for (size_t i = 0; i < n; i++) {
        fprintf(c, "    { ");
        put_name(c, argv[3 + i], name_len[i]);
        fprintf(c, ", fdk_res_%zu, sizeof fdk_res_%zu },\n", i, i);
    }
    fprintf(c, "};\nconst size_t fdk_resource_count = %zu;\n", n);
    fprintf(h, "/* Generated by fdkres. */\n#include \"fdk/fdk.h\"\n"
               "extern const fdk_resource fdk_resources[];\nextern const size_t fdk_resource_count;\n");
    bool ok = finish(c, argv[1]);
    ok = finish(h, argv[2]) && ok;
    if (ok && rename(tmp_c, argv[1]) != 0) {
        fprintf(stderr, "fdkres: cannot write %s: %s\n", argv[1], strerror(errno));
        ok = false;
    }
    if (ok && rename(tmp_h, argv[2]) != 0) {
        fprintf(stderr, "fdkres: wrote %s but cannot write %s: %s\n", argv[1], argv[2],
                strerror(errno));
        ok = false;
    }
    /* what this run created itself goes when it failed */
    remove(tmp_c);
    remove(tmp_h);
    for (size_t i = 0; i < n; i++)
        free(data[i]);
    free(data);
    free(sizes);
    free(name_len);
    free(tmp_c);
    free(tmp_h);
    return ok ? 0 : 1;
}
