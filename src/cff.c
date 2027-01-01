/*
 * FDK — CFF (Compact Font Format) outlines. OpenType/CFF fonts ('OTTO')
 * store Type 2 charstrings instead of TrueType 'glyf' data; this is a
 * charstring interpreter that emits cubic Bezier outlines: the DICT
 * operators, global and local subrs with their biases, the flex
 * operators, CID-keyed fonts (FDArray/FDSelect) and the legacy seac
 * accents of endchar. Hinting operators are parsed and skipped — FDK
 * renders CFF unhinted and grid-fits the scaled outline (glyph.c).
 *
 * CFF2 ('CFF2' table) is read the same way: a top DICT of a known
 * length, no names, no charset, the private DICT of each font DICT at an
 * offset from that DICT, charstrings without a width and without
 * endchar, and the blend operator, whose deltas the variation store's
 * regions scale at the font's coordinates (vsindex picks the store's
 * data subtable).
 */
#include "fdk_font.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- primitives --- */

static uint32_t read_off(const uint8_t *p, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++)
        v = v << 8 | p[i];
    return v;
}

/* an INDEX: count entries, offsets are 1-based from the byte before data
 * (a CFF2 INDEX counts in 32 bits) */
typedef struct {
    const uint8_t *offs;
    int off_size;
    int count;
    const uint8_t *data;
    const uint8_t *end;
} cff_index;

static bool cff_index_parse(const uint8_t *p, uint32_t len, uint32_t off, bool cff2,
                            cff_index *ix)
{
    memset(ix, 0, sizeof(*ix));
    ix->end = p + off;
    if (off > len || len - off < 2)
        return false;
    uint32_t count;
    if (cff2) {
        if (len - off < 4)
            return false;
        count = fdk__be_u32(p + off);
        off += 4;
        if (count > 0xFFFF)
            return false;
    } else {
        count = fdk__be_u16(p + off);
        off += 2;
    }
    ix->end = p + off;
    if (count == 0)
        return true;
    if (off >= len)
        return false;
    int osz = p[off++];
    if (osz < 1 || osz > 4)
        return false;
    if ((uint64_t)(count + 1) * osz > len - off)
        return false;
    ix->offs = p + off;
    ix->off_size = osz;
    ix->count = count;
    off += (uint32_t)(count + 1) * osz;
    uint32_t first = read_off(ix->offs, osz);
    uint32_t last = read_off(ix->offs + (size_t)count * osz, osz);
    if (first < 1 || last < first || last - 1 > len - off)
        return false;
    ix->data = p + off - 1;
    ix->end = p + off + last - 1;
    return true;
}

static bool cff_index_entry(const cff_index *ix, int i, const uint8_t **ptr,
                            uint32_t *len)
{
    if (!ix || i < 0 || i >= ix->count)
        return false;
    uint32_t a = read_off(ix->offs + (size_t)i * ix->off_size, ix->off_size);
    uint32_t b = read_off(ix->offs + (size_t)(i + 1) * ix->off_size,
                          ix->off_size);
    if (a < 1 || b < a)
        return false;
    *ptr = ix->data + a;
    *len = b - a;
    return true;
}

/* ------------------------------------------------------------------ DICT --- */

typedef struct {
    double v[16];
    int n;
} cff_args;

/* operands of an operator in a DICT (12-escape operators are 1200 + x) */
static bool dict_get(const uint8_t *p, uint32_t len, int op, cff_args *out)
{
    double st[64];
    int n = 0;
    uint32_t i = 0;
    while (i < len) {
        uint8_t b = p[i++];
        if (b <= 21 || b == 22 || b == 24) {
            /* an operator (CFF2 adds a private DICT's vsindex, 22, and the
             * top DICT's vstore, 24) */
            bool hit;
            if (b == 12) {
                if (i >= len)
                    return false;
                hit = 1200 + p[i++] == op;
            } else {
                hit = b == op;
            }
            if (hit) {
                out->n = n < 16 ? n : 16;
                for (int k = 0; k < out->n; k++)
                    out->v[k] = st[k];
                return true;
            }
            n = 0;
        } else if (b == 28) {
            if (i + 2 > len)
                return false;
            if (n < 64)
                st[n++] = (double)fdk__be_i16(p + i);
            i += 2;
        } else if (b == 29) {
            if (i + 4 > len)
                return false;
            if (n < 64)
                st[n++] = (double)(int32_t)fdk__be_u32(p + i);
            i += 4;
        } else if (b == 30) {
            /* real number: nibble-encoded decimal */
            char buf[64];
            int bi = 0;
            bool done = false;
            while (i < len && !done) {
                uint8_t byte = p[i++];
                for (int h = 1; h >= 0 && !done; h--) {
                    uint8_t nib = (byte >> (h * 4)) & 0x0F;
                    switch (nib) {
                    case 0xA: buf[bi++] = '.'; break;
                    case 0xB: buf[bi++] = 'E'; buf[bi++] = '+'; break;
                    case 0xC: buf[bi++] = 'E'; buf[bi++] = '-'; break;
                    case 0xE: buf[bi++] = '-'; break;
                    case 0xF: done = true; break;
                    default: buf[bi++] = (char)('0' + nib); break;
                    }
                    if (bi >= (int)sizeof(buf) - 2)
                        return false;
                }
            }
            buf[bi] = '\0';
            if (n < 64)
                st[n++] = strtod(buf, NULL);
        } else if (b >= 32 && b <= 246) {
            if (n < 64)
                st[n++] = (double)(b - 139);
        } else if (b >= 247 && b <= 250) {
            if (i >= len)
                return false;
            if (n < 64)
                st[n++] = (double)((b - 247) * 256 + p[i] + 108);
            i++;
        } else if (b >= 251 && b <= 254) {
            if (i >= len)
                return false;
            if (n < 64)
                st[n++] = (double)(-(b - 251) * 256 - p[i] - 108);
            i++;
        } else {
            return false;
        }
    }
    return false;
}

