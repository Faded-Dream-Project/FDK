/*
 * FDK — recording and replay of canvas drawing.
 *
 * A record holds a copy of the drawing commands a canvas received —
 * the shapes, paths (with their stroke styles), images, text, the
 * transform and compositing state and the clip — in the order they
 * came, and fdk_canvas_replay sends them to another canvas (or the
 * same one) through the public primitives, so the picture is drawn
 * again there under that canvas's own transform. Paths, dash arrays,
 * images and text are copied; a font is borrowed and must outlive the
 * record. Recording is not re-entered while a record replays.
 *
 * The primitives call fdk__record when a canvas has a record attached
 * (render.c, path.c, image.c, transform.c, composite.c, effects.c and
 * font.c); the commands are the public primitives' arguments.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

fdk_record *fdk_record_create(void)
{
    return calloc(1, sizeof(fdk_record));
}

void fdk_record_clear(fdk_record *rec)
{
    if (!rec)
        return;
    for (int i = 0; i < rec->n; i++) {
        fdk_rec_item *it = &rec->items[i];
        if (it->cmd == FDK_REC_FILL_PATH || it->cmd == FDK_REC_PUSH_MASK) {
            fdk_path_destroy(it->u.path.path);
            free(it->u.path.dash);
        } else if (it->cmd == FDK_REC_STROKE_PATH) {
            fdk_path_destroy(it->u.path.path);
            free(it->u.path.dash);
        } else if (it->cmd == FDK_REC_DRAW_IMAGE) {
            free(it->u.image.img.pixels);
        } else if (it->cmd == FDK_REC_DRAW_TEXT) {
            free(it->u.text.text);
        }
    }
    rec->n = 0;
}

void fdk_record_destroy(fdk_record *rec)
{
    if (!rec)
        return;
    fdk_record_clear(rec);
    free(rec->items);
    free(rec);
}

int fdk_record_count(const fdk_record *rec)
{
    return rec ? rec->n : 0;
}

/* store a command; owned payloads are taken over (and freed when the
 * record cannot hold them) */
bool fdk__record(fdk_canvas *cv, fdk_rec_cmd cmd, const fdk_rec_item *item)
{
    fdk_record *rec = cv ? cv->rec : NULL;
    if (!rec || cv->rec_guard)
        return true;
    if (rec->n == rec->cap) {
        int cap = rec->cap ? rec->cap * 2 : 64;
        if (cap > (1 << 20)) {
            fdk__set_error("record: the record holds a million commands at most");
            return false;
        }
        fdk_rec_item *grown = fdk__mem_grow(rec->items, (size_t)cap, sizeof *grown);
        if (!grown) {
            fdk__set_error("record: out of memory");
            return false;
        }
        rec->items = grown;
        rec->cap = cap;
    }
    rec->items[rec->n] = *item;
    rec->items[rec->n].cmd = cmd;
    rec->n++;
    return true;
}

void fdk__record_free_payload(fdk_rec_cmd cmd, const fdk_rec_item *item)
{
    if (cmd == FDK_REC_FILL_PATH || cmd == FDK_REC_STROKE_PATH || cmd == FDK_REC_PUSH_MASK) {
        fdk_path_destroy(item->u.path.path);
        free(item->u.path.dash);
    } else if (cmd == FDK_REC_DRAW_IMAGE) {
        free(item->u.image.img.pixels);
    } else if (cmd == FDK_REC_DRAW_TEXT) {
        free(item->u.text.text);
    }
}

