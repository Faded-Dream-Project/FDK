/*
 * table_oom_regression — allocation-failure coverage for
 * fdk_widget_table_add_column.
 *
 * add_column allocates in this order: the title array (realloc),
 * the width array (realloc), the title copy (strdup, i.e. malloc)
 * and then one realloc per existing row widening its cell array.
 * The first reallocation is stored before the second is attempted,
 * so a second-realloc failure leaves cols grown but cap_cols
 * unchanged — the retry must absorb that. A row-cell failure mid-loop
 * can leave the already-widened rows one cell ahead of the rest.
 *
 * Every failure point is exercised for: the call returning -1 with
 * the table unchanged, a clean immediate teardown (the sanitizer
 * suite's LSan run is the leak oracle), and a retry with allocation
 * working again completing the column so old data survives,
 * pre-existing rows read NULL in the new column and new rows fill
 * it — on the headless fake-window pattern (custom_layout_regression).
 *
 * The injection interposes malloc/realloc at link time: the binary's
 * definitions win the symbols over libfdk.a's references. The gate
 * is armed only around the one call under test, so no allocation
 * outside it can be caught by mistake, and it disarms itself both on
 * firing and after the call returns.
 */
#include "widget_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------- allocation gate --- */

static int oom_at;     /* fail the Nth armed allocation, 1-based */
static int armed_seen; /* malloc/realloc calls since armed */
static bool armed;

static void *(*real_malloc)(size_t);
static void *(*real_realloc)(void *, size_t);

__attribute__((constructor)) static void oom_init(void)
{
    real_malloc = dlsym(RTLD_NEXT, "malloc");
    real_realloc = dlsym(RTLD_NEXT, "realloc");
}

static bool oom_should_fail(void)
{
    if (!armed)
        return false;
    if (++armed_seen != oom_at)
        return false;
    armed = false; /* fail exactly one allocation */
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n)
{
    if (!real_malloc)
        _Exit(3);
    if (oom_should_fail())
        return NULL;
    return real_malloc(n);
}

void *realloc(void *p, size_t n)
{
    if (!real_realloc)
        _Exit(3);
    if (oom_should_fail())
        return NULL;
    return real_realloc(p, n);
}

char *strdup(const char *s)
{
    static char *(*real_strdup)(const char *);
    if (!real_strdup) {
        real_strdup = dlsym(RTLD_NEXT, "strdup");
        if (!real_strdup)
            _Exit(3);
    }
    /* strdup's internal malloc is NOT the interposed one (glibc calls
     * its own hidden alias), so the copy must be gated here */
    if (oom_should_fail())
        return NULL;
    return real_strdup(s);
}

/* fail the Nth allocation inside the add_column call that follows:
 * 1 title array realloc, 2 width array realloc, 3 title strdup,
 * 4+ the per-row cell reallocs */
static int oom_add_column(fdk_widget *t, const char *title, int nth)
{
    oom_at = nth;
    armed_seen = 0;
    armed = true;
    int r = fdk_widget_table_add_column(t, title);
    armed = false;
    return r;
}

static int failures;

static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

/* four columns fill the initial capacity of 4; the fifth add_column
 * is the one that must grow both arrays */
static fdk_widget *table_full(fdk_window *win, fdk_widget **root_out)
{
    static const char *const titles[4] = { "Name", "Size", "Date", "Kind" };
    memset(win, 0, sizeof(*win));
    fdk_widget *root = fdk_widget_create(win);
    if (!root)
        return NULL;
    fdk_widget *t = fdk_widget_add(root, FDK_W_TABLE);
    for (int i = 0; i < 4; i++)
        fdk_widget_table_add_column(t, titles[i]);
    if (root_out)
        *root_out = root;
    return t;
}