/* ------------------------------------------------------------- the font --- */

enum {
    OP_FontMatrix = 1200 + 7,
    OP_charset = 15,
    OP_CharStrings = 17,
    OP_Private = 18,
    OP_Subrs = 19,
    OP_vsindex = 22, /* CFF2: the private DICT's default data subtable */
    OP_vstore = 24,
    OP_FDArray = 1200 + 36,
    OP_FDSelect = 1200 + 37,
};

typedef struct {
    const uint8_t *data;
    uint32_t size;
    cff_index gsubrs;
    cff_index charstrings;
    /* local subrs: one set for ordinary fonts, one per font DICT for
     * CID-keyed fonts */
    cff_index *lsubrs;
    int nfds;
    int *fd_ivs; /* CFF2: the private DICT's vsindex per font DICT */
    const uint8_t *fdselect;
    uint32_t fdselect_len;
    const uint8_t *charset;
    uint32_t charset_len;
    int charset_predef;
    double unit; /* charstring unit in font units (head.unitsPerEm based) */
    bool cff2;    /* a CFF2 table: no widths, blend reads the store */
    const uint8_t *vstore; /* CFF2: the item variation store, NULL when none */
    uint32_t vstore_len;
    const struct fdk_var *var; /* the coordinates of the variation store */
} cff_t;

/* the Subrs INDEX of a private DICT at [size, offset] (the offset is
 * from the start of the table, in a font DICT too); the Subrs offset
 * itself is relative to the private DICT start */
static bool parse_private(const cff_t *cff, const cff_args *priv, cff_index *lsubrs, int *ivs)
{
    memset(lsubrs, 0, sizeof(*lsubrs));
    if (ivs)
        *ivs = 0;
    if (priv->n < 2)
        return true;
    double size = priv->v[0], off = priv->v[1];
    if (size < 0 || off < 0 || off > cff->size || size > cff->size - off)
        return false;
    const uint8_t *pd = cff->data + (uint32_t)off;
    uint32_t plen = (uint32_t)size;
    cff_args subs;
    if (cff->cff2 && ivs && dict_get(pd, plen, OP_vsindex, &subs) && subs.n >= 1 &&
        subs.v[0] >= 0 && subs.v[0] <= 65535)
        *ivs = (int)subs.v[0];
    if (dict_get(pd, plen, OP_Subrs, &subs) && subs.n >= 1) {
        /* the offset is relative to the private DICT's start and is not
         * bounded by the DICT's size: the INDEX usually follows the DICT
         * and in CID-keyed fonts lies far past it (Noto Sans CJK: a
         * 31-byte DICT, its Subrs 526 bytes on). Only the table bounds it */
        double so = subs.v[0];
        if (so < 0 || so > cff->size)
            return false;
        uint32_t abs = (uint32_t)(pd - cff->data) + (uint32_t)so;
        if (abs > cff->size ||
            !cff_index_parse(cff->data, cff->size, abs, cff->cff2, lsubrs))
            return false;
    }
    return true;
}

void fdk__cff_done(fdk_sfnt *sf)
{
    cff_t *cff = sf->cff_ctx;
    if (cff) {
        free(cff->lsubrs);
        free(cff->fd_ivs);
        free(cff);
    }
    sf->cff_ctx = NULL;
}