/* record a path command with copies of the path and the dash array */
bool fdk__record_path(fdk_canvas *cv, fdk_rec_cmd cmd, const fdk_path *path,
                      fdk_fill_rule rule, const fdk_stroke_style *style,
                      fdk_color color)
{
    if (!cv || !cv->rec || cv->rec_guard)
        return true;
    fdk_path *copy = fdk_path_create();
    if (!copy || !fdk__path_copy(copy, path)) {
        fdk_path_destroy(copy);
        fdk__set_error("record: out of memory");
        return false;
    }
    fdk_rec_item it;
    memset(&it, 0, sizeof it);
    it.u.path.path = copy;
    it.u.path.rule = rule;
    it.u.path.color = color;
    if (style) {
        it.u.path.style = *style;
        if (style->dash && style->dash_count > 0) {
            it.u.path.dash = fdk__mem_alloc((size_t)style->dash_count, sizeof(double));
            if (!it.u.path.dash) {
                fdk_path_destroy(copy);
                fdk__set_error("record: out of memory");
                return false;
            }
            memcpy(it.u.path.dash, style->dash, (size_t)style->dash_count * sizeof(double));
            it.u.path.style.dash = it.u.path.dash;
        }
    }
    if (!fdk__record(cv, cmd, &it)) {
        fdk__record_free_payload(cmd, &it);
        return false;
    }
    return true;
}

bool fdk__record_image(fdk_canvas *cv, const fdk_image *img, int x, int y, int w, int h)
{
    if (!cv || !cv->rec || cv->rec_guard || !img || !img->pixels)
        return true;
    fdk_rec_item it;
    memset(&it, 0, sizeof it);
    size_t n = (size_t)img->w * (size_t)img->h;
    it.u.image.img.w = img->w;
    it.u.image.img.h = img->h;
    it.u.image.img.pixels = fdk__mem_alloc(n, sizeof *img->pixels);
    if (!it.u.image.img.pixels) {
        fdk__set_error("record: out of memory");
        return false;
    }
    memcpy(it.u.image.img.pixels, img->pixels, n * sizeof *img->pixels);
    it.u.image.x = x;
    it.u.image.y = y;
    it.u.image.w = w;
    it.u.image.h = h;
    return fdk__record(cv, FDK_REC_DRAW_IMAGE, &it);
}

bool fdk__record_text(fdk_canvas *cv, const fdk_font *font, int x, int y,
                      const char *utf8, int len, fdk_color color)
{
    if (!cv || !cv->rec || cv->rec_guard || !font || !utf8)
        return true;
    if (len < 0)
        len = (int)strlen(utf8);
    fdk_rec_item it;
    memset(&it, 0, sizeof it);
    it.u.text.font = font;
    it.u.text.text = malloc((size_t)len + 1);
    if (!it.u.text.text) {
        fdk__set_error("record: out of memory");
        return false;
    }
    memcpy(it.u.text.text, utf8, (size_t)len);
    it.u.text.text[len] = 0;
    it.u.text.len = len;
    it.u.text.x = x;
    it.u.text.y = y;
    it.u.text.color = color;
    return fdk__record(cv, FDK_REC_DRAW_TEXT, &it);
}

bool fdk_canvas_attach_record(fdk_canvas *cv, fdk_record *rec)
{
    if (!cv || !rec)
        return false;
    cv->rec = rec;
    return true;
}

void fdk_canvas_detach_record(fdk_canvas *cv)
{
    if (cv)
        cv->rec = NULL;
}