int main(void)
{
    /* -- 1. the FIRST reallocation (title array) fails ---------------- */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "banana", "42", "today", "fruit", NULL);
        check("title-array realloc failure returns -1",
              oom_add_column(t, "Fifth", 1) == -1);
        check("table unchanged after title-array failure",
              !strcmp(fdk_widget_table_cell(t, 0, 0), "banana")
                  && !strcmp(fdk_widget_table_cell(t, 0, 3), "fruit"));
        /* retry with allocation working: the stored first
         * reallocation is absorbed, the column completes */
        check("retry after title-array failure completes the column",
              fdk_widget_table_add_column(t, "Fifth") == 4);
        check("pre-existing row reads NULL in the new column",
              fdk_widget_table_cell(t, 0, 4) == NULL);
        check("old cells survive the failed column and retry",
              !strcmp(fdk_widget_table_cell(t, 0, 2), "today"));
        check("new rows fill the retried column",
              fdk_widget_table_add_row(t, "a", "b", "c", "d", "e", NULL)
                  == 1
              && !strcmp(fdk_widget_table_cell(t, 1, 4), "e"));
        fdk_widget_destroy(root);
    }
    /* teardown immediately after the first failure (rows present so
     * the destroy walk is meaningful) */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "x", "1", "2", "3", NULL);
        check("title-array failure again returns -1",
              oom_add_column(t, "Fifth", 1) == -1);
        fdk_widget_destroy(root);
        check("teardown after title-array failure is clean", true);
    }

    /* -- 2. the SECOND reallocation (width array) fails ---------------
     * cols already grew while col_w did not: cap_cols no longer
     * describes the cols array; only a retry can prove that state is
     * absorbable */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "banana", "42", "today", "fruit", NULL);
        check("width-array realloc failure returns -1",
              oom_add_column(t, "Fifth", 2) == -1);
        check("table unchanged after width-array failure",
              fdk_widget_table_cell(t, 0, 4) == NULL
                  && !strcmp(fdk_widget_table_cell(t, 0, 0), "banana"));
        check("retry after width-array failure completes the column",
              fdk_widget_table_add_column(t, "Fifth") == 4);
        check("row cells widened on retry",
              fdk_widget_table_cell(t, 0, 4) == NULL
                  && !strcmp(fdk_widget_table_cell(t, 0, 1), "42"));
        fdk_widget_destroy(root);
    }
    /* teardown immediately after the second failure */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "x", "1", "2", "3", NULL);
        fdk_widget_table_add_row(t, "y", "4", "5", "6", NULL);
        check("width-array failure again returns -1",
              oom_add_column(t, "Fifth", 2) == -1);
        fdk_widget_destroy(root);
        check("teardown after width-array failure is clean", true);
    }

    /* -- 3. the title strdup fails (after both arrays grew) ------------ */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "x", "1", "2", "3", NULL);
        check("title strdup failure returns -1",
              oom_add_column(t, "Fifth", 3) == -1);
        check("table unchanged after strdup failure",
              fdk_widget_table_cell(t, 0, 4) == NULL
                  && !strcmp(fdk_widget_table_cell(t, 0, 0), "x"));
        check("retry after strdup failure completes the column",
              fdk_widget_table_add_column(t, "Fifth") == 4);
        fdk_widget_table_add_row(t, "a", "b", "c", "d", "e", NULL);
        check("new rows fill the column after strdup retry",
              !strcmp(fdk_widget_table_cell(t, 1, 4), "e"));
        fdk_widget_destroy(root);
    }
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        check("strdup failure again returns -1",
              oom_add_column(t, "Fifth", 3) == -1);
        fdk_widget_destroy(root);
        check("teardown after strdup failure is clean", true);
    }

    /* -- 4. the ROW-CELL reallocation fails mid-loop ------------------
     * with two rows the fourth allocation is the first row's widening
     * realloc, the fifth the second's: fail either one and the
     * surviving rows may already carry the extra NULL cell */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "banana", "42", "today", "fruit", NULL);
        fdk_widget_table_add_row(t, "apple", "7", "now", "fruit", NULL);
        check("first row's cell realloc failure returns -1",
              oom_add_column(t, "Fifth", 4) == -1);
        check("retry after first-row failure completes the column",
              fdk_widget_table_add_column(t, "Fifth") == 4);
        check("both rows widened with NULL new cells",
              fdk_widget_table_cell(t, 0, 4) == NULL
                  && fdk_widget_table_cell(t, 1, 4) == NULL);
        check("second row's data survives",
              !strcmp(fdk_widget_table_cell(t, 1, 2), "now"));
        fdk_widget_destroy(root);
    }
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "banana", "42", "today", "fruit", NULL);
        fdk_widget_table_add_row(t, "apple", "7", "now", "fruit", NULL);
        /* fail the SECOND row's realloc: row 0 already widened */
        check("second row's cell realloc failure returns -1",
              oom_add_column(t, "Fifth", 5) == -1);
        check("retry after half-widened rows completes the column",
              fdk_widget_table_add_column(t, "Fifth") == 4);
        check("half-widened row completed consistently",
              fdk_widget_table_cell(t, 0, 4) == NULL
                  && !strcmp(fdk_widget_table_cell(t, 0, 3), "fruit"));
        fdk_widget_destroy(root);
    }
    /* teardown immediately after a mid-loop cell failure: the widened
     * row and the un-widened one are freed side by side */
    {
        fdk_window win;
        fdk_widget *root, *t = table_full(&win, &root);
        fdk_widget_table_add_row(t, "x", "1", "2", "3", NULL);
        fdk_widget_table_add_row(t, "y", "4", "5", "6", NULL);
        check("half-widened teardown: failure returns -1",
              oom_add_column(t, "Fifth", 5) == -1);
        fdk_widget_destroy(root);
        check("teardown after half-widened cell failure is clean", true);
    }

    printf("%s: %d failure(s)\n",
           failures ? "TABLE OOM REGRESSION FAILED" : "table_oom: OK",
           failures);
    return failures ? 1 : 0;
}