/* bind the CFF table of a parsed OpenType font; NULL when malformed */
static cff_t *cff_bind(const fdk_sfnt *sf)
{
    cff_t *cff = calloc(1, sizeof(*cff));
    if (!cff)
        return NULL;
    cff->data = sf->cff;
    cff->size = sf->cff_len;
    cff->cff2 = sf->cff2;
    cff->var = sf->var;
    if (cff->size < 4)
        goto bad;
    uint32_t hdr = cff->data[2];
    if (hdr < 4 || hdr > cff->size)
        goto bad;
    cff_index names, top, strings;
    const uint8_t *topd;
    uint32_t toplen;
    if (cff->cff2) {
        /* the top DICT's length is in the header; the global subrs
         * INDEX follows it */
        if (cff->data[0] != 2 || hdr < 5 || cff->size < 5)
            goto bad;
        uint32_t top_len = fdk__be_u16(cff->data + 3);
        if (hdr + top_len > cff->size)
            goto bad;
        topd = cff->data + hdr;
        toplen = top_len;
        if (!cff_index_parse(cff->data, cff->size, hdr + top_len, true, &cff->gsubrs))
            goto bad;
    } else {
        if (!cff_index_parse(cff->data, cff->size, hdr, false, &names) ||
            !cff_index_parse(cff->data, cff->size,
                             (uint32_t)(names.end - cff->data), false, &top) ||
            !cff_index_parse(cff->data, cff->size,
                             (uint32_t)(top.end - cff->data), false, &strings) ||
            !cff_index_parse(cff->data, cff->size,
                             (uint32_t)(strings.end - cff->data), false, &cff->gsubrs))
            goto bad;
        if (!cff_index_entry(&top, 0, &topd, &toplen))
            goto bad;
    }

    cff_args a;
    if (!dict_get(topd, toplen, OP_CharStrings, &a) || a.n < 1 ||
        a.v[0] < 0 || a.v[0] > cff->size ||
        !cff_index_parse(cff->data, cff->size, (uint32_t)a.v[0], cff->cff2,
                         &cff->charstrings) ||
        cff->charstrings.count < 1)
        goto bad;

    /* charstring units -> font units, as FreeType reads them: a font
     * matrix in the top dictionary scales the charstring units to the
     * em of head.unitsPerEm (the usual 1/1000 leaves 1000 units to the
     * em); without one the charstring coordinates are font units
     * already (a 64-unit em bitmap font, as Unifont) */
    double m00 = 0;
    if (dict_get(topd, toplen, OP_FontMatrix, &a) && a.n >= 6 && a.v[0] != 0)
        m00 = a.v[0];
    cff->unit = m00 > 0 ? m00 * sf->units_per_em : 1.0;

    if (cff->cff2) {
        a.n = 0;
        if (dict_get(topd, toplen, OP_vstore, &a) && a.n >= 1 && a.v[0] > 0 &&
            a.v[0] + 2 <= cff->size) {
            /* the offset names a uint16 length; the store follows it */
            uint32_t at = (uint32_t)a.v[0] + 2, rest = cff->size - at;
            uint32_t len = fdk__be_u16(cff->data + (uint32_t)a.v[0]);
            cff->vstore = cff->data + at;
            cff->vstore_len = len < rest ? len : rest;
        }
    }
    if (!cff->cff2) {
    a.n = 0;
    if (dict_get(topd, toplen, OP_charset, &a) && a.n >= 1 && a.v[0] > 0 &&
        a.v[0] <= cff->size) {
        uint32_t off = (uint32_t)a.v[0];
        cff->charset = cff->data + off;
        cff->charset_len = cff->size - off;
    } else if (a.n >= 1) {
        cff->charset_predef = (int)a.v[0];
    }
    }

    a.n = 0;
    if (dict_get(topd, toplen, OP_FDArray, &a) && a.n >= 1 && a.v[0] > 0 &&
        a.v[0] <= cff->size) {
        /* CID-keyed and CFF2: one private DICT per font DICT */
        cff_index fda;
        if (!cff_index_parse(cff->data, cff->size, (uint32_t)a.v[0], cff->cff2, &fda) ||
            fda.count < 1)
            goto bad;
        cff->lsubrs = calloc((size_t)fda.count, sizeof(*cff->lsubrs));
        cff->fd_ivs = calloc((size_t)fda.count, sizeof(*cff->fd_ivs));
        if (!cff->lsubrs || !cff->fd_ivs)
            goto bad;
        cff->nfds = fda.count;
        for (int i = 0; i < fda.count; i++) {
            const uint8_t *fd;
            uint32_t fdlen;
            cff_args priv;
            if (!cff_index_entry(&fda, i, &fd, &fdlen))
                goto bad;
            if (!dict_get(fd, fdlen, OP_Private, &priv))
                priv.n = 0;
            if (!parse_private(cff, &priv, &cff->lsubrs[i], &cff->fd_ivs[i]))
                goto bad;
        }
        a.n = 0;
        if (dict_get(topd, toplen, OP_FDSelect, &a) && a.n >= 1 &&
            a.v[0] > 0 && a.v[0] <= cff->size) {
            cff->fdselect = cff->data + (uint32_t)a.v[0];
            cff->fdselect_len = cff->size - (uint32_t)a.v[0];
        }
    } else {
        cff->lsubrs = calloc(1, sizeof(*cff->lsubrs));
        cff->fd_ivs = calloc(1, sizeof(*cff->fd_ivs));
        if (!cff->lsubrs || !cff->fd_ivs)
            goto bad;
        cff->nfds = 1;
        cff_args priv;
        if (!dict_get(topd, toplen, OP_Private, &priv))
            priv.n = 0;
        if (parse_private(cff, &priv, &cff->lsubrs[0], &cff->fd_ivs[0]))
            return cff;
        goto bad;
    }
    return cff;
bad:
    fdk__cff_done(&(fdk_sfnt){ .cff_ctx = cff });
    return NULL;
}

/* ------------------------------------------------------------ charstrings --- */

/* the regions a CFF2 data subtable may address for a blend */
#define CFF2_REGIONS 64