bool fdk_canvas_replay(fdk_canvas *cv, const fdk_record *rec)
{
    if (!cv || !rec)
        return false;
    fdk_record *keep = cv->rec;
    cv->rec = NULL; /* not recorded again */
    for (int i = 0; i < rec->n; i++) {
        const fdk_rec_item *it = &rec->items[i];
        switch (it->cmd) {
        case FDK_REC_CLEAR:
            fdk_canvas_clear(cv, it->u.color);
            break;
        case FDK_REC_FILL_RECT:
            fdk_canvas_fill_rect(cv, it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.h,
                                 it->u.rect.color);
            break;
        case FDK_REC_DRAW_RECT:
            fdk_canvas_draw_rect(cv, it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.h,
                                 it->u.rect.color);
            break;
        case FDK_REC_DRAW_LINE:
            fdk_canvas_draw_line(cv, it->u.line.x0, it->u.line.y0, it->u.line.x1, it->u.line.y1,
                                 it->u.line.color);
            break;
        case FDK_REC_DRAW_CIRCLE:
            fdk_canvas_draw_circle(cv, it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.color);
            break;
        case FDK_REC_FILL_CIRCLE:
            fdk_canvas_fill_circle(cv, it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.color);
            break;
        case FDK_REC_STROKE_LINE:
            fdk_canvas_stroke_line(cv, it->u.line.x0, it->u.line.y0, it->u.line.x1, it->u.line.y1,
                                   it->u.line.width, it->u.line.color);
            break;
        case FDK_REC_SET_CLIP:
            fdk_canvas_set_clip(cv, it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.h);
            break;
        case FDK_REC_FILL_PATH:
            fdk_canvas_fill_path(cv, it->u.path.path, it->u.path.rule, it->u.path.color);
            break;
        case FDK_REC_STROKE_PATH:
            fdk_canvas_stroke_path(cv, it->u.path.path, &it->u.path.style, it->u.path.color);
            break;
        case FDK_REC_DRAW_IMAGE:
            fdk_canvas_draw_image_at(cv, &it->u.image.img, it->u.image.x, it->u.image.y,
                                     it->u.image.w, it->u.image.h);
            break;
        case FDK_REC_SET_MATRIX:
            fdk_canvas_set_matrix(cv, it->u.matrix);
            break;
        case FDK_REC_TRANSLATE:
            fdk_canvas_translate(cv, it->u.pt.x, it->u.pt.y);
            break;
        case FDK_REC_SCALE:
            fdk_canvas_scale(cv, it->u.pt.x, it->u.pt.y);
            break;
        case FDK_REC_ROTATE:
            fdk_canvas_rotate(cv, it->u.d);
            break;
        case FDK_REC_TRANSFORM:
            fdk_canvas_transform(cv, it->u.matrix);
            break;
        case FDK_REC_RESET_MATRIX:
            fdk_canvas_reset_matrix(cv);
            break;
        case FDK_REC_SAVE:
            fdk_canvas_save(cv);
            break;
        case FDK_REC_RESTORE:
            fdk_canvas_restore(cv);
            break;
        case FDK_REC_SET_BLEND:
            fdk_canvas_set_blend(cv, (fdk_blend_mode)it->u.i);
            break;
        case FDK_REC_SET_OPACITY:
            fdk_canvas_set_opacity(cv, it->u.d);
            break;
        case FDK_REC_PUSH_LAYER:
            fdk_canvas_push_layer(cv, it->u.box.box.x, it->u.box.box.y, it->u.box.box.w,
                                  it->u.box.box.h);
            break;
        case FDK_REC_POP_LAYER:
            fdk_canvas_pop_layer(cv);
            break;
        case FDK_REC_POP_LAYER_EX:
            fdk_canvas_pop_layer_ex(cv, &it->u.comp);
            break;
        case FDK_REC_PUSH_MASK:
            fdk_canvas_push_mask(cv, it->u.path.path, it->u.path.rule);
            break;
        case FDK_REC_POP_MASK:
            fdk_canvas_pop_mask(cv);
            break;
        case FDK_REC_PUSH_CLIP:
            fdk_canvas_push_clip(cv, it->u.box.box);
            break;
        case FDK_REC_POP_CLIP:
            fdk_canvas_pop_clip(cv);
            break;
        case FDK_REC_GRADIENT:
            fdk_canvas_gradient(cv, it->u.box.box, it->u.box.grad);
            break;
        case FDK_REC_SHADOW:
            fdk_canvas_shadow(cv, it->u.box.box, it->u.box.shadow.dx, it->u.box.shadow.dy,
                              it->u.box.shadow.blur, it->u.box.shadow.inner, it->u.box.color);
            break;
        case FDK_REC_DRAW_TEXT:
            fdk_canvas_draw_text(cv, it->u.text.font, it->u.text.x, it->u.text.y,
                                 it->u.text.text, it->u.text.len, it->u.text.color);
            break;
        default:
            break;
        }
    }
    cv->rec = keep;
    return true;
}
