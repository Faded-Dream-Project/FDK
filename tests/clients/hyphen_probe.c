/* hyphen_probe — a hyphenation pattern file (TeX's format or the
 * dictionary format of hunspell and libhyphen) against words: every word
 * printed with hyphens at its points, the form pyphen's inserted()
 * gives, so the self test compares the two. The words come from the
 * command line or, without any, one per line from stdin. */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void show(fdk_hyphenator *h, const char *word)
{
    int points[256];
    int len = (int)strlen(word);
    while (len > 0 && (word[len - 1] == '\n' || word[len - 1] == '\r'))
        len--;
    int n = fdk_hyphenator_points(h, word, len, points, 256);
    printf("%.*s ", len, word);
    if (n < 0) {
        printf("ERROR %s\n", fdk_last_error());
        return;
    }
    int k = 0;
    for (int i = 0; i < len; i++) {
        if (k < n && points[k] == i) {
            putchar('-');
            k++;
        }
        putchar(word[i]);
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s PATTERN_FILE [word...]\n", argv[0]);
        return 2;
    }
    fdk_hyphenator *h = fdk_hyphenator_load(argv[1]);
    if (!h) {
        printf("hyphen_probe: FAIL %s\n", fdk_last_error());
        return 1;
    }
    int patterns = 0, exceptions = 0;
    fdk_hyphenator_stats(h, &patterns, &exceptions);
    printf("hyphen_probe: %d patterns, %d exceptions\n", patterns, exceptions);
    if (argc > 2) {
        for (int i = 2; i < argc; i++)
            show(h, argv[i]);
    } else {
        char line[4096];
        while (fgets(line, sizeof line, stdin))
            show(h, line);
    }
    fdk_hyphenator_destroy(h);
    return 0;
}