typedef struct {
    const cff_t *cff;
    cff_index lsubrs;
    fdk_outline *o;
    double x, y; /* current point, charstring units */
    double unit;
    int depth;
    int steps;
    unsigned hints; /* the stem hints so far, counted across the subroutines
                      (a hintmask skips a bit per hint) */
    bool ok;
    bool width_seen; /* the width allowance was consumed; subrs inherit
                     * this so a subroutine never re-eats a width
                     * operand (the allowance belongs to the top-level
                     * charstring alone) */
    bool cff2;       /* a CFF2 charstring: blend and vsindex, no width */
    double scalars[CFF2_REGIONS]; /* the region scalars of the blend's data subtable */
    int n_scalars;
    bool blended; /* CFF2: a blend ran (vsindex comes before the first) */
} cs_ctx;

/* the stack of a charstring: CFF2's limit is 513 operands */
#define CS_STACK 513

/* the region scalars of the variation store's data subtable `outer` for
 * a blend; false when there are too many regions or the store is bad.
 * Without a store a blend has no deltas. */
static bool cff2_scalars(cs_ctx *c, int outer)
{
    c->n_scalars = 0;
    if (!c->cff->vstore || outer < 0)
        return !c->cff->vstore;
    int n = fdk__var_store_scalars(c->cff->var, c->cff->vstore, c->cff->vstore_len,
                                   (uint32_t)outer, c->scalars, CFF2_REGIONS);
    if (n < 0)
        return false;
    c->n_scalars = n;
    return true;
}

static void emit_move(cs_ctx *c, double x, double y)
{
    if (!fdk__outline_push(c->o, x * c->unit, y * c->unit, true))
        c->ok = false;
    c->x = x;
    c->y = y;
}

static void emit_pt(cs_ctx *c, double x, double y, bool on)
{
    if (!fdk__outline_pt(c->o, x * c->unit, y * c->unit, on))
        c->ok = false;
    c->x = x;
    c->y = y;
}

static int subr_bias(int n)
{
    return n < 1233 ? 107 : n < 33900 ? 1131 : 32768;
}

/* Standard encoding codes of the accents seac uses, as standard string
 * ids; the base letters are the ASCII ones (sid = code - 31) */
static int seac_accent_sid(int code)
{
    switch (code) {
    case 193: return 124; /* grave */
    case 194: return 125; /* acute */
    case 195: return 126; /* circumflex */
    case 196: return 127; /* tilde */
    case 197: return 128; /* macron */
    case 198: return 129; /* breve */
    case 199: return 130; /* dotaccent */
    case 200: return 131; /* dieresis */
    case 202: return 132; /* ring */
    case 203: return 133; /* cedilla */
    case 205: return 134; /* hungarumlaut */
    case 206: return 135; /* ogonek */
    case 207: return 136; /* caron */
    default: return -1;
    }
}

/* gid of the glyph carrying a standard string id, through the charset */
static uint16_t sid_to_gid(const cff_t *cff, int sid)
{
    if (sid < 0)
        return 0;
    if (cff->charset_predef == 0)
        /* ISOAdobe: gid n carries standard string n */
        return sid < cff->charstrings.count ? (uint16_t)sid : 0;
    if (!cff->charset || cff->charset_predef)
        return 0; /* Expert charsets: no table at hand */
    uint8_t fmt = cff->charset[0];
    int gid = 1;
    uint32_t i = 1;
    while (gid < cff->charstrings.count) {
        if (fmt == 0) {
            if (i + 1 >= cff->charset_len)
                return 0;
            int s = fdk__be_u16(cff->charset + i);
            i += 2;
            if (s == sid)
                return (uint16_t)gid;
            gid++;
        } else if (fmt == 1 || fmt == 2) {
            if (i + 2 >= cff->charset_len)
                return 0;
            int first = fdk__be_u16(cff->charset + i);
            int nleft = fmt == 1 ? cff->charset[i + 2]
                                 : fdk__be_u16(cff->charset + i + 2);
            i += fmt == 1 ? 3 : 4;
            if (sid >= first && sid <= first + nleft)
                return (uint16_t)(gid + sid - first);
            gid += nleft + 1;
        } else {
            return 0;
        }
    }
    return 0;
}

static bool run_charstring(cs_ctx *c, const uint8_t *p, uint32_t len,
                           double *st, int *np);

static bool call_subr(cs_ctx *c, const cff_index *ix, double arg,
                      double *st, int *np)
{
    int idx = (int)arg + subr_bias(ix->count);
    const uint8_t *sp;
    uint32_t sl;
    if (idx < 0 || !cff_index_entry(ix, idx, &sp, &sl))
        return false;
    if (c->depth >= 10)
        return false;
    c->depth++;
    bool ok = run_charstring(c, sp, sl, st, np);
    c->depth--;
    return ok;
}

/* arithmetic and logic operators (12 x); false on an unknown operator.
 * The `put`/`get` transient array belongs to one charstring run. */
