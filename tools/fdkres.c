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
 * are allowed (they are escaped in the C string, including '?' so a
 * name can never form a C trigraph) and every name must be different.
 * The files are read before anything is written, and the output is
 * written to temporary files that replace out.c and out.h only once
 * both are complete. The pair is kept consistent: the previous files
 * are moved aside before either replacement and restored if the second
 * rename fails, so a failed run (a full disk, say) leaves no mismatched
 * pair behind. An output that exists must be a regular file.
 */
#define _XOPEN_SOURCE 700 /* lstat, mkstemp, fdopen, realpath */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* the name as a C string literal: printable ASCII as it is except for
 * quotes, backslashes and question marks (escaped; '?' too, since two
 * of them can start a C trigraph even inside a string); control and
 * other bytes are octal escapes */
static void put_name(FILE *out, const char *name, size_t len)
{
    fputc('"', out);
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == '"' || ch == '\\' || ch == '?')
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

/* A spelling-independent absolute name for an output path: the parent
 * directory through realpath (symlinks and "." / ".." resolved) plus
 * the last component. Works when the output itself does not exist yet;
 * NULL when the parent cannot be resolved. */
static char *canonical_target(const char *path)
{
    char *copy = strdup(path);
    if (!copy)
        return NULL;
    char *slash = strrchr(copy, '/');
    const char *base;
    char *dir;
    if (!slash) {
        dir = strdup(".");
        base = copy;
    } else if (slash == copy) {
        dir = strdup("/");
        base = slash + 1;
    } else {
        *slash = '\0';
        dir = strdup(copy);
        base = slash + 1;
    }
    if (!dir) {
        free(copy);
        return NULL;
    }
    char *resolved = realpath(dir, NULL);
    free(dir);
    if (!resolved) {
        free(copy);
        return NULL;
    }
    size_t n = strlen(resolved) + strlen(base) + 3;
    char *out = malloc(n);
    if (out) {
        if (!strcmp(resolved, "/"))
            snprintf(out, n, "/%s", base);
        else
            snprintf(out, n, "%s/%s", resolved, base);
    }
    free(resolved);
    free(copy);
    return out;
}

/* Whether two output arguments name the same file: same spelling, the
 * same existing inode (hard links), or the same canonical target. */
static bool same_output(const char *a, const char *b)
{
    if (!strcmp(a, b))
        return true;
    struct stat sa, sb;
    if (lstat(a, &sa) == 0 && lstat(b, &sb) == 0 &&
        S_ISREG(sa.st_mode) && S_ISREG(sb.st_mode) &&
        sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino)
        return true;
    char *ca = canonical_target(a), *cb = canonical_target(b);
    bool same = ca && cb && !strcmp(ca, cb);
    free(ca);
    free(cb);
    return same;
}

/* A fresh temporary output beside its target, opened for writing. The
 * name goes back in *tmp_name; NULL with errno set on failure. */
static FILE *open_temp(const char *target, char **tmp_name)
{
    size_t n = strlen(target) + 16;
    char *name = malloc(n);
    if (!name) {
        errno = ENOMEM;
        return NULL;
    }
    snprintf(name, n, "%s.tmp.XXXXXX", target);
    int fd = mkstemp(name);
    if (fd < 0) {
        int saved = errno;
        free(name);
        errno = saved;
        return NULL;
    }
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        int saved = errno;
        close(fd);
        unlink(name);
        free(name);
        errno = saved;
        return NULL;
    }
    (void)fchmod(fd, 0644);
    *tmp_name = name;
    return f;
}

/* Reserve an unused temporary name beside an existing target to move
 * the old file out of the way before replacing it. */
