/*
 * layout_dump — the lines of paragraphs as FDK lays them out, for the
 * comparison with Pango and Qt (tests/reference_layout.py prints the
 * same format from them; the self test compares the two).
 *
 * The specification arrives on standard input, one paragraph a line:
 * the width in pixels (0: no wrapping), a tab, the UTF-8 text. Output,
 * one paragraph after another:
 *
 *   PARA <width in pixels>
 *   LINE <start byte> <end byte> <width in 26.6 px>
 *   END
 *
 * The end byte excludes the line's break; a trailing space before the
 * break belongs to the line here and is trimmed by the comparison.
 * usage: layout_dump FONT_FILE PIXELS
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: layout_dump FONT_FILE PIXELS < spec\n");
        return 2;
    }
    fdk_font *font = fdk_font_load_px(argv[1], 0, atoi(argv[2]));
    if (!font) {
        fprintf(stderr, "layout_dump: %s\n", fdk_last_error());
        return 1;
    }
    char line[8192];
    while (fgets(line, sizeof line, stdin)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = 0;
        int width = atoi(line);
        const char *text = tab + 1;
        printf("PARA %d\n", width);
        fdk_paragraph *p = fdk_paragraph_create(text, -1);
        if (!p)
            continue;
        fdk_paragraph_set_font(p, font);
        if (width > 0)
            fdk_paragraph_set_width(p, width * 64);
        int count = fdk_paragraph_line_count(p);
        for (int i = 0; i < count; i++) {
            fdk_line_info info;
            if (fdk_paragraph_line(p, i, &info))
                printf("LINE %d %d %d\n", info.start, info.end, info.width);
        }
        fdk_paragraph_destroy(p);
        printf("END\n");
    }
    fdk_font_destroy(font);
    return 0;
}