static bool cs_arith(int op, double *st, int *n, double *regs)
{
    double a, b;
    int i, j;
    switch (op) {
    case 3: /* and */
    case 4: /* or */
        if (*n < 2)
            return false;
        a = st[*n - 2];
        b = st[*n - 1];
        st[*n - 2] = op == 3 ? (a != 0 && b != 0) : (a != 0 || b != 0);
        *n -= 1;
        return true;
    case 5: /* not */
        if (*n < 1)
            return false;
        st[*n - 1] = st[*n - 1] == 0;
        return true;
    case 9: /* abs */
        if (*n < 1)
            return false;
        st[*n - 1] = st[*n - 1] < 0 ? -st[*n - 1] : st[*n - 1];
        return true;
    case 10: /* add */
    case 11: /* sub */
    case 12: /* div */
    case 24: /* mul */
        if (*n < 2)
            return false;
        a = st[*n - 2];
        b = st[*n - 1];
        if (op == 10)
            st[*n - 2] = a + b;
        else if (op == 11)
            st[*n - 2] = a - b;
        else if (op == 24)
            st[*n - 2] = a * b;
        else
            st[*n - 2] = b != 0 ? a / b : 0;
        *n -= 1;
        return true;
    case 14: /* neg */
        if (*n < 1)
            return false;
        st[*n - 1] = -st[*n - 1];
        return true;
    case 15: /* eq */
        if (*n < 2)
            return false;
        st[*n - 2] = st[*n - 2] == st[*n - 1];
        *n -= 1;
        return true;
    case 18: /* drop */
        if (*n < 1)
            return false;
        *n -= 1;
        return true;
    case 20: /* put */
        if (*n < 2)
            return false;
        i = (int)st[*n - 1];
        if (i >= 0 && i < 32)
            regs[i] = st[*n - 2];
        *n -= 2;
        return true;
    case 21: /* get */
        if (*n < 1)
            return false;
        i = (int)st[*n - 1];
        st[*n - 1] = i >= 0 && i < 32 ? regs[i] : 0;
        return true;
    case 22: /* ifelse */
        if (*n < 4)
            return false;
        st[*n - 4] = st[*n - 2] <= st[*n - 1] ? st[*n - 4] : st[*n - 3];
        *n -= 3;
        return true;
    case 23: /* random */
        if (*n >= CS_STACK)
            return false;
        st[(*n)++] = 0;
        return true;
    case 26: /* sqrt */
        if (*n < 1)
            return false;
        a = st[*n - 1];
        st[*n - 1] = 0;
        if (a > 0) { /* Newton's method, no libm */
            double r = a > 1 ? a / 2 : 1;
            for (i = 0; i < 40; i++)
                r = 0.5 * (r + a / r);
            st[*n - 1] = r;
        }
        return true;
    case 27: /* dup */
        if (*n < 1 || *n >= CS_STACK)
            return false;
        st[*n] = st[*n - 1];
        *n += 1;
        return true;
    case 28: /* exch */
        if (*n < 2)
            return false;
        a = st[*n - 2];
        st[*n - 2] = st[*n - 1];
        st[*n - 1] = a;
        return true;
    case 29: /* index */
        if (*n < 1)
            return false;
        i = (int)st[*n - 1];
        st[*n - 1] = i >= 0 && i < *n - 1 ? st[*n - 2 - i] : 0;
        return true;
    case 30: /* roll */
        if (*n < 2)
            return false;
        j = (int)st[*n - 2];
        i = (int)st[*n - 1];
        *n -= 2;
        if (i < 0 || i > *n)
            return true;
        for (; j < 0; j++) {
            double t = st[*n - i];
            for (int k = 0; k < i - 1; k++)
                st[*n - i + k] = st[*n - i + k + 1];
            st[*n - 1] = t;
        }
        for (; j > 0; j--) {
            double t = st[*n - 1];
            for (int k = i - 1; k > 0; k--)
                st[*n - i + k] = st[*n - i + k - 1];
            st[*n - i] = t;
        }
        return true;
    default:
        return false;
    }
}

/* The operand stack is SHARED with subroutines: callsubr hands the
 * caller's stack to the subr and the subr's results stay on it when
 * it returns (Type2 semantics — a per-call empty stack would starve
 * subrs of their arguments and lose their results). The transients
 * (regs) stay per program. */