static char *make_backup_name(const char *target)
{
    size_t n = strlen(target) + 16;
    char *name = malloc(n);
    if (!name) {
        errno = ENOMEM;
        return NULL;
    }
    snprintf(name, n, "%s.bak.XXXXXX", target);
    int fd = mkstemp(name);
    if (fd < 0) {
        int saved = errno;
        free(name);
        errno = saved;
        return NULL;
    }
    close(fd);
    return name;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s out.c out.h name=file [name=file ...]\n", argv[0]);
        return 2;
    }
    /* An existing output is replaced by renaming a file over it, which
     * must not happen to anything but a regular file. Remember which
     * outputs exist so a failed replacement can restore them. */
    bool exists_c = false, exists_h = false;
    bool *exists[2] = { &exists_c, &exists_h };
    for (int i = 1; i <= 2; i++) {
        struct stat st;
        if (lstat(argv[i], &st) == 0) {
            if (!S_ISREG(st.st_mode)) {
                fprintf(stderr, "fdkres: %s is not a regular file\n", argv[i]);
                return 1;
            }
            *exists[i - 1] = true;
        } else if (errno != ENOENT) {
            fprintf(stderr, "fdkres: cannot inspect %s: %s\n", argv[i], strerror(errno));
            return 1;
        }
    }
    if (same_output(argv[1], argv[2])) {
        fprintf(stderr, "fdkres: the source and the header cannot be the same file\n");
        return 2;
    }

    int status = 1;
    size_t n = (size_t)(argc - 3);
    unsigned char **data = calloc(n, sizeof *data);
    size_t *sizes = calloc(n, sizeof *sizes);
    size_t *name_len = calloc(n, sizeof *name_len);
    char *tmp_c = NULL, *tmp_h = NULL;
    char *bak_c = NULL, *bak_h = NULL;
    FILE *c = NULL, *h = NULL;
    bool backed_c = false, backed_h = false, placed_c = false;
    if (!data || !sizes || !name_len) {
        fprintf(stderr, "fdkres: out of memory\n");
        goto cleanup;
    }
    /* read every file first: nothing is written when one is missing */
    for (size_t i = 0; i < n; i++) {
        const char *eq = strchr(argv[3 + i], '=');
        if (!eq || eq == argv[3 + i] || !eq[1]) {
            fprintf(stderr, "%s: expected name=file, got %s\n", argv[0], argv[3 + i]);
            status = 2;
            goto cleanup;
        }
        name_len[i] = (size_t)(eq - argv[3 + i]);
        for (size_t k = 0; k < i; k++) {
            if (name_len[k] == name_len[i] && !memcmp(argv[3 + k], argv[3 + i], name_len[i])) {
                fprintf(stderr, "%s: the name %.*s is given twice\n", argv[0], (int)name_len[i],
                        argv[3 + i]);
                status = 2;
                goto cleanup;
            }
        }
        FILE *f = fopen(eq + 1, "rb");
        if (!f) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1, strerror(errno));
            goto cleanup;
        }
        /* the whole file, from its size; a file without a size (a pipe)
         * or without a byte is not a resource */
        if (fseek(f, 0, SEEK_END) != 0) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1, strerror(errno));
            fclose(f);
            goto cleanup;
        }
        long size = ftell(f);
        if (size <= 0 || fseek(f, 0, SEEK_SET) != 0) {
            fprintf(stderr, "%s: %s is empty or not a regular file\n", argv[0], eq + 1);
            fclose(f);
            goto cleanup;
        }
        data[i] = malloc((size_t)size);
        if (!data[i] || fread(data[i], 1, (size_t)size, f) != (size_t)size) {
            fprintf(stderr, "%s: cannot read %s: %s\n", argv[0], eq + 1,
                    data[i] ? strerror(errno) : "out of memory");
            fclose(f);
            goto cleanup;
        }
        fclose(f);
        sizes[i] = (size_t)size;
    }
    /* the output goes to temporary files beside the targets and
     * replaces them only when both are complete */
    c = open_temp(argv[1], &tmp_c);
    if (!c) {
        fprintf(stderr, "fdkres: cannot write %s: %s\n", argv[1], strerror(errno));
        goto cleanup;
    }
    h = open_temp(argv[2], &tmp_h);
    if (!h) {
        fprintf(stderr, "fdkres: cannot write %s: %s\n", argv[2], strerror(errno));
        goto cleanup;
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
    c = NULL;
    ok = finish(h, argv[2]) && ok;
    h = NULL;
    if (!ok)
        goto cleanup;

    /* Move the old pair aside, then install the new pair. If any step
     * fails, put the old files back so the source and header stay a
     * matching pair. */
    if (exists_c) {
        bak_c = make_backup_name(argv[1]);
        if (!bak_c) {
            fprintf(stderr, "fdkres: cannot replace %s: %s\n", argv[1], strerror(errno));
            goto cleanup;
        }
        if (rename(argv[1], bak_c) != 0) {
            fprintf(stderr, "fdkres: cannot replace %s: %s\n", argv[1], strerror(errno));
            goto cleanup;
        }
        backed_c = true;
    }
    if (exists_h) {
        bak_h = make_backup_name(argv[2]);
        if (!bak_h) {
            fprintf(stderr, "fdkres: cannot replace %s: %s\n", argv[2], strerror(errno));
            goto rollback;
        }
        if (rename(argv[2], bak_h) != 0) {
            fprintf(stderr, "fdkres: cannot replace %s: %s\n", argv[2], strerror(errno));
            goto rollback;
        }
        backed_h = true;
    }
    if (rename(tmp_c, argv[1]) != 0) {
        fprintf(stderr, "fdkres: cannot write %s: %s\n", argv[1], strerror(errno));
        goto rollback;
    }
    placed_c = true;
    bool second_ok;
#ifdef FDKRES_TEST_FAIL_SECOND_RENAME
    if (getenv("FDKRES_TEST_FAIL_SECOND_RENAME")) {
        errno = EIO;
        second_ok = false;
    } else
#endif
        second_ok = rename(tmp_h, argv[2]) == 0;
    if (!second_ok) {
        fprintf(stderr, "fdkres: wrote %s but cannot write %s: %s\n", argv[1], argv[2],
                strerror(errno));
        goto rollback;
    }
    /* both replacements succeeded: the old copies are no longer needed */
    status = 0;
    if (backed_c) {
        remove(bak_c);
        backed_c = false;
    }
    if (backed_h) {
        remove(bak_h);
        backed_h = false;
    }
    goto cleanup;

rollback:
    if (placed_c) {
        if (exists_c) {
            if (rename(bak_c, argv[1]) == 0)
                backed_c = false;
            else
                fprintf(stderr, "fdkres: cannot restore %s: %s\n", argv[1], strerror(errno));
        } else {
            remove(argv[1]);
        }
    }
    if (backed_c) {
        if (rename(bak_c, argv[1]) == 0)
            backed_c = false;
        else
            fprintf(stderr, "fdkres: cannot restore %s: %s\n", argv[1], strerror(errno));
    }
    if (backed_h) {
        if (rename(bak_h, argv[2]) == 0)
            backed_h = false;
        else
            fprintf(stderr, "fdkres: cannot restore %s: %s\n", argv[2], strerror(errno));
    }

cleanup:
    if (c)
        fclose(c);
    if (h)
        fclose(h);
    if (tmp_c)
        remove(tmp_c);
    if (tmp_h)
        remove(tmp_h);
    /* an unused backup placeholder goes; a real backup is kept only
     * when a restore itself failed (reported above) */
    if (bak_c && !backed_c)
        remove(bak_c);
    if (bak_h && !backed_h)
        remove(bak_h);
    if (data)
        for (size_t i = 0; i < n; i++)
            free(data[i]);
    free(data);
    free(sizes);
    free(name_len);
    free(tmp_c);
    free(tmp_h);
    free(bak_c);
    free(bak_h);
    return status;
}