static bool run_charstring(cs_ctx *c, const uint8_t *p, uint32_t len,
                           double *st, int *np)
{
    double regs[32] = {0};
    int n = *np; /* current depth; written back at every exit */
    uint32_t i = 0;
#define CS_RET(v) do { *np = n; return (v); } while (0)
    while (i < len && c->ok) {
        if (++c->steps > 400000)
            CS_RET(false);
        uint8_t b = p[i++];
        if (b == 28) { /* shortint: a 16-bit integer follows */
            if (i + 2 > len || n >= CS_STACK)
                CS_RET(false);
            st[n++] = (double)(int16_t)((uint16_t)p[i] << 8 | p[i + 1]);
            i += 2;
            continue;
        }
        if (b >= 32) {
            /* number */
            double v;
            if (b <= 246) {
                v = (double)(b - 139);
            } else if (b <= 250) {
                if (i >= len)
                    CS_RET(false);
                v = (double)((b - 247) * 256 + p[i++] + 108);
            } else if (b <= 254) {
                if (i >= len)
                    CS_RET(false);
                v = (double)(-(b - 251) * 256 - p[i++] - 108);
            } else { /* 255: 16.16 fixed */
                if (i + 4 > len)
                    CS_RET(false);
                v = (double)(int32_t)fdk__be_u32(p + i) / 65536.0;
                i += 4;
            }
            if (n >= CS_STACK)
                CS_RET(false);
            st[n++] = v;
            continue;
        }
        if (b == 12) {
            if (i >= len)
                CS_RET(false);
            uint8_t op = p[i++];
            double x0 = c->x, y0 = c->y;
            switch (op) {
            case 35: { /* flex: dx1 dy1 ... dx6 dy6 fd, two curves */
                if (n < 13)
                    CS_RET(false);
                double px = x0, py = y0;
                for (int k = 0; k < 6; k++) {
                    px += st[k * 2];
                    py += st[k * 2 + 1];
                    emit_pt(c, px, py, k == 2 || k == 5);
                }
                n = 0;
                break;
            }
            case 34: { /* hflex: dx1 dx2 dy2 dx3 dx4 dx5 dx6 */
                if (n < 7)
                    CS_RET(false);
                double px = x0 + st[0];
                emit_pt(c, px, y0, false);
                px += st[1];
                emit_pt(c, px, y0 + st[2], false);
                px += st[3];
                emit_pt(c, px, y0 + st[2], true); /* join keeps the y */
                px += st[4];
                emit_pt(c, px, y0 + st[2], false);
                px += st[5];
                emit_pt(c, px, y0, false);
                px += st[6];
                emit_pt(c, px, y0, true);
                n = 0;
                break;
            }
            case 36: { /* hflex1: dx1 dy1 dx2 dy2 dx3 dx4 dx5 dy5 dx6 */
                if (n < 9)
                    CS_RET(false);
                double px = x0 + st[0], py = y0 + st[1];
                emit_pt(c, px, py, false);
                px += st[2];
                py += st[3];
                emit_pt(c, px, py, false);
                px += st[4];
                emit_pt(c, px, py, true); /* join keeps the y */
                px += st[5];
                emit_pt(c, px, py, false);
                px += st[6];
                py += st[7];
                emit_pt(c, px, py, false);
                px += st[8];
                emit_pt(c, px, y0, true);
                n = 0;
                break;
            }
            case 37: { /* flex1: dx1 dy1 ... dx5 dy5 d6 */
                if (n < 11)
                    CS_RET(false);
                double px = x0, py = y0, sumx = 0, sumy = 0;
                for (int k = 0; k < 5; k++) {
                    px += st[k * 2];
                    py += st[k * 2 + 1];
                    sumx += st[k * 2];
                    sumy += st[k * 2 + 1];
                    emit_pt(c, px, py, k == 2);
                }
                if (sumx < 0)
                    sumx = -sumx;
                if (sumy < 0)
                    sumy = -sumy;
                /* d6 is a dx when the curve is more horizontal */
                if (sumx > sumy)
                    px += st[10];
                else
                    py += st[10];
                emit_pt(c, px, py, true);
                n = 0;
                break;
            }
            case 17: /* pop */
                break;
            default:
                if (!cs_arith(op, st, &n, regs))
                    CS_RET(false);
                break;
            }
            continue;
        }
        if (b == 10 || b == 29) { /* callsubr / callgsubr */
            if (n < 1)
                CS_RET(false);
            double arg = st[--n];
            if (!call_subr(c, b == 10 ? &c->lsubrs : &c->cff->gsubrs,
                           arg, st, &n))
                CS_RET(false);
            continue;
        }
        if (b == 11) { /* return */
            CS_RET(true);
        }
        if (c->cff2 && b == 16) { /* blend: the operands, their deltas per
                                   * region, their count */
            if (n < 1)
                CS_RET(false);
            c->blended = true;
            int nb = (int)st[n - 1], k = c->n_scalars;
            if (nb < 1 || n - 1 < nb * (k + 1))
                CS_RET(false);
            int base = n - 1 - nb * (k + 1), delta = base + nb;
            for (int i = 0; i < nb; i++) {
                double v = st[base + i];
                for (int r = 0; r < k; r++)
                    v += st[delta + i * k + r] * c->scalars[r];
                st[base + i] = v;
            }
            n = base + nb;
            continue;
        }
        if (c->cff2 && b == 15) { /* vsindex: the data subtable of the blends,
                                   * before the first blend */
            if (n != 1 || c->blended || st[0] < 0 || st[0] > 65535 ||
                !cff2_scalars(c, (int)st[0]))
                CS_RET(false);
            n = 0;
            continue;
        }
        if (b == 14) { /* endchar */
            if (n >= 5) { /* width adx ady bchar achar */
                memmove(st, st + 1, (size_t)(n - 1) * sizeof(*st));
                n--;
            }
            if (n == 4) {
                /* seac: base at the origin, accent displaced by (adx, ady) */
                double adx = st[0], ady = st[1];
                int bchar = (int)st[2], achar = (int)st[3];
                int bsid = bchar >= 32 && bchar < 127 ? bchar - 31 : -1;
                uint16_t base = sid_to_gid(c->cff, bsid);
                uint16_t accent = sid_to_gid(c->cff, seac_accent_sid(achar));
                const uint8_t *sp;
                uint32_t sl;
                n = 0;
                if (base && cff_index_entry(&c->cff->charstrings, base, &sp, &sl)) {
                    cs_ctx sub = *c;
                    double sst[CS_STACK];
                    int sn = 0;
                    sub.depth = c->depth + 1;
                    sub.x = 0;
                    sub.y = 0;
                    run_charstring(&sub, sp, sl, sst, &sn);
                }
                if (accent && cff_index_entry(&c->cff->charstrings, accent, &sp, &sl)) {
                    cs_ctx sub = *c;
                    double sst[CS_STACK];
                    int sn = 0;
                    sub.depth = c->depth + 1;
                    sub.x = adx; /* movetos are relative: shift the pen */
                    sub.y = ady;
                    run_charstring(&sub, sp, sl, sst, &sn);
                }
            }
            CS_RET(c->ok);
        }
        /* The first stack-clearing operator may carry a width as its
         * first operand: stems and rmoveto take pairs, hmoveto and
         * vmoveto a single value. */
        bool single_arg = (b == 4 || b == 22);
        if (!c->width_seen && ((n & 1) != (single_arg ? 1u : 0u))) {
            for (int k = 1; k < n; k++)
                st[k - 1] = st[k];
            n--;
        }
        c->width_seen = true;
        switch (b) {
        case 1: case 3: case 18: case 23: /* hstem vstem hstemhm vstemhm */
            c->hints += (unsigned)(n / 2);
            n = 0;
            break;
        case 19: case 20: /* hintmask cntrmask: skip the mask bytes */
            c->hints += (unsigned)(n / 2);
            i += (c->hints + 7) / 8;
            n = 0;
            break;
        case 21: /* rmoveto */
            if (n < 2)
                CS_RET(false);
            emit_move(c, c->x + st[0], c->y + st[1]);
            n = 0;
            break;
        case 22: /* hmoveto */
            if (n < 1)
                CS_RET(false);
            emit_move(c, c->x + st[0], c->y);
            n = 0;
            break;
        case 4: /* vmoveto */
            if (n < 1)
                CS_RET(false);
            emit_move(c, c->x, c->y + st[0]);
            n = 0;
            break;
        case 5: /* rlineto */
            for (int k = 0; k + 1 < n; k += 2)
                emit_pt(c, c->x + st[k], c->y + st[k + 1], true);
            n = 0;
            break;
        case 6: /* hlineto: horizontal first, then alternating */
        case 7: /* vlineto */
            for (int k = 0; k < n; k++) {
                if ((k & 1) == (b == 6 ? 0 : 1))
                    emit_pt(c, c->x + st[k], c->y, true);
                else
                    emit_pt(c, c->x, c->y + st[k], true);
            }
            n = 0;
            break;
        case 8: /* rrcurveto */
            for (int k = 0; k + 5 < n; k += 6) {
                double px = c->x, py = c->y;
                emit_pt(c, px + st[k], py + st[k + 1], false);
                emit_pt(c, px + st[k] + st[k + 2], py + st[k + 1] + st[k + 3],
                        false);
                emit_pt(c, px + st[k] + st[k + 2] + st[k + 4],
                        py + st[k + 1] + st[k + 3] + st[k + 5], true);
            }
            n = 0;
            break;
        case 24: /* rcurveline: {6 operands}+ 2: curves, then a line */
        case 25: { /* rlinecurve: {2 operands}+ 6: lines, then a curve */
            int n_curve, n_line;
            if (b == 24) {
                if (n < 8 || (n - 2) % 6 != 0)
                    CS_RET(false);
                n_curve = (n - 2) / 6;
                n_line = 1;
            } else {
                if (n < 8 || (n - 6) % 2 != 0)
                    CS_RET(false);
                n_line = (n - 6) / 2;
                n_curve = 1;
            }
            int k = 0;
            if (b == 25) {
                for (int q = 0; q < n_line; q++, k += 2)
                    emit_pt(c, c->x + st[k], c->y + st[k + 1], true);
                n_line = 0;
            }
            for (int q = 0; q < n_curve; q++, k += 6) {
                double px = c->x, py = c->y;
                emit_pt(c, px + st[k], py + st[k + 1], false);
                emit_pt(c, px + st[k] + st[k + 2], py + st[k + 1] + st[k + 3],
                        false);
                emit_pt(c, px + st[k] + st[k + 2] + st[k + 4],
                        py + st[k + 1] + st[k + 3] + st[k + 5], true);
            }
            for (int q = 0; q < n_line; q++, k += 2)
                emit_pt(c, c->x + st[k], c->y + st[k + 1], true);
            n = 0;
            break;
        }
        case 26: /* vvcurveto */
        case 27: { /* hhcurveto: every curve runs along one axis, with
                    * one offset across: two offsets along the axis, one
                    * across, one along; an odd count starts with the
                    * other axis's offset of the first control point */
            int k = 0;
            bool h = b == 27;
            double x = c->x, y = c->y;
            if (n & 1) {
                if (h)
                    y += st[k++];
                else
                    x += st[k++];
            }
            for (; k + 4 <= n; k += 4) {
                /* hh: dx1 dx2 dy2 dx3; vv: dy1 dx2 dy2 dy3 */
                double p1x = x, p1y = y, p2x, p2y, ex, ey;
                if (h) {
                    p1x += st[k];
                    p2x = p1x + st[k + 1];
                    p2y = y + st[k + 2];
                    ex = p2x + st[k + 3];
                    ey = p2y;
                } else {
                    p1y += st[k];
                    p2x = x + st[k + 1];
                    p2y = p1y + st[k + 2];
                    ex = p2x;
                    ey = p2y + st[k + 3];
                }
                emit_pt(c, p1x, p1y, false);
                emit_pt(c, p2x, p2y, false);
                emit_pt(c, ex, ey, true);
                x = ex;
                y = ey;
            }
            n = 0;
            break;
        }
        case 30: /* vhcurveto */
        case 31: { /* hvcurveto: 4 args per curve, a 5th on the last */
            int k = 0;
            bool horiz = b == 31;
            while (k < n) {
                if (k + 4 > n)
                    CS_RET(false);
                /* the last curve alone may take a fifth argument */
                bool extra = n - k == 5;
                double px = c->x, py = c->y;
                double last = extra ? st[k + 4] : 0;
                if (horiz) {
                    /* starts horizontal, ends vertical */
                    emit_pt(c, px + st[k], py, false);
                    emit_pt(c, px + st[k] + st[k + 1], py + st[k + 2], false);
                    emit_pt(c, px + st[k] + st[k + 1] + last,
                            py + st[k + 2] + st[k + 3], true);
                } else {
                    /* starts vertical, ends horizontal */
                    emit_pt(c, px, py + st[k], false);
                    emit_pt(c, px + st[k + 1], py + st[k] + st[k + 2], false);
                    emit_pt(c, px + st[k + 1] + st[k + 3],
                            py + st[k] + st[k + 2] + last, true);
                }
                k += extra ? 5 : 4;
                horiz = !horiz;
            }
            n = 0;
            break;
        }
        default:
            CS_RET(false);
        }
    }
    CS_RET(c->ok);
}

/* the font DICT index of a glyph in a CID-keyed font */
static int glyph_fd(const cff_t *cff, uint16_t gid)
{
    if (cff->nfds <= 1)
        return 0;
    int fd = -1;
    if (cff->fdselect && cff->fdselect_len >= 1) {
        uint8_t fmt = cff->fdselect[0];
        if (fmt == 0 && cff->fdselect_len >= (uint32_t)gid + 2) {
            fd = cff->fdselect[1 + gid];
        } else if (fmt == 3 && cff->fdselect_len >= 3) {
            int ranges = fdk__be_u16(cff->fdselect + 1);
            uint32_t at = 3;
            for (int r = 0; r <= ranges && at + 2 < cff->fdselect_len; r++) {
                int first = fdk__be_u16(cff->fdselect + at);
                uint8_t f = cff->fdselect[at + 2];
                at += 3;
                if (gid < first) {
                    if (r == 0)
                        fd = f;
                    break;
                }
                fd = f;
            }
        }
    }
    if (fd < 0 || fd >= cff->nfds)
        fd = 0;
    return fd;
}

bool fdk__cff_outline(const fdk_sfnt *sf, uint16_t gid, fdk_outline *o)
{
    if (!sf->cff)
        return false;
    /* the table is parsed once per font */
    if (!sf->cff_ctx)
        ((fdk_sfnt *)sf)->cff_ctx = cff_bind(sf);
    cff_t *cff = sf->cff_ctx;
    if (!cff)
        return false;
    o->cubic = true;
    const uint8_t *cs;
    uint32_t len;
    if (!cff_index_entry(&cff->charstrings, gid, &cs, &len))
        return false;
    cs_ctx c;
    memset(&c, 0, sizeof(c));
    c.cff = cff;
    c.o = o;
    c.unit = cff->unit;
    int fd = glyph_fd(cff, gid);
    c.lsubrs = cff->lsubrs[fd];
    /* ok gates the run loop — it must start TRUE; the memset above
     * leaves it false and the charstring never executes (the bug
     * behind every CFF glyph coming out empty) */
    c.ok = true;
    c.cff2 = cff->cff2;
    c.width_seen = cff->cff2; /* CFF2 charstrings carry no width */
    /* the blends start at the font DICT's data subtable (its private
     * DICT's vsindex, 0 by default) */
    if (cff->cff2 && !cff2_scalars(&c, cff->fd_ivs[fd]))
        return false;
    double st[CS_STACK];
    int n = 0;
    run_charstring(&c, cs, len, st, &n);
    /* drop degenerate contours (single points from malformed data) */
    for (int i = 0; i < o->n; i++) {
        if (o->c[i].n < 2) {
            free(o->c[i].pts);
            o->c[i] = o->c[o->n - 1];
            o->n--;
            i--;
        }
    }
    return true;
}
