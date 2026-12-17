/* Code editor: editable, highlighted code for tool builders (shader editors,
 * script consoles, config files). It runs on the text fields' engine
 * (cui_textedit.c: caret, undo history, insertion, word motion) and the code
 * block's highlighter (cui_code.c). Lines sit on a monospace grid without
 * wrapping, and only the lines in view are tokenized and drawn, so files of
 * many thousands of lines stay fast. */
#include "cui_internal.h"


#define CUI__ED_SALT  0xED17C0DEu
#define CUI__ED_BAR   12.0f     /* scrollbar zones along the right and bottom edges */
#define CUI__ED_INSET 6.0f      /* above the first line and below the last */
#define CUI__ED_GAP   8.0f      /* between the gutter and the code */

typedef struct {
    cui_edit_state ed;          /* first: caret, anchor and undo history, as in every text field */
    double sy;                  /* scroll, points */
    float sx;
    int pref_col;               /* column kept by up and down, -1 none */
    int drag, drag_a, drag_b;   /* pointer drag unit (1 char, 2 word, 3 line) and the unit pressed */
    int bar_drag;               /* scrollbar thumb held: 1 vertical, 2 horizontal */
    float bar_grab, bar_t;
    double last_activity;
    int mode;                   /* bar: 0 none, 1 find, 2 go to line */
    char query[128], go[24];
    bool tab_free;              /* Esc released Tab: the next one moves focus */
    bool bar_focus;             /* give the bar's field focus this frame */
    bool pend_sel, pend_goto, pend_find, init;
    int pend_a, pend_c, pend_line, pend_col;
    float focus_t;
    /* 最长一行的实际排版宽度缓存（富文本按比例字体量，比按字节×列宽准） */
    float max_line_w;
    int   max_line_len;
    float max_line_size;
    bool  max_line_ok;
    /* 内联图片行：![alt](path) 的纹理会话 */
    struct { char rel[192]; cui_texture tex; int w, h; bool fail; } img[16];
    int nimg;
    /* 这一帧被点中的内联图片（相对路径）；结果里的 clicked_image 指过来 */
    char click_rel[192];
    bool img_press;             /* 按下时落在内联图片上：松开同一张图才算点开 */
} cui__ed_state;

/* One frame of editing: the caller's buffer and the line index. */
typedef struct {
    cui_ctx *ui;
    cui__ed_state *st;
    char *buf;
    size_t cap;
    int len;
    int *ls, nl, maxlen;        /* line starts (ls[nl] = len + 1), count, longest line in bytes */
    int tab;
    bool use_tabs, ro;
    bool changed, refused, reveal, center;
} cui__ed;

/* ---- text model ---- */

/* ---- 内联图片行 ---- */
#define CUI__ED_IMG_LINES 5   /* 一张图占的行数（含它自己这一行） */

static int cui__ed_end(const cui__ed *E, int line);

/* 一行文本（不含换行）是 ![alt](path) 时取出路径。 */
static bool ed_line_pick_image(const char *s, int n, char *rel, size_t cap) {
    while (n > 0 && (s[0] == ' ' || s[0] == '\t')) { s++; n--; }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    if (n < 6 || s[0] != '!' || s[1] != '[') return false;
    const char *q = memchr(s, '(', (size_t)n);
    if (!q || n < (q - s) + 2 || s[n - 1] != ')') return false;
    size_t len = (size_t)((s + n - 1) - (q + 1));
    if (len == 0 || len + 1 > cap) return false;
    memcpy(rel, q + 1, len);
    rel[len] = 0;
    return true;
}

/* 整行是图片引用时取出相路径。 */
static bool ed_line_image(cui__ed *E, int line, char *rel, size_t cap) {
    if (!E || line < 0 || line >= E->nl) return false;
    int a = E->ls[line];
    return ed_line_pick_image(E->buf + a, cui__ed_end(E, line) - a, rel, cap);
}

static cui_texture ed_image_tex(cui_ctx *ui, cui__ed_state *st, const char *base, const char *rel, int *w, int *h) {
    for (int i = 0; i < st->nimg; i++)
        if (!strcmp(st->img[i].rel, rel)) {
            *w = st->img[i].w;
            *h = st->img[i].h;
            return st->img[i].tex;
        }
    if (st->nimg >= 16) return 0;
    char abs[512];
    if (rel[0] == '/' || (rel[0] && rel[1] == ':')) snprintf(abs, sizeof abs, "%s", rel);
    else snprintf(abs, sizeof abs, "%.400s/%s", base ? base : ".", rel);
    int iw = 0, ih = 0;
    cui_texture t = cui_image_load(ui, abs, &iw, &ih);
    int k = st->nimg++;
    snprintf(st->img[k].rel, sizeof st->img[k].rel, "%s", rel);
    st->img[k].tex = t;
    st->img[k].w = iw;
    st->img[k].h = ih;
    st->img[k].fail = t == 0;
    *w = iw;
    *h = ih;
    return t;
}

/* 前 line 行里有多少张图片（每张多占 CUI__ED_IMG_LINES-1 行）。 */
static int ed_images_before(cui__ed *E, int line, const char *base) {
    (void)base;
    int n = 0;
    char rel[192];
    for (int i = 0; i < line && i < E->nl; i++)
        if (ed_line_image(E, i, rel, sizeof rel)) n++;
    return n;
}

/* 第 line 行的 y 偏移（行号 + 图片多占的行）。 */
static int ed_visual_line(cui__ed *E, int line, const char *base) {
    return line + ed_images_before(E, line, base) * (CUI__ED_IMG_LINES - 1);
}

/* 视觉行号 → 文本行号（点击命用）。 */
static int ed_text_line_at(cui__ed *E, double vy, const char *base) {
    if (vy < 0) return 0;
    char rel[192];
    int k = 0;
    for (int i = 0; i < E->nl; i++) {
        int span = 1 + (ed_line_image(E, i, rel, sizeof rel) ? CUI__ED_IMG_LINES - 1 : 0);
        if (vy < (double)(k + span)) return i;
        k += span;
    }
    (void)base;
    return E->nl - 1;
}

static void cui__ed_index(cui__ed *E) {
    const char *b = E->buf, *end = b + E->len, *p = b;
    int n = 1;
    while ((p = memchr(p, '\n', (size_t)(end - p))) != NULL) { n++; p++; }
    E->ls = cui__frame_alloc(E->ui, sizeof(int) * (size_t)(n + 1));
    int k = 1, maxlen = 0;
    E->ls[0] = 0;
    for (p = b; (p = memchr(p, '\n', (size_t)(end - p))) != NULL; p++) {
        int at = (int)(p - b);
        if (at - E->ls[k - 1] > maxlen) maxlen = at - E->ls[k - 1];
        E->ls[k++] = at + 1;
    }
    if (E->len - E->ls[n - 1] > maxlen) maxlen = E->len - E->ls[n - 1];
    E->ls[n] = E->len + 1;
    E->nl = n;
    E->maxlen = maxlen;
}

static int cui__ed_end(const cui__ed *E, int line) { return E->ls[line + 1] - 1; }

static int cui__ed_line_of(const cui__ed *E, int pos) {
    int lo = 0, hi = E->nl - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (E->ls[mid] <= pos) lo = mid; else hi = mid - 1;
    }
    return lo;
}

/* 当作标题画的那一行：第一行有内容的行。绘制、点击定位和光标都得用同一个判定，
 * 否则标题行按 1.7 倍字号画、却按原字号量，点击和选区就会歪（中文尤其明显）。 */
static int cui__ed_title_line(const cui__ed *E) {
    for (int i = 0; i < E->nl; i++) {
        int a = E->ls[i], b = cui__ed_end(E, i);
        while (a < b && (E->buf[a] == ' ' || E->buf[a] == '\t' || E->buf[a] == '\r')) a++;
        if (a < b) return i;
    }
    return -1;
}

/* Width of one code point in monospace cells: East Asian wide glyphs take two
 * cells, everything else one. Tabs are handled by the callers. */
static bool cui__cp_wide(unsigned cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || cp == 0x2329 || cp == 0x232A ||
           (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE10 && cp <= 0xFE19) ||
           (cp >= 0xFE30 && cp <= 0xFE6F) ||
           (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x1F300 && cp <= 0x1F64F) ||
           (cp >= 0x1F900 && cp <= 0x1F9FF) ||
           (cp >= 0x20000 && cp <= 0x3FFFD);
}

static int cui__cp_cells(const char *s, int i, int len) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) return 1;
    int n = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    unsigned cp = n == 2 ? (unsigned)(c & 0x1F) : n == 3 ? (unsigned)(c & 0x0F) : (unsigned)(c & 0x07);
    for (int k = 1; k < n && i + k < len; k++) {
        unsigned char cc = (unsigned char)s[i + k];
        if ((cc & 0xC0) != 0x80) break;
        cp = (cp << 6) | (unsigned)(cc & 0x3F);
    }
    return cui__cp_wide(cp) ? 2 : 1;
}

/* Column after s[a, b) when it starts at column c: tabs go to the next stop,
 * an East Asian wide glyph takes two columns. */
static int cui__ed_adv(const char *s, int a, int b, int tab, int c) {
    for (int i = a; i < b; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '\t') c = (c / tab + 1) * tab;
        else if ((ch & 0xC0) != 0x80) c += cui__cp_cells(s, i, b);
    }
    return c;
}
/* Column of byte b in the line that starts at a. */
static int cui__ed_col(const char *s, int a, int b, int tab) { return cui__ed_adv(s, a, b, tab, 0); }

/* The byte boundary in [a, e) nearest to column x. */
static int cui__ed_at_col(const char *s, int a, int e, float x, int tab) {
    int c = 0, i = a;
    while (i < e) {
        int nc = s[i] == '\t' ? (c / tab + 1) * tab : c + cui__cp_cells(s, i, e);
        if (x < (float)(c + nc) * 0.5f) break;
        c = nc;
        i = cui__utf8_next(s, e, i);
    }
    return i;
}

static int cui__ed_pos(const cui__ed *E, int line, float col) {
    line = CUI_CLAMP(line, 0, E->nl - 1);
    return cui__ed_at_col(E->buf, E->ls[line], cui__ed_end(E, line), col, E->tab);
}

/* ---- 富文本行内样式（标记定义放前面，量宽度要用） ----
 * **粗体** *斜体* ~~删除~~ `代码` <u>下划线</u> ---- */
enum { MDR_BOLD = 1, MDR_EM = 2, MDR_STRIKE = 4, MDR_CODE = 8, MDR_HEAD = 16, MDR_UNDER = 32,
       MDR_MARK = 128 };
typedef struct { int a, b; unsigned char st; } cui__mdr;
/* 行首块前缀：0 无，1 无序，2 未完成，3 已完成，4 引用，5 已取消；
 * indent 是前缀前面缩进的字节数（4 个空格 = 一级），用于多级列表 */
typedef struct { int kind, a, b, indent; } cui__md_prefix;
static int cui__md_scan(const char *s, int ls, int le, cui__mdr *out, int cap, cui__md_prefix *pf);

/* 富文本量宽度的上下文：非 NULL 时 cui__ed_w 按行内样式（比例字体、加大字号）量，
 * 而不是按等宽字体量。绘制和点击定位都靠它，光标才不会和字错位。 */
typedef struct {
    const char *buf;
    int ls, le;
    float size; int tab; float cw;
    bool caret_line;            /* 光标行：标记要占位置 */
    bool title;                 /* 标题行：整体放大 */
} cui__ed_mctx;
static const cui__ed_mctx *cui__ed_m;

/* 一段文字在给定字体下的宽度，tab 按 tab 个字符宽 */
static float cui__ed_run_w(cui_ctx *ui, cui_font font, float size, int tab, float cw,
                           const char *s, int a, int b) {
    float w = 0;
    int start = a;
    for (int i = a; i < b; i++) {
        if (s[i] == '\t') {
            if (i > start) w += cui__text_width(ui, font, size, s + start, i - start, false);
            w += (float)tab * cw;
            start = i + 1;
        }
    }
    if (b > start) w += cui__text_width(ui, font, size, s + start, b - start, false);
    return w;
}

/* 富文本行从 from 到 to 的实际可见宽度（不含被隐藏的标记、含行首符号占位） */
static float cui__ed_span_w(cui_ctx *ui, const cui__ed_mctx *m, int from, int to) {
    cui__mdr runs[192];
    cui__md_prefix pf = { 0, 0, 0 };
    int n = cui__md_scan(m->buf, m->ls, m->le, runs, 192, &pf);
    float x = 0;
    if (pf.kind && !m->caret_line) {
        /* 缩进是纯文字宽度（不能用 cui__ed_w，它会把自己算的符号占位再加一遍） */
        x += cui__ed_run_w(ui, CUI_FONT_BODY, m->size, m->tab, m->cw, m->buf, m->ls, m->ls + pf.indent);
        x += pf.kind == 4 ? 10.0f : pf.kind == 1 ? 14.0f : 18.0f;
    }
    for (int k = 0; k < n; k++) {
        int a = runs[k].a, b = runs[k].b;
        if (b <= a) continue;
        bool mark = (runs[k].st & MDR_MARK) != 0;
        if (mark && !m->caret_line) continue;
        unsigned char st = (unsigned char)(runs[k].st & ~MDR_MARK);
        float size = (st & MDR_HEAD) ? m->size * 1.26f : m->size;
        if (m->title) size = m->size * 1.7f;
        cui_font font = (st & (MDR_HEAD | MDR_BOLD) || m->title) ? CUI_FONT_MEDIUM : CUI_FONT_BODY;
        if (st & MDR_CODE) font = CUI_FONT_MONO;
        if (b <= from) {
            x += cui__ed_run_w(ui, font, size, m->tab, m->cw, m->buf, a, b);
            continue;
        }
        if (a >= to) break;
        x += cui__ed_run_w(ui, font, size, m->tab, m->cw, m->buf, CUI_MAX(a, from), CUI_MIN(b, to));
    }
    return x;
}

/* Pixel width of s[a, b) in the editor's font; a tab advances `tab` cells. */
static float cui__ed_w(cui_ctx *ui, float size, int tab, float cw, const char *s, int a, int b) {
    if (cui__ed_m && cui__ed_m->buf == s) return cui__ed_span_w(ui, cui__ed_m, a, b);
    float w = 0;
    int start = a;
    for (int i = a; i < b; i++) {
        if (s[i] == '\t') {
            if (i > start) w += cui__text_width(ui, CUI_FONT_MONO, size, s + start, i - start, true);
            w += (float)tab * cw;
            start = i + 1;
        }
    }
    if (b > start) w += cui__text_width(ui, CUI_FONT_MONO, size, s + start, b - start, true);
    return w;
}

/* The byte boundary in s[a, e) nearest to pixel x from the line start. */
static int cui__ed_at_x(cui_ctx *ui, float size, int tab, float cw, const char *s, int a, int e, float x) {
    if (cui__ed_m && cui__ed_m->buf == s) {   /* 富文本：按实际排版的字宽找位置 */
        int i = a;
        while (i < e) {
            int j = cui__utf8_next(s, e, i);
            float wa = cui__ed_span_w(ui, cui__ed_m, a, i), wb = cui__ed_span_w(ui, cui__ed_m, a, j);
            if (x < wa + (wb - wa) * 0.5f) return i;
            i = j;
        }
        return e;
    }
    float acc = 0, tabw = (float)tab * cw;
    int i = a;
    while (i < e) {
        int j = cui__utf8_next(s, e, i);
        float w = s[i] == '\t' ? tabw : cui__text_width(ui, CUI_FONT_MONO, size, s + i, j - i, true);
        if (x < acc + w * 0.5f) break;
        acc += w;
        i = j;
    }
    return i;
}

static int cui__ed_caret_col(const cui__ed *E, int pos) {
    int line = cui__ed_line_of(E, pos);
    return cui__ed_col(E->buf, E->ls[line], pos, E->tab);
}

/* first character of the line that is not a space or a tab */
static int cui__ed_first_text(const cui__ed *E, int line) {
    int i = E->ls[line], e = cui__ed_end(E, line);
    while (i < e && (E->buf[i] == ' ' || E->buf[i] == '\t')) i++;
    return i;
}

/* Replace [a, b) with t. An edit that does not fit in the buffer is refused
 * whole and reported; the caret lands after the new text. */
static bool cui__ed_replace(cui__ed *E, int a, int b, const char *t, int n, int kind) {
    if (E->ro) return false;
    int m = 0;
    for (int i = 0; i < n; i++) if (t[i] != '\r') m++;
    if ((size_t)(E->len - (b - a) + m) + 1 > E->cap) { E->refused = true; return false; }
    if (m == 0 && b == a) return false;
    cui_edit_state *e = &E->st->ed;
    cui__edit_undo_push(E->ui, e, E->buf, kind);
    cui__edit_delete(E->buf, &E->len, a, b);
    int got = cui__edit_insert(E->buf, &E->len, E->cap, a, t, n);
    e->cursor = e->anchor = e->last_cursor = a + got;
    E->changed = E->reveal = true;
    E->st->pref_col = -1;
    cui__ed_index(E);
    return true;
}

static void cui__ed_move(cui__ed *E, int to, bool extend) {
    cui_edit_state *e = &E->st->ed;
    e->cursor = CUI_CLAMP(to, 0, E->len);
    if (!extend) e->anchor = e->cursor;
    E->reveal = true;
}

static int cui__ed_class(unsigned char c) { return cui__edit_is_word(c) ? 1 : (c == ' ' || c == '\t') ? 2 : 3; }

/* The word, space run or symbol at pos (double-click). */
static void cui__ed_word_at(const cui__ed *E, int pos, int *a, int *b) {
    const char *s = E->buf;
    int at = pos;
    if (at >= E->len || s[at] == '\n') at = pos - 1;
    if (at < 0 || s[at] == '\n') { *a = *b = pos; return; }
    int k = cui__ed_class((unsigned char)s[at]);
    if (k == 3) { *a = at; *b = cui__utf8_next(s, E->len, at); return; }
    int i = at, j = at;
    while (i > 0 && s[i - 1] != '\n' && cui__ed_class((unsigned char)s[i - 1]) == k) i--;
    while (j < E->len && s[j] != '\n' && cui__ed_class((unsigned char)s[j]) == k) j++;
    *a = i; *b = j;
}

/* The whole line at pos, with its newline (triple-click, the gutter). */
static void cui__ed_line_at(const cui__ed *E, int pos, int *a, int *b) {
    int line = cui__ed_line_of(E, pos);
    *a = E->ls[line];
    *b = CUI_MIN(E->ls[line + 1], E->len);
}

/* ---- brackets ---- */

static int cui__ed_partner(char c, int *dir) {
    switch (c) {
    case '(': *dir = 1; return ')';
    case '[': *dir = 1; return ']';
    case '{': *dir = 1; return '}';
    case ')': *dir = -1; return '(';
    case ']': *dir = -1; return '[';
    case '}': *dir = -1; return '{';
    default: return 0;
    }
}

static int cui__ed_match(const char *s, int len, int at) {
    int dir = 0, other = cui__ed_partner(s[at], &dir), depth = 0;
    for (int i = at; i >= 0 && i < len; i += dir) {
        if (s[i] == s[at]) depth++;
        else if (s[i] == other && --depth == 0) return i;
    }
    return -1;
}

/* The bracket beside the caret (before it first) and its partner. */
static void cui__ed_brackets(const cui__ed *E, int caret, int *a, int *b) {
    int dir;
    *a = *b = -1;
    for (int k = 0; k < 2; k++) {
        int at = k == 0 ? caret - 1 : caret;
        if (at < 0 || at >= E->len || !cui__ed_partner(E->buf[at], &dir)) continue;
        int m = cui__ed_match(E->buf, E->len, at);
        if (m >= 0) { *a = at; *b = m; return; }
    }
}

/* ---- find ---- */


static bool cui__ed_hit(const char *s, int len, int i, const char *q, int qn) {
    if (qn <= 0 || i < 0 || i + qn > len) return false;
    for (int k = 0; k < qn; k++) if (cui__ascii_lower((unsigned char)s[i + k]) != cui__ascii_lower((unsigned char)q[k])) return false;
    return true;
}

/* First match at or after from (dir > 0), or last one before from (dir < 0),
 * wrapping around the ends; -1 when there is none. Case is ignored. */
static int cui__ed_find(const char *s, int len, const char *q, int qn, int from, int dir) {
    if (qn <= 0 || qn > len) return -1;
    int last = len - qn;
    if (dir > 0) {
        for (int i = CUI_MAX(0, from); i <= last; i++) if (cui__ed_hit(s, len, i, q, qn)) return i;
        for (int i = 0; i < CUI_MIN(from, last + 1); i++) if (cui__ed_hit(s, len, i, q, qn)) return i;
    } else {
        for (int i = CUI_MIN(from - 1, last); i >= 0; i--) if (cui__ed_hit(s, len, i, q, qn)) return i;
        for (int i = last; i >= CUI_MAX(0, from); i--) if (cui__ed_hit(s, len, i, q, qn)) return i;
    }
    return -1;
}

static void cui__ed_find_go(cui__ed *E, int from, int dir) {
    const char *q = E->st->query;
    int qn = (int)strlen(q);
    int at = cui__ed_find(E->buf, E->len, q, qn, from, dir);
    if (at < 0) return;
    E->st->ed.anchor = at;
    E->st->ed.cursor = at + qn;
    E->reveal = E->center = true;
    E->st->pref_col = -1;
}

/* ---- indentation ---- */

/* Tab and Shift+Tab over the selected lines (or the caret's line). */
static void cui__ed_indent(cui__ed *E, bool out) {
    cui_edit_state *e = &E->st->ed;
    int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
    int l0 = cui__ed_line_of(E, s0), l1 = cui__ed_line_of(E, s1);
    if (s1 > s0 && l1 > l0 && s1 == E->ls[l1]) l1--;   /* a selection that ends at a line start leaves that line alone */
    int lines = l1 - l0 + 1, a = E->ls[l0], b = cui__ed_end(E, l1);
    int *start = cui__frame_alloc(E->ui, sizeof(int) * (size_t)lines * 2), *delta = start + lines;
    char *t = cui__frame_alloc(E->ui, (size_t)(b - a) + (size_t)lines * (size_t)E->tab + 1);
    int n = 0, total = 0;
    for (int k = 0; k < lines; k++) {
        int ls = E->ls[l0 + k], le = cui__ed_end(E, l0 + k), i = ls;
        start[k] = ls;
        delta[k] = 0;
        if (!out && le > ls) {
            if (E->use_tabs) t[n++] = '\t';
            else for (int j = 0; j < E->tab; j++) t[n++] = ' ';
            delta[k] = E->use_tabs ? 1 : E->tab;
        } else if (out) {
            if (i < le && E->buf[i] == '\t') i++;
            else while (i < le && i - ls < E->tab && E->buf[i] == ' ') i++;
            delta[k] = -(i - ls);
        }
        memcpy(t + n, E->buf + i, (size_t)(le - i));
        n += le - i;
        if (k < lines - 1) t[n++] = '\n';
        total += delta[k];
    }
    bool any = false;
    for (int k = 0; k < lines; k++) any |= delta[k] != 0;
    if (!any) return;
    int c0 = e->cursor, a0 = e->anchor;
    if (!cui__ed_replace(E, a, b, t, n, 3)) return;
    /* keep the selection on the same text */
    int map[2], src[2] = { c0, a0 };
    for (int m = 0; m < 2; m++) {
        int p = src[m];
        if (p < a) { map[m] = p; continue; }
        if (p > b) { map[m] = p + total; continue; }
        int k = lines - 1, before = 0;
        while (k > 0 && start[k] > p) k--;
        for (int j = 0; j < k; j++) before += delta[j];
        int own = out ? -CUI_MIN(-delta[k], p - start[k]) : (p > start[k] ? delta[k] : 0);
        map[m] = p + before + own;
    }
    e->cursor = e->last_cursor = map[0];
    e->anchor = map[1];
}

/* Markdown 富文本的列表行首标记：这一行以列表标记开头时，把下一行该用的标记写进
 * out（Tab 后的缩进不算，由调用方另补）；返回标记字节数，*old_len 得到本行
 * 缩进 + 标记的字节数。不是列表返回 0。 */
static int cui__ed_md_marker(const char *s, int ls, int le, char *out, int cap, int *old_len) {
    *old_len = 0;
    int i = ls;
    while (i < le && (s[i] == ' ' || s[i] == '\t')) i++;
    int ind = i - ls;
    const char *r = s + i;
    int rl = le - i;
    /* - [ ] / - [x] / - [X]：续行补一个未勾选的方框 */
    if (rl >= 5 && r[0] == '-' && r[1] == ' ' && r[2] == '[' &&
        (r[3] == ' ' || r[3] == 'x' || r[3] == 'X') && r[4] == ']' && (rl == 5 || r[5] == ' ')) {
        memcpy(out, "- [ ] ", 6);
        *old_len = ind + (rl > 5 ? 6 : 5);
        return 6;
    }
    /* - / * / + 无序列表 */
    if (rl >= 2 && (r[0] == '-' || r[0] == '*' || r[0] == '+') && r[1] == ' ') {
        out[0] = r[0];
        out[1] = ' ';
        *old_len = ind + 2;
        return 2;
    }
    /* ☐ / ☑ / ✘ 待办符号：续行补一个空的 ☐ */
    if (rl >= 4 && (memcmp(r, "\xE2\x98\x90 ", 4) == 0 || memcmp(r, "\xE2\x98\x91 ", 4) == 0 ||
                    memcmp(r, "\xE2\x9C\x98 ", 4) == 0)) {
        memcpy(out, "\xE2\x98\x90 ", 4);
        *old_len = ind + 4;
        return 4;
    }
    /* 1. / 1) 有序列表：编号 +1 */
    int d = 0;
    while (d < rl && d < 9 && r[d] >= '0' && r[d] <= '9') d++;
    if (d > 0 && d + 1 < rl && (r[d] == '.' || r[d] == ')') && r[d + 1] == ' ') {
        int num = 0, w = 0, v;
        char tmp[12];
        for (int q = 0; q < d; q++) num = num * 10 + (r[q] - '0');
        v = num + 1;
        do { tmp[w++] = (char)('0' + v % 10); v /= 10; } while (v > 0 && w < 11);
        if (w + 2 > cap) return 0;
        for (int q = 0; q < w; q++) out[q] = tmp[w - 1 - q];
        out[w] = r[d];
        out[w + 1] = ' ';
        *old_len = ind + d + 2;
        return w + 2;
    }
    return 0;
}

/* Enter: a new line at the indentation of this one, a level deeper after an
 * opening brace (C-like languages) or a colon (Python); between a pair of
 * braces the closing one moves down a line of its own. In the Markdown (rich)
 * editor a line that starts with a list marker continues the list on the new
 * line, numbered items going up by one. */
static void cui__ed_newline(cui__ed *E, int lang_kind, bool md) {
    cui_edit_state *e = &E->st->ed;
    int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
    int line = cui__ed_line_of(E, s0), ls = E->ls[line];
    int ind_end = CUI_MIN(cui__ed_first_text(E, line), s0);
    int k = s0;
    while (k > ls && (E->buf[k - 1] == ' ' || E->buf[k - 1] == '\t')) k--;
    char before = k > ls ? E->buf[k - 1] : 0;
    bool deeper = (lang_kind == 1 && (before == '{' || before == '[' || before == '(')) || (lang_kind == 2 && before == ':');
    int j = s1;
    while (j < E->len && (E->buf[j] == ' ' || E->buf[j] == '\t')) j++;
    char after = j < E->len ? E->buf[j] : 0;
    bool split = lang_kind == 1 && ((before == '{' && after == '}') || (before == '[' && after == ']') || (before == '(' && after == ')'));
    char marker[16];
    int mlen = 0;
    if (md && s0 == s1 && !deeper && !split) {
        int le = cui__ed_end(E, line), old_len = 0;
        mlen = cui__ed_md_marker(E->buf, ls, le, marker, (int)sizeof marker, &old_len);
        if (mlen > 0 && s0 >= ls + old_len) {
            /* 标记后面什么也没有：Enter 结束列表，删掉标记、留下缩进 */
            int empty = 1;
            for (int q = ls + old_len; q < le; q++)
                if (E->buf[q] != ' ' && E->buf[q] != '\t' && E->buf[q] != '\r') { empty = 0; break; }
            if (empty) {
                int ft = cui__ed_first_text(E, line);
                if (cui__ed_replace(E, ft, s0, "", 0, 3))
                    e->cursor = e->anchor = e->last_cursor = ft;
                return;
            }
        } else {
            mlen = 0;
        }
    }
    int ind = ind_end - ls, unit = E->use_tabs ? 1 : E->tab;
    char *t = cui__frame_alloc(E->ui, (size_t)(ind * 2 + unit + mlen + 3));
    int n = 0;
    t[n++] = '\n';
    memcpy(t + n, E->buf + ls, (size_t)ind); n += ind;
    if (mlen > 0) { memcpy(t + n, marker, (size_t)mlen); n += mlen; }
    if (deeper) { if (E->use_tabs) t[n++] = '\t'; else for (int i = 0; i < unit; i++) t[n++] = ' '; }
    int caret = n;
    if (split) { t[n++] = '\n'; memcpy(t + n, E->buf + ls, (size_t)ind); n += ind; }
    if (!cui__ed_replace(E, s0, split ? j : s1, t, n, 3)) return;
    e->cursor = e->anchor = e->last_cursor = s0 + caret;
}

/* Typing: replaces the selection. A closing brace typed on a line of only
 * indentation steps back a level. */
static void cui__ed_type(cui__ed *E, const char *text, int n, int lang_kind) {
    cui_edit_state *e = &E->st->ed;
    int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
    if (lang_kind == 1 && n == 1 && (text[0] == '}' || text[0] == ']' || text[0] == ')') && s0 == s1) {
        int line = cui__ed_line_of(E, s0), ls = E->ls[line];
        if (cui__ed_first_text(E, line) == s0 && s0 > ls && text[0] == '}') {
            int i = s0;
            if (E->buf[i - 1] == '\t') i--;
            else while (i > ls && s0 - i < E->tab && E->buf[i - 1] == ' ') i--;
            char *t = cui__frame_alloc(E->ui, (size_t)(i - ls) + 2);
            memcpy(t, E->buf + ls, (size_t)(i - ls));
            t[i - ls] = '}';
            cui__ed_replace(E, ls, s0, t, i - ls + 1, 1);
            return;
        }
    }
    cui__ed_replace(E, s0, s1, text, n, s1 > s0 ? 3 : 1);
}

/* Whether a block comment is open after s[i, e) when one was open before
 * (in): a quick scan that follows the tokenizer (strings end at the line
 * end; a line without a '/' cannot open one). */
static bool cui__ed_scan_line(const cui__lang *L, const char *s, int i, int e, bool in) {
    if (!in && !memchr(s + i, '/', (size_t)(e - i))) return false;
    size_t lc = L->line_comment ? strlen(L->line_comment) : 0;
    while (i < e) {
        if (in) {
            while (i < e && !(s[i] == '*' && i + 1 < e && s[i + 1] == '/')) i++;
            if (i < e) { i += 2; in = false; }
            continue;
        }
        char c = s[i];
        if (lc && (size_t)(e - i) >= lc && strncmp(s + i, L->line_comment, lc) == 0) break;
        if (c == '/' && i + 1 < e && s[i + 1] == '*') { in = true; continue; }
        if (c == '"' || c == '\'' || (c == '`' && L->backtick)) {
            i++;
            while (i < e && s[i] != c) { if (s[i] == '\\' && i + 1 < e) i++; i++; }
            if (i < e) i++;
            continue;
        }
        i++;
    }
    return in;
}

/* Block comment open at the start of line `upto`. */
static bool cui__ed_block_state(const cui__ed *E, const cui__lang *L, int upto) {
    if (!L->block_comments) return false;
    bool in = false;
    for (int line = 0; line < upto; line++) in = cui__ed_scan_line(L, E->buf, E->ls[line], cui__ed_end(E, line), in);
    return in;
}

/* ---- painting ---- */

typedef struct {
    cui_id sid;
    const char *text;           /* a copy of the lines in view; text[0] is byte `base` */
    int base, first, count, nl;
    const int *ls;              /* starts of the lines in view and the one after */
    bool in_block, json, empty, focused, show_line, ro;
    cui__lang lang;
    int tab, cursor, anchor, caret_line, caret_col;
    int br_line[2], br_pos[2];  /* 配对括号所在行与它在缓冲区里的字节位置 */
    const char *query; int qn;
    const cui_text_mark *marks; int nmarks;   /* the app's marks that reach the lines in view */
    cui_color mark_colors[7];
    const char *placeholder;
    float size, lh, cw, gutter, view_h;
    double sy, max_sy;
    float sx, max_sx, bar_t;
    int bar_big;                /* 1 vertical thumb held or hovered, 2 horizontal */
    double caret_phase;
    cui_color colors[CUI__TK_COUNT];
    cui_color num, num_on, band, sel, match, match_edge, brk, brk_edge, caret, muted, line, bar;
    bool rich;                  /* Markdown 富文本模式：标记隐藏、行内样式绘制 */
    cui_color md_fg, md_dim, md_code, md_danger;
    const int *danger_lines;    /* 1-based lines to paint in md_danger */
    int danger_count;
    cui__ed_state *st;          /* 图片缓存所在的编辑器状态 */
    const char *image_base;
    int first_vis, caret_vis;   /* 换成“视觉行号”（图片要占多行） */
    int title_line;             /* 第一行有效内容：当标题画 */
    int vc0, vc1;               /* columns in view */
} cui__ed_paint;

static int cui__md_scan(const char *s, int ls, int le, cui__mdr *out, int cap, cui__md_prefix *pf) {
    int n = 0;
    pf->kind = 0;
    pf->a = pf->b = 0;
    pf->indent = 0;
    unsigned char head = 0;
    int i = ls;
    int h = ls;
    while (h < le && s[h] == '#') h++;
    if (h > ls && (h == le || s[h] == ' ')) {
        head = MDR_HEAD;
        int e = h;
        while (e < le && s[e] == ' ') e++;
        if (n < cap) out[n++] = (cui__mdr){ ls, e, MDR_MARK };
        i = e;
    }
    /* 行首块前缀：- [ ] / - [x] / - / * / + / > / ☐ ☑ ✘。
     * 允许缩进：每缩进一个 tab 就是一个更高的列表层级。 */
    if (i < le) {
        int ind_end = i, kind = 0, pend;
        while (ind_end < le && (s[ind_end] == ' ' || s[ind_end] == '\t')) ind_end++;
        pend = ind_end;
        if (le - ind_end >= 6 && s[ind_end] == '-' && s[ind_end + 1] == ' ' && s[ind_end + 2] == '[' &&
            (s[ind_end + 3] == ' ' || s[ind_end + 3] == 'x' || s[ind_end + 3] == 'X') &&
            s[ind_end + 4] == ']' && s[ind_end + 5] == ' ') {
            kind = s[ind_end + 3] == ' ' ? 2 : 3;
            pend = ind_end + 6;
        } else if ((s[ind_end] == '-' || s[ind_end] == '*' || s[ind_end] == '+') &&
                   ind_end + 1 < le && s[ind_end + 1] == ' ') {
            kind = 1;
            pend = ind_end + 2;
        } else if (s[ind_end] == '>' && ind_end + 1 < le && s[ind_end + 1] == ' ') {
            kind = 4;
            pend = ind_end + 2;
        } else if ((unsigned char)s[ind_end] == 0xE2 && ind_end + 3 <= le) {
            if (!memcmp(s + ind_end, "\xE2\x98\x90", 3)) kind = 2;        /* ☐ */
            else if (!memcmp(s + ind_end, "\xE2\x98\x91", 3)) kind = 3;   /* ☑ */
            else if (!memcmp(s + ind_end, "\xE2\x9C\x98", 3)) kind = 5;   /* ✘ 已取消 */
            if (kind) {
                pend = ind_end + 3;
                while (pend < le && s[pend] == ' ') pend++;
            }
        }
        if (kind) {
            /* 缩进也是一个标记位：光标行淡显，其它行不占位（用 x 偏移保留层级） */
            if (ind_end > i && n < cap) out[n++] = (cui__mdr){ i, ind_end, MDR_MARK };
            if (n < cap) out[n++] = (cui__mdr){ ind_end, pend, MDR_MARK };
            pf->kind = kind;
            pf->a = ind_end;
            pf->b = pend;
            pf->indent = ind_end - i;
            i = pend;
        }
    }
    while (i < le && n + 4 < cap) {
        /* 整行是图片引用 ![alt](path)：非光标行整行隐藏（图片由应用另外显示） */
        if (s[i] == '!' && i + 1 < le && s[i + 1] == '[') {
            const char *b = memchr(s + i, '(', (size_t)(le - i));
            if (b && s[le - 1] == ')' && memchr(b, ')', (size_t)(s + le - b)) != NULL) {
                out[n++] = (cui__mdr){ i, le, MDR_MARK };
                i = le;
                break;
            }
        }
        int mlen = 0;
        unsigned char st = 0;
        const char *cl = NULL;
        /* HTML 式的 <u>…</u>：快捷键就是插这个，单独按标签处理 */
        if (s[i] == '<' && i + 2 < le && (s[i + 1] == 'u' || s[i + 1] == 'U') && s[i + 2] == '>') {
            int close = -1;
            for (int j = i + 3; j + 3 < le; j++)
                if (s[j] == '<' && (s[j + 1] == '/') && (s[j + 2] == 'u' || s[j + 2] == 'U') && s[j + 3] == '>') {
                    close = j;
                    break;
                }
            if (close > i + 3) {
                if (n + 4 >= cap) break;
                out[n++] = (cui__mdr){ i, i + 3, MDR_MARK };
                out[n++] = (cui__mdr){ i + 3, close, (unsigned char)(MDR_UNDER | head) };
                out[n++] = (cui__mdr){ close, close + 4, MDR_MARK };
                i = close + 4;
                continue;
            }
        }
        if (i + 1 < le && s[i] == '*' && s[i + 1] == '*') { mlen = 2; st = MDR_BOLD; cl = "**"; }
        else if (i + 1 < le && s[i] == '~' && s[i + 1] == '~') { mlen = 2; st = MDR_STRIKE; cl = "~~"; }
        else if (s[i] == '`') { mlen = 1; st = MDR_CODE; cl = "`"; }
        else if (s[i] == '*') { mlen = 1; st = MDR_EM; cl = "*"; }
        if (mlen) {
            int j = i + mlen, close = -1;
            while (j + mlen <= le) {
                if (memcmp(s + j, cl, (size_t)mlen) == 0) { close = j; break; }
                j++;
            }
            if (close > i + mlen) {
                out[n++] = (cui__mdr){ i, i + mlen, MDR_MARK };
                out[n++] = (cui__mdr){ i + mlen, close, (unsigned char)(st | head) };
                out[n++] = (cui__mdr){ close, close + mlen, MDR_MARK };
                i = close + mlen;
                continue;
            }
        }
        int j = i + 1;
        while (j < le) {
            char c = s[j];
            /* '<' 也要停：否则行中的 <u> 会被前面的普通文字一口吞掉 */
            if (c == '*' || c == '~' || c == '`' || c == '<') break;
            j++;
        }
        out[n++] = (cui__mdr){ i, j, head };
        i = j;
    }
    return n;
}

static void cui__ed_rich_line(cui_ctx *ui, const cui__ed_paint *p, const char *s, int ls, int le,
                              float x0, float y, bool caret_line, bool title, float fh, bool danger) {
    cui__mdr runs[192];
    cui__md_prefix pf = { 0, 0, 0 };
    int n = cui__md_scan(s, ls, le, runs, 192, &pf);
    float x = x0;
    cui_color base = danger ? p->md_danger : p->md_fg;
    /* 非当前行：把行首标记画成符号（任务框 / 项目符号 / 引用条）。
     * 缩进用 x 偏移保留，所以多级列表有层级；无序列表按层级换符号。 */
    if (pf.kind && !caret_line) {
        x = x0 + cui__ed_run_w(ui, CUI_FONT_BODY, p->size, p->tab, p->cw, s, ls, ls + pf.indent);
        if (pf.kind == 4) {
            cui_draw_rect(ui, (cui_rect){ x, y, 2, fh }, CUI_CORNERS(1), p->md_dim);
            x += 10;
        } else if (pf.kind == 1) {
            int lvl = pf.indent / 4;
            const char *dot = lvl <= 0 ? "\xE2\x80\xA2" : lvl == 1 ? "\xE2\x97\xA6" : "\xE2\x96\xAA";
            cui__draw_text_line(ui, CUI_FONT_BODY, p->size, x, y, base, dot, 3, false);
            x += 14;
        } else {
            const char *box = pf.kind == 5 ? "\xE2\x9C\x98" : pf.kind == 3 ? "\xE2\x98\x91" : "\xE2\x98\x90";
            cui_color bc = pf.kind == 5 ? (cui_color){ 198, 74, 74, 255 }
                         : pf.kind == 3 ? p->caret : p->md_dim;
            cui__draw_text_line(ui, CUI_FONT_BODY, p->size, x, y, bc, box, 3, false);
            x += 18;
        }
    }
    for (int k = 0; k < n; k++) {
        int a = runs[k].a, b = runs[k].b;
        if (b <= a) continue;
        bool mark = (runs[k].st & MDR_MARK) != 0;
        if (mark && !caret_line) continue;   /* 非当前行：标记不占位（真正的所见即所得） */
        unsigned char st = (unsigned char)(runs[k].st & ~MDR_MARK);
        float w = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, b) -
                  cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, a);
        float size = (st & MDR_HEAD) ? p->size * 1.26f : p->size;
        if (title) size = p->size * 1.7f;   /* 第一行是标题：更大更深 */
        cui_font font = (st & (MDR_HEAD | MDR_BOLD) || title) ? CUI_FONT_MEDIUM : CUI_FONT_BODY;
        cui_color col = mark ? p->md_dim : base;
        if (st & MDR_CODE) {
            font = CUI_FONT_MONO;
            cui_draw_rect(ui, (cui_rect){ x - 1, y - 1, w + 2, fh + 2 }, CUI_CORNERS(3), p->md_code);
        }
        float yy = (st & MDR_HEAD) ? y - 3.0f : title ? y - 6.0f : y;
        if (st & MDR_EM)   /* 斜体：字体里没有真斜体，用字形倾斜代替 */
            cui__draw_text_line_shear(ui, font, size, x, yy, col, s + a, b - a, false, 0.22f);
        else
            cui__draw_text_line(ui, font, size, x, yy, col, s + a, b - a, false);
        /* Inter Medium 和 Regular 只差一点点，粗体再叠一层（偏移不到 1 像素）才看得出 */
        if ((st & MDR_BOLD) && !title && !(st & MDR_EM))
            cui__draw_text_line(ui, font, size, x + CUI_MAX(0.5f, size * 0.055f), yy, col, s + a, b - a, false);
        if (st & MDR_STRIKE) cui_draw_rect(ui, (cui_rect){ x, y + fh * 0.52f, w, 1 }, CUI_CORNERS(0), col);
        if (st & MDR_UNDER) cui_draw_rect(ui, (cui_rect){ x, y + fh * 0.86f, w, 1 }, CUI_CORNERS(0), col);
        x += w;
    }
}

/* Draws s[a, b) starting at pixel x; tabs advance by tab cells. */
static void cui__ed_run(cui_ctx *ui, const cui__ed_paint *p, const char *s, int a, int b, float x, float y, cui_color c) {
    int i = a;
    while (i < b) {
        if (s[i] == '\t') { x += (float)p->tab * p->cw; i++; continue; }
        int j = i;
        while (j < b && s[j] != '\t') j++;
        cui__draw_text_line(ui, CUI_FONT_MONO, p->size, x, y, c, s + i, j - i, true);
        x += cui__text_width(ui, CUI_FONT_MONO, p->size, s + i, j - i, true);
        i = j;
    }
}

static void cui__ed_thumb(float track, double view, double max, double pos, float *at, float *len) {
    double total = view + max;
    *len = CUI_MAX(28.0f, track * (float)(view / total));
    *at = max > 0 ? (float)(pos / max) * (track - *len) : 0;
}

static void cui__paint_editor(cui_ctx *ui, cui_node *n, void *data) {
    cui__ed_paint *p = data;
    cui_rect r = n->rect;
    {   /* the wheel comes here while the pointer is over the editor and it can scroll */
        cui_rect clip = ui->dl.clip_stack[ui->dl.clip_depth - 1];
        float s = ui->scale;
        cui_rect cp = { clip.x / s, clip.y / s, clip.w / s, clip.h / s };
        cui_scroll_state *ss = cui_state(ui, p->sid, sizeof *ss);
        ss->view_w = r.w; ss->view_h = r.h;
        ss->content_w = r.w + p->max_sx;
        ss->content_h = p->max_sy > 0 ? r.h + 1e6f : r.h;
        cui__paint_add_hit(ui, p->sid, cui__rect_intersect(r, cp), CUI_NF_SCROLL_X | CUI_NF_SCROLL_Y);
    }
    if (r.h > p->view_h + 0.5f) cui_request_redraw(ui);   /* laid out taller than last frame: more lines next frame */
    bool unshaped = ui->text_unshaped;
    ui->text_unshaped = true;
    float fh = cui__font_line_height(ui, CUI_FONT_MONO, p->size);
    float ty = (p->lh - fh) * 0.5f;
    float gx = r.x + p->gutter;                     /* left edge of the code */
    float x0 = gx + CUI__ED_GAP - p->sx;            /* column 0 */
    cui_rect code = { gx, r.y, CUI_MAX(0, r.w - p->gutter), r.h };
    int s0 = CUI_MIN(p->cursor, p->anchor), s1 = CUI_MAX(p->cursor, p->anchor);
    cui_push_clip(ui, r);
    /* the caret's line, across the gutter and the code */
    if (p->show_line && s0 == s1 && p->caret_line >= p->first && p->caret_line < p->first + p->count) {
        float y = r.y + CUI__ED_INSET + (float)((double)p->caret_vis * p->lh - p->sy);
        cui_draw_rect(ui, (cui_rect){ r.x, y, r.w, p->lh }, CUI_CORNERS(0), p->band);
    }
    /* line numbers */
    if (p->gutter > CUI__ED_GAP) {
        for (int k = 0; k < p->count; k++) {
            int line = p->first + k;
            float y = r.y + CUI__ED_INSET + (float)((double)(p->first_vis + k) * p->lh - p->sy);
            const char *num = cui__frame_printf(ui, "%d", line + 1);
            float w = cui__text_width(ui, CUI_FONT_MONO, p->size, num, -1, true);
            bool on = p->show_line && line == p->caret_line;
            cui__draw_text_line(ui, CUI_FONT_MONO, p->size, gx - 10 - w, y + ty, on ? p->num_on : p->num, num, -1, true);
        }
        if (p->sx > 0.5f) cui_draw_rect(ui, (cui_rect){ gx, r.y, 1, r.h }, CUI_CORNERS(0), p->line);   /* code scrolled under the gutter */
    }
    cui_push_clip(ui, code);
    cui__tok *toks = NULL;
    int tok_cap = 0;
    bool block = p->in_block;
    int extra = 0;   /* 前面的图片行多占的行数 */
    for (int k = 0; k < p->count; k++) {
        int line = p->first + k;
        int ls = p->ls[k] - p->base, le = p->ls[k + 1] - 1 - p->base;   /* in text */
        const char *s = p->text;
        float y = r.y + CUI__ED_INSET + (float)((double)(p->first_vis + k + extra) * p->lh - p->sy);
        int als = p->ls[k], ale = p->ls[k + 1] - 1;                    /* in the buffer */
        /* 富文本：这一行按行内样式量宽度（选中、标记、光标都用同一套算法） */
        cui__ed_mctx mctx = { s, ls, le, p->size, p->tab, p->cw, line == p->caret_line,
                              line == p->title_line };
        const cui__ed_mctx *msaved = cui__ed_m;
        cui__ed_m = p->rich ? &mctx : NULL;
        /* selection */
        if (s1 > s0 && s1 > als && s0 <= ale) {
            int a = CUI_MAX(s0, als) - p->base, b = CUI_MIN(s1, ale) - p->base;
            float xa = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, a), xb = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, b);
            if (s1 > ale) xb += p->cw * 0.6f;   /* the newline is selected too */
            cui_draw_rect(ui, (cui_rect){ x0 + xa, y, xb - xa, p->lh }, CUI_CORNERS(2), p->sel);
        }
        /* the app's marks, behind the find matches */
        for (int m = 0; m < p->nmarks; m++) {
            const cui_text_mark *mk = &p->marks[m];
            if (mk->start > ale) break;
            if (mk->end <= als && !(mk->end == mk->start && mk->start == als)) continue;
            int a = CUI_MAX(mk->start, als) - p->base, b = CUI_MIN(mk->end, ale) - p->base;
            float xa = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, a), xb = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, b);
            if (xb - xa < 2) { xa -= 1; xb = xa + 2; }   /* an empty match shows as a bar */
            cui_draw_rect(ui, (cui_rect){ x0 + xa, y + 1, xb - xa, p->lh - 2 }, CUI_CORNERS(2), p->mark_colors[CUI_CLAMP(mk->color, 0, 6)]);
        }
        /* find matches */
        if (p->qn > 0) {
            for (int i = ls; i + p->qn <= le; i++) {
                if (!cui__ed_hit(s, le, i, p->query, p->qn)) continue;
                float xa = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, i), xb = cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, i + p->qn);
                cui_draw_rect_border(ui, (cui_rect){ x0 + xa - 1, y + 1, xb - xa + 2, p->lh - 2 }, CUI_CORNERS(3), p->match, p->match_edge, 1);
            }
        }
        /* the bracket pair: 按这一行真实的排版量出框，比例字体（便签）下不能用等宽列数 */
        for (int m = 0; m < 2; m++) {
            if (p->br_line[m] != line) continue;
            int b0 = ls + (p->br_pos[m] - als);
            if (b0 < ls || b0 >= le) continue;
            int b1 = cui__utf8_next(s, le, b0);
            float xa = x0 + cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, b0);
            float xb = x0 + cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, b1);
            if (xb - xa < p->cw) xb = xa + p->cw;   /* 细字符也留出看得见的框 */
            cui_draw_rect_border(ui, (cui_rect){ xa - 0.5f, y + 2, xb - xa + 1, p->lh - 4 }, CUI_CORNERS(3),
                                 p->brk, p->brk_edge, 1);
        }
        /* text: tokenized up to the last column in view */
        if (p->rich) {
            bool danger = false;
            for (int m = 0; m < p->danger_count; m++)
                if (p->danger_lines[m] == line + 1) { danger = true; break; }
            /* 图片行：只画图，不画 markdown 原文。光标行原来会把 ![](...) 整行当标记
             * 画出来，图片叠在上面遮不住时路径尾巴就从图右边露出来。 */
            char irel[192];
            bool is_img = p->image_base && ed_line_pick_image(s + ls, le - ls, irel, sizeof irel);
            if (!is_img)
                cui__ed_rich_line(ui, p, s, ls, le, x0, y + ty, line == p->caret_line, line == p->title_line, fh, danger);
            if (is_img) {
                /* 行内显示这张图，并把它多占的行算上 */
                int iw = 0, ih = 0;
                cui_texture tex = ed_image_tex(ui, p->st, p->image_base, irel, &iw, &ih);
                float maxh = (float)(CUI__ED_IMG_LINES - 1) * p->lh + p->lh * 0.85f;
                float maxw = CUI_MAX(60.0f, code.w - 8.0f);
                if (tex && iw > 0 && ih > 0) {
                    float dh = CUI_MIN(maxh, maxw * (float)ih / (float)iw);
                    float dw = dh * (float)iw / (float)ih;
                    cui_draw_image(ui, tex, (cui_rect){ x0, y + 2, dw, dh }, (cui_rect){ 0, 0, 1, 1 },
                                   CUI_CORNERS(6), (cui_color){ 255, 255, 255, 255 });
                } else {
                    cui_draw_rect(ui, (cui_rect){ x0, y + 2, maxw, maxh * 0.6f }, CUI_CORNERS(6), p->md_code);
                    cui__draw_text_line(ui, CUI_FONT_BODY, p->size, x0 + 8, y + 10, p->md_dim,
                                        "\xE5\x9B\xBE\xE7\x89\x87\xE4\xB8\xA2\xE5\xA4\xB1", -1, false);
                }
                extra += CUI__ED_IMG_LINES - 1;
            }
        } else {
        int stop = cui__ed_at_col(s, ls, le, (float)p->vc1 + 1, p->tab);
        if (stop < le) stop = cui__utf8_next(s, le, stop);
        int nn = stop - ls;
        if (nn + 1 > tok_cap) { tok_cap = nn + 1; toks = cui__frame_alloc(ui, sizeof *toks * (size_t)tok_cap); }
        bool was_block = block;
        int nt = cui__tokenize(&p->lang, p->json, s + ls, nn, &block, toks, tok_cap);
        for (int t = 0; t < nt; t++) {
            int a = ls + toks[t].start, b = a + toks[t].len;
            float xa = x0 + cui__ed_w(ui, p->size, p->tab, p->cw, s, ls, a);
            if (xa > x0 + (float)p->vc1 * p->cw) break;
            cui__ed_run(ui, p, s, a, b, xa, y + ty, p->colors[toks[t].kind]);
        }
        /* a block comment opened past the columns in view still carries on */
        if (stop < le && p->lang.block_comments) block = cui__ed_scan_line(&p->lang, s, ls, le, was_block);
        }
        cui__ed_m = msaved;
    }
    /* placeholder */
    if (p->empty && p->placeholder)
        cui__draw_text_line(ui, CUI_FONT_MONO, p->size, x0, r.y + CUI__ED_INSET + (float)(-p->sy) + ty, p->muted, p->placeholder, -1, true);
    /* caret */
    if (p->focused && p->caret_line >= p->first && p->caret_line < p->first + p->count) {
        float blink = 0.5f + 0.5f * cosf((float)p->caret_phase * 2.0f * CUI_PI / 1.06f);
        float a = (blink > 0.35f || p->caret_phase < 0.5) ? 1.0f : 0.0f;
        int y = r.y + CUI__ED_INSET + (float)((double)p->caret_vis * p->lh - p->sy);
        int k = p->caret_line - p->first;
        int lsc = p->ls[k] - p->base, lec = p->ls[k + 1] - 1 - p->base;
        char irel[192];
        bool img_line = p->rich && p->image_base &&
                        ed_line_pick_image(p->text + lsc, lec - lsc, irel, sizeof irel);
        if (!img_line) {   /* 图片行不画原文，也就不画停在原文末尾的光标 */
            int cp = CUI_CLAMP(p->cursor - p->base, lsc, lec);
            cui__ed_mctx cctx = { p->text, lsc, lec, p->size, p->tab, p->cw, true, p->caret_line == p->title_line };
            const cui__ed_mctx *csaved = cui__ed_m;
            cui__ed_m = p->rich ? &cctx : NULL;
            float cx = x0 + cui__ed_w(ui, p->size, p->tab, p->cw, p->text, lsc, cp);
            cui__ed_m = csaved;
            /* 标题行的字放大到 1.7 倍并上移 6 像素（见 cui__ed_rich_line）：光标条要跟着放大上移，
             * 否则插在中文标题里的光标会明显比字矮一截、低一截 */
            float ch = fh, cy = y + ty;
            if (p->caret_line == p->title_line) { ch = p->size * 1.7f; cy -= 6.0f; }
            cui_draw_rect(ui, (cui_rect){ roundf(cx * ui->scale) / ui->scale - 0.75f, cy, 1.5f, ch }, CUI_CORNERS(0.75f), cui_alpha(p->caret, a));
        }
    }
    cui_pop_clip(ui);
    /* scrollbars */
    if (p->bar_t > 0.01f) {
        if (p->max_sy > 0) {
            float at, len, w = p->bar_big == 1 ? 8 : 6;
            cui__ed_thumb(r.h - 6, r.h, p->max_sy, p->sy, &at, &len);
            cui_draw_rect(ui, (cui_rect){ r.x + r.w - w - 3, r.y + 3 + at, w, len }, CUI_CORNERS(w * 0.5f),
                          cui_alpha(p->bar, (p->bar_big == 1 ? 0.38f : 0.26f) * p->bar_t));
        }
        if (p->max_sx > 0) {
            float at, len, h = p->bar_big == 2 ? 8 : 6, track = code.w - 6 - (p->max_sy > 0 ? CUI__ED_BAR : 0);
            cui__ed_thumb(track, code.w, p->max_sx, p->sx, &at, &len);
            cui_draw_rect(ui, (cui_rect){ gx + 3 + at, r.y + r.h - h - 3, len, h }, CUI_CORNERS(h * 0.5f),
                          cui_alpha(p->bar, (p->bar_big == 2 ? 0.38f : 0.26f) * p->bar_t));
        }
    }
    cui_pop_clip(ui);
    ui->text_unshaped = unshaped;
}

/* ---- the editor ---- */

static cui__ed_state *cui__ed_get(cui_ctx *ui, const char *id_str) {
    return cui_state(ui, cui_make_id(ui, id_str) ^ CUI__ED_SALT, sizeof(cui__ed_state));
}

void cui_code_editor_goto(cui_ctx *ui, const char *id, int line, int column) {
    cui__ed_state *s = cui__ed_get(ui, id);
    s->pend_goto = true;
    s->pend_line = line; s->pend_col = column;
    ui->animating = true;
}

void cui_code_editor_select(cui_ctx *ui, const char *id, int anchor, int cursor) {
    cui__ed_state *s = cui__ed_get(ui, id);
    s->pend_sel = true;
    s->pend_a = anchor; s->pend_c = cursor;
    ui->animating = true;
}

void cui_code_editor_find(cui_ctx *ui, const char *id, const char *query) {
    cui__ed_state *s = cui__ed_get(ui, id);
    if (!query) { s->mode = 0; return; }
    snprintf(s->query, sizeof s->query, "%s", query);
    s->mode = 1;
    s->bar_focus = s->pend_find = true;
    ui->animating = true;
}

/* how Enter indents: 1 braces (C, C++, JavaScript, TypeScript, Rust, Go,
 * JSON), 2 colons (Python), 0 neither */
static int cui__ed_lang_kind(const char *lang) {
    static const char *const braces[] = { "c", "cpp", "c++", "h", "js", "ts", "javascript", "typescript", "rust", "rs", "go", "json" };
    if (!lang) return 0;
    for (int i = 0; i < CUI_COUNTOF(braces); i++) if (!strcmp(lang, braces[i])) return 1;
    return !strcmp(lang, "python") || !strcmp(lang, "py") ? 2 : 0;
}

static cui_code_editor_result cui__code_editor_ex_body(cui_ctx *ui, const char *id_str, char *buf, size_t cap, const cui_code_editor_opts *o);

/* left to right in any interface: see cui__keep_ltr */
cui_code_editor_result cui_code_editor_ex(cui_ctx *ui, const char *id_str, char *buf, size_t cap, const cui_code_editor_opts *o) {
    int first = ui->node_count;
    cui_code_editor_result r = cui__code_editor_ex_body(ui, id_str, buf, cap, o);
    cui__keep_ltr(ui, first);
    return r;
}

/* One frame of the editor's view, around the editing context: ids, metrics, the box from
 * the last frame and the scroll limits. */
typedef struct {
    cui__ed *E;
    const cui_code_editor_opts *o;
    cui_code_editor_result *res;
    const char *id_str;
    cui_id id, lid, sid, fid, gid;      /* the editor, its lines, its scroll, the find and go to fields */
    int lang_kind;
    float size, lh, cw, gutter, height; /* text size, line height, column width */
    cui_rect br; bool known;            /* the lines' box, last frame (known: it has one) */
    float code_w, gx;                   /* the code's width, and where it starts (right of the gutter) */
    double view_h, content_h, max_sy;
    float max_sx;
    bool over_vbar, over_hbar;          /* the pointer is over a scrollbar's zone */
    int mods; bool shift, prim;
    bool word_mod, line_mod;            /* the platform's word and line modifiers */
    cui_interact lr;
    bool focused;
    int caret_line, caret_col;
} cui__edf;

/* 最长一行在实际排版下的宽度：富文本按比例字体量（与绘制、点击定位同一套测量），
 * 代码编辑器仍按等宽列数。按缓冲长度/字号缓存，文本没变就不重复量。 */
static float cui__ed_longest_w(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    if (st->max_line_ok && !E->changed && st->max_line_len == E->len &&
        st->max_line_size == f->size)
        return st->max_line_w;

    float best;
    if (!f->o->rich) {
        best = (float)CUI_MAX(E->maxlen, 1) * f->cw;
    } else {
        cui_ctx *ui = E->ui;
        int title = cui__ed_title_line(E);
        best = 0;
        for (int i = 0; i < E->nl; i++) {
            int ls = E->ls[i], le = cui__ed_end(E, i);
            cui__ed_mctx mctx = { E->buf, ls, le, f->size, E->tab, f->cw, false, i == title };
            const cui__ed_mctx *saved = cui__ed_m;
            cui__ed_m = &mctx;
            float w = cui__ed_w(ui, f->size, E->tab, f->cw, E->buf, ls, le);
            cui__ed_m = saved;
            if (w > best) best = w;
        }
    }
    st->max_line_w = best;
    st->max_line_len = E->len;
    st->max_line_size = f->size;
    st->max_line_ok = true;
    return best;
}

/* requests made from code since the last frame: select, go to, find */
static void cui__edf_requests(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    if (st->pend_sel) {
        e->anchor = CUI_CLAMP(st->pend_a, 0, E->len);
        e->cursor = CUI_CLAMP(st->pend_c, 0, E->len);
        ui->focus = f->lid;
        E->reveal = E->center = true;
        st->pref_col = -1;
    }
    if (st->pend_goto) {
        int line = CUI_CLAMP(st->pend_line - 1, 0, E->nl - 1);
        e->cursor = e->anchor = cui__ed_pos(E, line, (float)CUI_MAX(0, st->pend_col - 1));
        ui->focus = f->lid;
        E->reveal = E->center = true;
        st->pref_col = -1;
    }
    if (st->pend_find) cui__ed_find_go(E, CUI_MIN(e->cursor, e->anchor), 1);
    st->pend_sel = st->pend_goto = st->pend_find = false;
}

/* the find and go to line bar: Ctrl+F and Ctrl+G open it, Escape in it closes it */
static void cui__edf_bar_keys(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    bool mine = ui->focus == f->lid || ui->focus == f->fid || ui->focus == f->gid;
    if (mine && f->prim && cui_key_pressed(ui, CUI_KEY_F)) {
        int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
        if (s1 > s0 && s1 - s0 < (int)sizeof st->query && !memchr(E->buf + s0, '\n', (size_t)(s1 - s0)))
            snprintf(st->query, sizeof st->query, "%.*s", s1 - s0, E->buf + s0);
        st->mode = 1;
        st->bar_focus = true;
        ui->kpressed[CUI_KEY_F] = 0;
    }
    if (mine && f->prim && cui_key_pressed(ui, CUI_KEY_G)) {
        st->mode = 2;
        st->go[0] = 0;
        st->bar_focus = true;
        ui->kpressed[CUI_KEY_G] = 0;
    }
    if ((ui->focus == f->fid || ui->focus == f->gid) && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        st->mode = 0;
        ui->focus = f->lid;
        ui->kpressed[CUI_KEY_ESCAPE] = 0;
    }
}

/* 点在某一行的哪个字节上：富文本按实际排版量，代码按等宽量 */
static int cui__ed_hit_line(cui__edf *f, int line, float x) {
    cui__ed *E = f->E;
    int ls, le;
    if (line < 0) { ls = 0; le = 0; }
    else if (line >= E->nl) { ls = E->len; le = E->len; }
    else { ls = E->ls[line]; le = cui__ed_end(E, line); }
    /* 这一行按什么字号排版，点击就得按什么字号量：标题行要带上 title */
    cui__ed_mctx mc = { E->buf, ls, le, f->size, E->tab, f->cw, true,
                        line >= 0 && line == cui__ed_title_line(E) };
    const cui__ed_mctx *saved = cui__ed_m;
    cui__ed_m = f->o->rich ? &mc : NULL;
    int pos = cui__ed_at_x(E->ui, f->size, E->tab, f->cw, E->buf, ls, le, x);
    cui__ed_m = saved;
    return pos;
}

/* 内联图片在编辑器里的矩形（当前的滚动位置）。不是图片行，或图没加载出来，返回 false */
static bool cui__edf_image(cui__edf *f, int line, cui_rect *out, char *rel, size_t cap) {
    cui__ed *E = f->E;
    if (!f->o->rich || !f->o->image_base || line < 0 || !ed_line_image(E, line, rel, cap)) return false;
    int iw = 0, ih = 0;
    cui_texture tex = ed_image_tex(E->ui, E->st, f->o->image_base, rel, &iw, &ih);
    if (!tex || iw <= 0 || ih <= 0) return false;
    /* 与绘制同一套布局：最多占 CUI__ED_IMG_LINES-1 行高、code 宽减 8，等比缩 */
    float lh = f->lh;
    float maxh = (float)(CUI__ED_IMG_LINES - 1) * lh + lh * 0.85f;
    float maxw = CUI_MAX(60.0f, CUI_MAX(0.0f, f->br.w - f->gutter) - 8.0f);
    float dh = CUI_MIN(maxh, maxw * (float)ih / (float)iw);
    float dw = dh * (float)iw / (float)ih;
    float x = f->gx + CUI__ED_GAP - E->st->sx;
    float y = f->br.y + CUI__ED_INSET + (float)((double)ed_visual_line(E, line, NULL) * lh - E->st->sy) + 2.0f;
    *out = (cui_rect){ x, y, dw, dh };
    return true;
}

/* 一次按下：点在滚动条上抓滑块，点在小沟里选中整行，点在正文里放光标 */
static void cui__edf_press(cui__edf *f, int line, float col) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    cui_rect br = f->br;
    st->tab_free = false;
    if (f->over_vbar || f->over_hbar) {
        float at, len;
        if (f->over_vbar) {
            cui__ed_thumb(br.h - 6, br.h, f->max_sy, st->sy, &at, &len);
            float ty = br.y + 3 + at;
            st->bar_grab = ui->my >= ty && ui->my <= ty + len ? ui->my - ty : len * 0.5f;
            st->bar_drag = 1;
        } else {
            float track = br.w - f->gutter - 6 - (f->max_sy > 0 ? CUI__ED_BAR : 0);
            cui__ed_thumb(track, br.w - f->gutter, f->max_sx, st->sx, &at, &len);
            float tx = f->gx + 3 + at;
            st->bar_grab = ui->mx >= tx && ui->mx <= tx + len ? ui->mx - tx : len * 0.5f;
            st->bar_drag = 2;
        }
        return;
    }
    int pos;
    if (line < 0) pos = 0;
    else if (line >= E->nl) pos = E->len;
    else {
        float x = ui->mx < f->gx ? 0 : col;
        pos = cui__ed_hit_line(f, line, x);
    }
    int clicks = ui->click_count;
    st->drag = ui->mx < f->gx ? 3 : clicks >= 3 ? 3 : clicks == 2 ? 2 : 1;
    if (st->drag == 1) {
        e->cursor = pos;
        if (!f->shift) e->anchor = pos;
        st->drag_a = st->drag_b = e->anchor;
    } else {
        int a, b;
        if (st->drag == 2) cui__ed_word_at(E, pos, &a, &b); else cui__ed_line_at(E, pos, &a, &b);
        st->drag_a = a; st->drag_b = b;
        e->anchor = a; e->cursor = b;
    }
    st->pref_col = -1;
    ui->caret_time = ui->time;
}

/* dragging a scrollbar's thumb */
static void cui__edf_bar_drag(cui__edf *f) {
    cui__ed_state *st = f->E->st;
    cui_ctx *ui = f->E->ui;
    cui_rect br = f->br;
    float at, len;
    if (st->bar_drag == 1) {
        cui__ed_thumb(br.h - 6, br.h, f->max_sy, st->sy, &at, &len);
        float t = (ui->my - br.y - 3 - st->bar_grab) / CUI_MAX(1.0f, br.h - 6 - len);
        st->sy = (double)cui__clampf(t, 0, 1) * f->max_sy;
    } else {
        float track = br.w - f->gutter - 6 - (f->max_sy > 0 ? CUI__ED_BAR : 0);
        cui__ed_thumb(track, br.w - f->gutter, f->max_sx, st->sx, &at, &len);
        float t = (ui->mx - f->gx - 3 - st->bar_grab) / CUI_MAX(1.0f, track - len);
        st->sx = cui__clampf(t, 0, 1) * f->max_sx;
    }
    st->last_activity = ui->time;
}

/* dragging a selection, by characters, words or lines; past an edge the view scrolls,
 * faster further out */
static void cui__edf_drag_select(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    cui_rect br = f->br;
    float gx = f->gx, lh = f->lh, cw = f->cw;
    float top = br.y, bottom = br.y + br.h;
    if (ui->my < top || ui->my > bottom) {
        float dist = ui->my < top ? top - ui->my : ui->my - bottom;
        double step = (double)ui->dt * (double)lh * (8.0 + 10.0 * dist / lh);
        st->sy = CUI_MAX(0.0, CUI_MIN(f->max_sy, st->sy + (ui->my < top ? -step : step)));
        ui->animating = true;
    }
    if (st->drag != 3 && (ui->mx < gx || ui->mx > br.x + br.w)) {
        float dist = ui->mx < gx ? gx - ui->mx : ui->mx - (br.x + br.w);
        float step = ui->dt * cw * (12.0f + 1.0f * dist);
        st->sx = cui__clampf(st->sx + (ui->mx < gx ? -step : step), 0, f->max_sx);
        ui->animating = true;
    }
    float y0 = br.y + CUI__ED_INSET - (float)st->sy;
    float x0 = gx + CUI__ED_GAP - st->sx;
    int line = ed_text_line_at(E, ((double)ui->my - y0) / lh, NULL);
    int pos;
    if (line < 0) pos = 0;
    else if (line >= E->nl) pos = E->len;
    else if (st->drag == 3) pos = E->ls[line];
    else pos = cui__ed_hit_line(f, line, ui->mx - x0);
    if (line < 0) pos = 0;
    if (line >= E->nl) pos = E->len;
    int prev = e->cursor;
    if (st->drag == 1) e->cursor = pos;
    else {
        int a, b;
        if (st->drag == 2) cui__ed_word_at(E, pos, &a, &b); else cui__ed_line_at(E, pos, &a, &b);
        if (a < st->drag_a) { e->anchor = st->drag_b; e->cursor = a; }
        else { e->anchor = st->drag_a; e->cursor = CUI_MAX(b, st->drag_b); }
    }
    if (e->cursor != prev) { ui->caret_time = ui->time; E->reveal = true; }
}

/* the pointer: press, drags, the wheel */
static void cui__edf_pointer(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_ctx *ui = E->ui;
    cui_rect br = f->br;
    f->lr = cui__interact(ui, f->lid, CUI_IF_FOCUSABLE | CUI_IF_DRAG | CUI_IF_TEXT);
    f->gx = br.x + f->gutter;
    float x0 = f->gx + CUI__ED_GAP - st->sx, y0 = br.y + CUI__ED_INSET - (float)st->sy;
    f->over_vbar = f->known && f->max_sy > 0 && ui->mx >= br.x + br.w - CUI__ED_BAR;
    f->max_sx = CUI_MAX(0.0f, cui__ed_longest_w(f) + CUI__ED_GAP + 24 - f->code_w);
    f->over_hbar = f->known && f->max_sx > 0 && ui->my >= br.y + br.h - CUI__ED_BAR && ui->mx >= f->gx && !f->over_vbar;
    if (f->lr.hovered) cui__set_cursor(ui, (f->over_vbar || f->over_hbar || ui->mx < f->gx) ? CUI_CURSOR_ARROW : CUI_CURSOR_TEXT);
    if (f->known) {
        int line = ed_text_line_at(E, ((double)ui->my - y0) / f->lh, NULL);
        float px = ui->mx - x0;
        /* 内联图片：悬停显示手形；按下不移动光标，在同一张图上松开才把相对路径交给应用放大看 */
        cui_rect ir;
        bool on_img = f->lr.hovered &&
                      cui__edf_image(f, line, &ir, st->click_rel, sizeof st->click_rel) &&
                      cui__rect_contains(ir, ui->mx, ui->my);
        if (on_img) cui__set_cursor(ui, CUI_CURSOR_HAND);
        if (f->lr.hovered && ui->mpressed[0]) {
            st->img_press = on_img;
            if (!on_img) cui__edf_press(f, line, px);
        }
        if (st->img_press && (ui->mreleased[0] || !ui->mdown[0])) {
            if (ui->mreleased[0] && on_img) f->res->clicked_image = st->click_rel;
            st->img_press = false;
        }
        if (st->bar_drag && f->lr.active && ui->mdown[0]) cui__edf_bar_drag(f);
        if (st->drag && f->lr.active && ui->mdown[0] && !ui->mpressed[0]) cui__edf_drag_select(f);
    }
    if (!ui->mdown[0]) st->drag = st->bar_drag = 0;
    if (ui->scroll_target == f->sid && (ui->scroll_dy != 0 || ui->scroll_dx != 0)) {
        float dy = ui->scroll_dy, dx = ui->scroll_dx;
        if (f->shift && dx == 0) { dx = dy; dy = 0; }
        st->sy -= (double)dy * f->lh * 3;
        st->sx -= dx * 44;
        st->last_activity = ui->time;
        ui->scroll_dy = ui->scroll_dx = 0;   /* consumed */
    }
}

/* caret motion: arrows (by character, word or line end), up and down keeping the column,
 * pages, Home, End, select all. Reports the vertical motion. */
static void cui__edf_move_keys(cui__edf *f, int *vmove_out, int *vpage_out) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    const char *buf = E->buf;
    bool shift = f->shift, word_mod = f->word_mod, line_mod = f->line_mod;
    bool whole = (f->mods & (CUI_MOD_CTRL | CUI_MOD_SUPER)) != 0;
    int view_lines = CUI_MAX(1, (int)(f->view_h / f->lh) - 1);
    for (int rep = ui->kpressed[CUI_KEY_LEFT]; rep > 0; rep--) {
        int s0 = CUI_MIN(e->cursor, e->anchor);
        if (!shift && e->cursor != e->anchor && !word_mod && !line_mod) { cui__ed_move(E, s0, false); continue; }
        int line = cui__ed_line_of(E, e->cursor);
        cui__ed_move(E, line_mod ? cui__ed_first_text(E, line) : word_mod ? cui__edit_word_left(buf, e->cursor) : cui__utf8_prev(buf, e->cursor), shift);
    }
    for (int rep = ui->kpressed[CUI_KEY_RIGHT]; rep > 0; rep--) {
        int s1 = CUI_MAX(e->cursor, e->anchor);
        if (!shift && e->cursor != e->anchor && !word_mod && !line_mod) { cui__ed_move(E, s1, false); continue; }
        int line = cui__ed_line_of(E, e->cursor);
        cui__ed_move(E, line_mod ? cui__ed_end(E, line) : word_mod ? cui__edit_word_right(buf, E->len, e->cursor) : cui__utf8_next(buf, E->len, e->cursor), shift);
    }
    int vmove = (int)ui->kpressed[CUI_KEY_DOWN] - (int)ui->kpressed[CUI_KEY_UP];
    int vpage = (int)ui->kpressed[CUI_KEY_PAGE_DOWN] - (int)ui->kpressed[CUI_KEY_PAGE_UP];
    if (line_mod && vmove) cui__ed_move(E, vmove < 0 ? 0 : E->len, shift);
    else if (vmove || vpage) {
        int line = cui__ed_line_of(E, e->cursor);
        if (st->pref_col < 0) st->pref_col = cui__ed_caret_col(E, e->cursor);
        int target = line + vmove + vpage * view_lines;
        int keep = st->pref_col;
        if (vpage) st->sy += (double)(CUI_CLAMP(target, 0, E->nl - 1) - line) * f->lh;
        if (target < 0) cui__ed_move(E, 0, shift);
        else if (target >= E->nl) cui__ed_move(E, E->len, shift);
        else cui__ed_move(E, cui__ed_pos(E, target, (float)keep), shift);
        st->pref_col = keep;
    }
    if (cui_key_pressed(ui, CUI_KEY_HOME)) {
        int line = cui__ed_line_of(E, e->cursor), ft = cui__ed_first_text(E, line);
        cui__ed_move(E, whole ? 0 : e->cursor == ft ? E->ls[line] : ft, shift);
    }
    if (cui_key_pressed(ui, CUI_KEY_END)) cui__ed_move(E, whole ? E->len : cui__ed_end(E, cui__ed_line_of(E, e->cursor)), shift);
    if (f->prim && cui_key_pressed(ui, CUI_KEY_A)) { e->anchor = 0; e->cursor = E->len; }
    *vmove_out = vmove; *vpage_out = vpage;
}

/* Backspace: the selection, or back a character, a word, to the line start, or in the
 * indentation to the previous tab stop */
static void cui__edf_backspace(cui__edf *f) {
    cui__ed *E = f->E;
    cui_edit_state *e = &E->st->ed;
    const char *buf = E->buf;
    for (int rep = E->ui->kpressed[CUI_KEY_BACKSPACE]; rep > 0; rep--) {
        int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
        if (s1 > s0) { cui__ed_replace(E, s0, s1, "", 0, 3); continue; }
        if (s0 == 0) continue;
        int line = cui__ed_line_of(E, s0), ls = E->ls[line], to = cui__utf8_prev(buf, s0);
        if (f->word_mod) to = cui__edit_word_left(buf, s0);
        else if (f->line_mod) to = ls;
        else if (s0 > ls && cui__ed_first_text(E, line) >= s0 && buf[s0 - 1] == ' ') {
            int col = cui__ed_col(buf, ls, s0, E->tab), stop = (col - 1) / E->tab * E->tab;
            to = s0;
            while (to > ls && buf[to - 1] == ' ' && cui__ed_col(buf, ls, to - 1, E->tab) >= stop) to--;
        }
        cui__ed_replace(E, to, s0, "", 0, 2);
    }
}

/* editing keys (not read only): paste, undo and redo, Backspace, Delete, Enter, Tab, typing */
static void cui__edf_edit_keys(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    char *buf = E->buf;
    bool shift = f->shift, prim = f->prim;
    int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
    if (prim && cui_key_pressed(ui, CUI_KEY_V) && ui->platform.get_clipboard) {
        const char *clip = ui->platform.get_clipboard(ui->platform.user);
        if (clip && *clip) {
            cui__ed_replace(E, s0, s1, clip, (int)strlen(clip), 3);
            e->last_edit = 0;   /* typing after a paste is its own step */
        }
    }
    bool undo = prim && !shift && cui_key_pressed(ui, CUI_KEY_Z);
    bool redo = prim && ((shift && cui_key_pressed(ui, CUI_KEY_Z)) || cui_key_pressed(ui, CUI_KEY_Y));
    if ((undo || redo) && cui__edit_undo_step(ui, e, buf, E->cap, !undo)) {
        E->len = (int)strlen(buf);
        cui__ed_index(E);
        E->changed = E->reveal = true;
        st->pref_col = -1;
    }
    cui__edf_backspace(f);
    for (int rep = ui->kpressed[CUI_KEY_DELETE]; rep > 0; rep--) {
        s0 = CUI_MIN(e->cursor, e->anchor); s1 = CUI_MAX(e->cursor, e->anchor);
        if (s1 > s0) { cui__ed_replace(E, s0, s1, "", 0, 3); continue; }
        if (s0 >= E->len) continue;
        int to = f->word_mod ? cui__edit_word_right(buf, E->len, s0) : cui__utf8_next(buf, E->len, s0);
        cui__ed_replace(E, s0, to, "", 0, 2);
        e->cursor = e->anchor = e->last_cursor = s0;
    }
    for (int rep = ui->kpressed[CUI_KEY_ENTER]; rep > 0 && !prim; rep--) cui__ed_newline(E, f->lang_kind, f->o->rich);
    if (cui_key_pressed(ui, CUI_KEY_TAB) && !(f->mods & CUI_MOD_CTRL)) {
        s0 = CUI_MIN(e->cursor, e->anchor); s1 = CUI_MAX(e->cursor, e->anchor);
        bool list_line = false;
        if (f->o->rich && s1 == s0) {
            /* 列表行按 Tab 是「整行缩进一级」（多级列表），不是在光标处补空格 */
            int ln = cui__ed_line_of(E, s0);
            char mk[16];
            int old_len = 0;
            list_line = cui__ed_md_marker(E->buf, E->ls[ln], cui__ed_end(E, ln), mk, (int)sizeof mk,
                                          &old_len) > 0;
        }
        if (shift || s1 > s0 || list_line) cui__ed_indent(E, shift);
        else {
            int col = cui__ed_caret_col(E, s0), n = E->use_tabs ? 1 : E->tab - col % E->tab;
            char sp[17];
            memset(sp, E->use_tabs ? '\t' : ' ', sizeof sp);
            cui__ed_replace(E, s0, s0, sp, n, 3);
        }
    }
    if (ui->text_in_len > 0 && !(prim && !(f->mods & CUI_MOD_ALT))) cui__ed_type(E, ui->text_in, ui->text_in_len, f->lang_kind);
}

/* the keyboard while the lines have focus */
static void cui__edf_keys(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    ui->edit = e;   /* cui_wants_keyboard, caret blink wakeups */
#if defined(__APPLE__)
    f->word_mod = (f->mods & CUI_MOD_ALT) != 0; f->line_mod = (f->mods & CUI_MOD_SUPER) != 0;
#else
    f->word_mod = (f->mods & CUI_MOD_CTRL) != 0; f->line_mod = false;
#endif
    int before_c = e->cursor, before_a = e->anchor;
    for (int k = CUI_KEY_NONE + 1; k < CUI_KEY_COUNT; k++)
        if (ui->kpressed[k] && k != CUI_KEY_TAB && k != CUI_KEY_ESCAPE) st->tab_free = false;
    if (ui->text_in_len > 0) st->tab_free = false;
    int vmove, vpage;
    cui__edf_move_keys(f, &vmove, &vpage);
    /* clipboard: without a selection, copy and cut take the whole line */
    int s0 = CUI_MIN(e->cursor, e->anchor), s1 = CUI_MAX(e->cursor, e->anchor);
    if (f->prim && (cui_key_pressed(ui, CUI_KEY_C) || cui_key_pressed(ui, CUI_KEY_X))) {
        int a = s0, b = s1;
        if (a == b) cui__ed_line_at(E, a, &a, &b);
        if (b > a && ui->platform.set_clipboard) ui->platform.set_clipboard(ui->platform.user, cui__frame_strdup(ui, E->buf + a, b - a));
        if (cui_key_pressed(ui, CUI_KEY_X) && b > a) cui__ed_replace(E, a, b, "", 0, 3);
    }
    if (!E->ro) cui__edf_edit_keys(f);
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        if (st->mode) st->mode = 0;
        else if (e->cursor != e->anchor) e->anchor = e->cursor;
        else st->tab_free = true;   /* the next Tab leaves the editor */
    }
    if (e->cursor != before_c || e->anchor != before_a || E->changed) {
        ui->caret_time = ui->time;
        if (vmove == 0 && vpage == 0) st->pref_col = -1;
    }
    if (!E->ro && !st->tab_free) ui->tab_owner = f->lid;
}

/* the find bar's field, the match count and the previous and next buttons */
static void cui__edf_build_find(cui__edf *f, cui_input_opts *io, cui_button_opts *bo, bool narrow) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    bool shift = f->shift;
    if (st->bar_focus) { ui->focus = f->fid; ui->tf_select_all = f->fid; st->bar_focus = false; }
    io->placeholder = "Find";
    io->icon = narrow ? NULL : CUI_ICON_SEARCH;
    int fl = cui_input_ex(ui, "find", st->query, sizeof st->query, io);
    int qn = (int)strlen(st->query);
    int s0 = CUI_MIN(e->cursor, e->anchor);
    if (fl & CUI_CHANGED) cui__ed_find_go(E, s0, 1);   /* as you type, from where the selection starts */
    if (fl & CUI_SUBMITTED) cui__ed_find_go(E, shift ? s0 : s0 + (e->cursor != e->anchor ? 1 : 0), shift ? -1 : 1);
    /* the count, and which match the selection is */
    int total = 0, index = 0;
    s0 = CUI_MIN(e->cursor, e->anchor);
    int s1 = CUI_MAX(e->cursor, e->anchor);
    bool on_match = qn > 0 && s1 - s0 == qn && cui__ed_hit(E->buf, E->len, s0, st->query, qn);
    for (int i = 0; qn > 0 && i + qn <= E->len; i++)
        if (cui__ed_hit(E->buf, E->len, i, st->query, qn)) { total++; if (i < s0 || (on_match && i == s0)) index++; }
    f->res->find_matches = total;
    f->res->find_index = on_match ? index : 0;
    const char *label = qn == 0 ? "" : narrow ? (on_match ? cui__frame_printf(ui, "%d/%d", index, total) : cui__frame_printf(ui, "%d", total))
                      : total == 0 ? "No results" : on_match ? cui__frame_printf(ui, "%d of %d", index, total)
                      : cui__frame_printf(ui, "%d match%s", total, total == 1 ? "" : "es");
    if (*label) {
        int t = cui__text_node(ui, label, -1, CUI_FONT_BODY, cui__fs(ui, ui->theme.text_sm), total ? CUI_C(ui, TEXT_SECONDARY) : CUI_C(ui, TEXT_MUTED), false);
        ui->nodes[t].flags |= CUI_NF_TABULAR;
        ui->nodes[t].line_height = 1.3f;
        ui->nodes[t].pad[1] = ui->nodes[t].pad[3] = 4;
    }
    bo->disabled = total == 0;
    bo->tooltip = "Previous match"; bo->shortcut = "Shift Enter";
    if (cui_icon_button_ex(ui, CUI_ICON_CHEVRON_UP, bo)) cui__ed_find_go(E, s0, -1);
    ui->nodes[ui->last_node].w = CUI_PX(26); ui->nodes[ui->last_node].h = CUI_PX(26);
    bo->tooltip = "Next match"; bo->shortcut = "Enter";
    if (cui_icon_button_ex(ui, CUI_ICON_CHEVRON_DOWN, bo)) cui__ed_find_go(E, s0 + (s1 > s0 ? 1 : 0), 1);
    ui->nodes[ui->last_node].w = CUI_PX(26); ui->nodes[ui->last_node].h = CUI_PX(26);
    bo->disabled = false;
}

/* the go to line field: "line" or "line:column" */
static void cui__edf_build_goto(cui__edf *f, cui_input_opts *io, bool narrow) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    if (st->bar_focus) { ui->focus = f->gid; ui->tf_select_all = f->gid; st->bar_focus = false; }
    io->placeholder = narrow ? "Go to line" : cui__frame_printf(ui, "Go to line, 1 to %d", E->nl);
    io->icon = narrow ? NULL : CUI_ICON_ARROW_DOWN;
    int fl = cui_input_ex(ui, "goto", st->go, sizeof st->go, io);
    if (!(fl & CUI_SUBMITTED)) return;
    char *end = NULL;
    long line = strtol(st->go, &end, 10), col = 1;
    if (end && *end == ':') col = strtol(end + 1, NULL, 10);
    if (end != st->go) {
        line = CUI_CLAMP(line, 1, E->nl);
        e->cursor = e->anchor = cui__ed_pos(E, (int)line - 1, (float)CUI_MAX(0, col - 1));
        E->reveal = E->center = true;
        st->pref_col = -1;
        st->mode = 0;
        ui->focus = f->lid;
    }
}

/* the bar above the lines: find or go to line, and a close button */
static void cui__edf_build_bar(cui__edf *f) {
    cui__ed_state *st = f->E->st;
    cui_ctx *ui = f->E->ui;
    bool narrow = f->known && f->br.w < 360;   /* a phone: a shorter count, no search icon */
    int bar = cui__node_new(ui, 0);
    cui_node *bn = &ui->nodes[bar];
    bn->dir = CUI_ROW; bn->align = CUI_ALIGN_CENTER; bn->gap = 4;
    bn->w = CUI_FILL;
    bn->pad[0] = bn->pad[2] = 6; bn->pad[1] = 6; bn->pad[3] = 6;
    bn->bg = CUI_C(ui, SURFACE);
    cui__open(ui, bar);
    cui_push_id(ui, f->id_str);
    cui_input_opts io;
    memset(&io, 0, sizeof io);
    io.size = CUI_SIZE_SM;
    io.width = CUI_FILL;
    cui_button_opts bo;
    memset(&bo, 0, sizeof bo);
    bo.size = CUI_SIZE_SM;
    bo.variant = CUI_BUTTON_GHOST;
    if (st->mode == 1) cui__edf_build_find(f, &io, &bo, narrow);
    else cui__edf_build_goto(f, &io, narrow);
    bo.tooltip = "Close"; bo.shortcut = "Esc";
    if (cui_icon_button_ex(ui, CUI_ICON_X, &bo)) { st->mode = 0; ui->focus = f->lid; }
    ui->nodes[ui->last_node].w = CUI_PX(26); ui->nodes[ui->last_node].h = CUI_PX(26);
    cui_pop_id(ui);
    cui__close(ui);
    int hl = cui__leaf(ui, 0, CUI_FILL, CUI_PX(1));
    ui->nodes[hl].bg = CUI_C(ui, BORDER);
}

/* follow the caret, then keep the scroll in range */
static void cui__edf_follow_caret(cui__edf *f) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    float cw = f->cw, lh = f->lh, code_w = f->code_w;
    double view_h = f->view_h;
    if (E->changed) {
        f->content_h = (double)ed_visual_line(E, E->nl, NULL) * lh;
        f->max_sy = CUI_MAX(0.0, f->content_h - view_h);
        f->max_sx = CUI_MAX(0.0f, cui__ed_longest_w(f) + CUI__ED_GAP + 24 - code_w);
    }
    f->caret_line = cui__ed_line_of(E, e->cursor);
    f->caret_col = cui__ed_col(E->buf, E->ls[f->caret_line], e->cursor, E->tab);
    /* 光标在行内的实际横坐标：富文本按比例字体量，不能拿等宽列数当像素 */
    float cx;
    if (f->o->rich) {
        int ls = E->ls[f->caret_line], le = cui__ed_end(E, f->caret_line);
        cui__ed_mctx mctx = { E->buf, ls, le, f->size, E->tab, cw, true,
                              f->caret_line == cui__ed_title_line(E) };
        const cui__ed_mctx *saved = cui__ed_m;
        cui__ed_m = &mctx;
        cx = cui__ed_w(ui, f->size, E->tab, cw, E->buf, ls, CUI_CLAMP(e->cursor, ls, le));
        cui__ed_m = saved;
    } else {
        cx = (float)f->caret_col * cw;
    }
    /* 比最长行还宽的字符（tab）也要能滚动到 */
    f->max_sx = CUI_MAX(f->max_sx, cx + CUI__ED_GAP + 24 - code_w);
    if (E->reveal) {
        double cy = (double)ed_visual_line(E, f->caret_line, NULL) * lh;
        bool out = cy < st->sy || cy + lh > st->sy + view_h;
        if (E->center && out) {   /* whole lines: none cut at the top */
            double k = floor((cy - view_h * 0.5) / lh + 0.5);
            st->sy = k > 0 ? k * lh + CUI__ED_INSET : 0;
        }
        else if (cy < st->sy) st->sy = cy;
        else if (cy + lh > st->sy + view_h) st->sy = cy + lh - view_h;
        float margin = CUI_MIN(cw * 4, code_w * 0.25f);
        if (cx < st->sx + margin) st->sx = cx - margin;
        if (cx > st->sx + code_w - margin) st->sx = cx - code_w + margin;
        if (E->center && (cx < st->sx || cx > st->sx + code_w)) st->sx = cx - code_w * 0.5f;
    }
    st->sy = CUI_MAX(0.0, CUI_MIN(f->max_sy, st->sy));
    st->sx = cui__clampf(st->sx, 0, f->max_sx);
}

/* the editor's lines: one node whose paint draws the lines in view, copied into frame memory */
static void cui__edf_build_lines(cui__edf *f, const cui__lang *L, bool json, bool dark) {
    cui__ed *E = f->E;
    cui__ed_state *st = E->st;
    cui_edit_state *e = &st->ed;
    cui_ctx *ui = E->ui;
    float lh = f->lh, cw = f->cw;
    bool focused = f->focused;
    int body = cui__node_new(ui, f->lid);
    cui_node *bdn = &ui->nodes[body];
    bdn->w = CUI_FILL; bdn->h = CUI_FILL;
    cui__mark_interactive(ui, body, CUI_IF_FOCUSABLE | CUI_IF_DRAG);
    cui__ed_paint *p = cui__frame_alloc(ui, sizeof *p);
    memset(p, 0, sizeof *p);
    p->sid = f->sid;
    int first = ed_text_line_at(E, CUI_MAX(0.0, (st->sy - CUI__ED_INSET) / lh), NULL);
    int last = CUI_MIN(E->nl, ed_text_line_at(E, (st->sy + f->view_h + 2 * CUI__ED_INSET) / lh, NULL) + 1);
    if (first > last) first = last;
    p->first = first; p->count = last - first; p->nl = E->nl;
    p->first_vis = ed_visual_line(E, first, NULL);
    p->caret_vis = ed_visual_line(E, CUI_CLAMP(f->caret_line, 0, E->nl - 1), NULL);
    p->title_line = cui__ed_title_line(E);
    int a = E->ls[first], b = last > first ? cui__ed_end(E, last - 1) : a;
    p->base = a;
    p->text = cui__frame_strdup(ui, E->buf + a, b - a);   /* the caller may change the buffer before painting */
    int *ls = cui__frame_alloc(ui, sizeof(int) * (size_t)(p->count + 1));
    memcpy(ls, E->ls + first, sizeof(int) * (size_t)(p->count + 1));
    p->ls = ls;
    p->lang = *L; p->json = json;
    p->in_block = cui__ed_block_state(E, L, first);
    p->tab = E->tab;
    p->cursor = e->cursor; p->anchor = e->anchor;
    p->caret_line = f->caret_line; p->caret_col = f->caret_col;
    p->focused = focused;
    p->show_line = focused || ui->focus == f->fid || ui->focus == f->gid;
    p->ro = E->ro;
    p->empty = E->len == 0;
    p->placeholder = f->o->placeholder;
    p->size = f->size; p->lh = lh; p->cw = cw; p->gutter = f->gutter;
    p->st = E->st;
    p->image_base = f->o->rich ? f->o->image_base : NULL;
    p->view_h = f->known ? f->br.h : 0;
    p->sy = st->sy; p->max_sy = f->max_sy;
    p->sx = st->sx; p->max_sx = f->max_sx;
    p->vc0 = (int)floorf(st->sx / cw) - 1;
    p->vc1 = (int)ceilf((st->sx + f->code_w + CUI__ED_GAP) / cw) + 1;
    p->caret_phase = ui->time - ui->caret_time;
    p->br_line[0] = p->br_line[1] = -1;
    if (e->cursor == e->anchor && p->show_line) {
        int ba, bb;
        cui__ed_brackets(E, e->cursor, &ba, &bb);
        if (ba >= 0) {
            f->res->bracket = ba; f->res->bracket_match = bb;
            int pos[2] = { ba, bb };
            for (int m = 0; m < 2; m++) {
                p->br_line[m] = cui__ed_line_of(E, pos[m]);
                p->br_pos[m] = pos[m];
            }
        }
    }
    if (st->mode == 1 && st->query[0]) { p->query = cui__frame_strdup(ui, st->query, -1); p->qn = (int)strlen(p->query); }
    if (f->o->marks && f->o->mark_count > 0) {   /* the marks that reach the lines in view, copied: the caller owns them */
        const cui_text_mark *mk = f->o->marks;
        int n = f->o->mark_count, lo = 0, hi = n;
        while (lo < hi) { int m = lo + (hi - lo) / 2; if (mk[m].start < a - 4096) lo = m + 1; else hi = m; }   /* starts are sorted; marks are short */
        int k0 = lo, k1 = lo;
        while (k1 < n && mk[k1].start <= b) k1++;
        int c = 0;
        cui_text_mark *keep = cui__frame_alloc(ui, sizeof *keep * (size_t)CUI_MAX(1, k1 - k0));
        for (int k = k0; k < k1; k++) if (mk[k].end >= a) keep[c++] = mk[k];
        p->marks = keep; p->nmarks = c;
        for (int k = 0; k < 7; k++) {
            cui_color base = k == 0 ? (ui->accent == CUI_ACCENT_NEUTRAL ? cui_oklch(0.6f, 0.13f, 250, 1) : CUI_C(ui, ACCENT)) : ui->theme.colors[CUI_TOKEN_SERIES_1 + (k - 1)];
            p->mark_colors[k] = cui_alpha(base, dark ? 0.34f : 0.26f);
        }
    }
    if (f->o->danger_lines && f->o->danger_line_count > 0) {   /* 超时任务行：拷一份行号，绘制阶段还能用 */
        int c = f->o->danger_line_count;
        int *keep = cui__frame_alloc(ui, sizeof *keep * (size_t)c);
        memcpy(keep, f->o->danger_lines, sizeof *keep * (size_t)c);
        p->danger_lines = keep;
        p->danger_count = c;
    }
    cui__syntax_colors(ui, p->colors);
    cui_color fg = CUI_C(ui, FOREGROUND);
    cui_color acc = ui->accent == CUI_ACCENT_NEUTRAL ? cui_oklch(0.6f, 0.13f, 250, 1) : CUI_C(ui, ACCENT);
    p->num = cui_alpha(CUI_C(ui, TEXT_MUTED), 0.7f);
    p->num_on = CUI_C(ui, TEXT_SECONDARY);
    p->band = cui_alpha(fg, dark ? 0.05f : 0.04f);
    p->sel = cui_alpha(acc, ui->accent == CUI_ACCENT_NEUTRAL ? 0.28f : 0.26f);
    if (!focused && !p->show_line) p->sel = cui_alpha(fg, dark ? 0.12f : 0.08f);   /* resting: a quiet selection */
    p->match = cui_alpha(acc, 0.12f);
    p->match_edge = cui_alpha(acc, dark ? 0.55f : 0.45f);
    p->brk = cui_alpha(fg, dark ? 0.10f : 0.06f);
    p->brk_edge = cui_alpha(CUI_C(ui, TEXT_MUTED), 0.55f);
    p->caret = ui->accent == CUI_ACCENT_NEUTRAL ? fg : CUI_C(ui, ACCENT);
    p->muted = CUI_C(ui, TEXT_MUTED);
    p->line = CUI_C(ui, BORDER);
    p->bar = ui->accent == CUI_ACCENT_NEUTRAL ? fg : CUI_C(ui, ACCENT);
    p->rich = f->o->rich;
    p->md_fg = fg;
    p->md_dim = cui_alpha(fg, 0.35f);
    p->md_code = cui_alpha(fg, 0.07f);
    p->md_danger = CUI_C(ui, DANGER);
    /* the scrollbars show while scrolling, while hovered or held */
    bool recent = st->last_activity > 0 && ui->time - st->last_activity < 0.9;
    bool vb = f->over_vbar && (f->lr.hovered || st->bar_drag == 1), hb = f->over_hbar && (f->lr.hovered || st->bar_drag == 2);
    bool show_bar = recent || vb || hb || st->bar_drag || (f->lr.hovered && (f->max_sy > 0 || f->max_sx > 0));
    if (recent) cui__wakeup_after(ui, (float)(0.9 - (ui->time - st->last_activity)) + 0.01f);
    cui__tween(ui, &st->bar_t, show_bar ? 1.0f : 0.0f, show_bar ? 0.12f : 0.3f);
    p->bar_t = st->bar_t;
    p->bar_big = (vb || st->bar_drag == 1) ? 1 : (hb || st->bar_drag == 2) ? 2 : 0;
    bdn->paint = cui__paint_editor;
    bdn->paint_data = p;
}

static cui_code_editor_result cui__code_editor_ex_body(cui_ctx *ui, const char *id_str, char *buf, size_t cap, const cui_code_editor_opts *o) {
    cui_code_editor_opts d;
    memset(&d, 0, sizeof d);
    if (!o) o = &d;
    cui_code_editor_result res;
    memset(&res, 0, sizeof res);
    res.bracket = res.bracket_match = -1;
    static char empty[1];
    if (!buf || cap == 0) { buf = empty; cap = 1; empty[0] = 0; }
    if (!memchr(buf, 0, cap)) buf[cap - 1] = 0;   /* never read past the capacity */

    cui__edf f;
    memset(&f, 0, sizeof f);
    f.o = o; f.res = &res; f.id_str = id_str;
    f.id = cui_make_id(ui, id_str);
    f.lid = f.id ^ 0xED1B0D1u; f.sid = f.id ^ 0xED15C011u;
    cui__ed_state *st = cui_state(ui, f.id ^ CUI__ED_SALT, sizeof *st);
    cui__edit_attach(ui, f.id ^ CUI__ED_SALT, &st->ed);
    if (!st->init) {
        st->init = true;
        st->pref_col = -1;
        if (o->autofocus) ui->focus = f.lid;
    }
    cui_push_id(ui, id_str);
    f.fid = cui_make_id(ui, "find");
    f.gid = cui_make_id(ui, "goto");
    cui_pop_id(ui);

    cui__ed E;
    memset(&E, 0, sizeof E);
    E.ui = ui; E.st = st; E.buf = buf; E.cap = cap;
    E.len = (int)strlen(buf);
    E.tab = o->tab_size > 0 ? CUI_MIN(o->tab_size, 16) : 4;
    E.use_tabs = o->use_tabs;
    E.ro = o->read_only;
    cui__ed_index(&E);
    f.E = &E;
    cui_edit_state *e = &st->ed;
    e->cursor = CUI_CLAMP(e->cursor, 0, E.len);
    e->anchor = CUI_CLAMP(e->anchor, 0, E.len);
    st->drag_a = CUI_CLAMP(st->drag_a, 0, E.len);   /* the text may change during a drag */
    st->drag_b = CUI_CLAMP(st->drag_b, 0, E.len);
    f.lang_kind = cui__ed_lang_kind(o->lang);
    bool json = o->lang && !strcmp(o->lang, "json");
    cui__lang L = cui__lang_for(json ? NULL : o->lang);

    f.size = cui__fs(ui, o->size > 0 ? o->size : 13);
    f.lh = roundf(f.size * (o->rich ? 1.9f : 1.6f));   /* 富文本：标题要占更多行高 */
    f.cw = cui__text_width(ui, CUI_FONT_MONO, f.size, "0000000000000000", 16, true) / 16.0f;
    int digits = 2;
    for (int v = E.nl / 100; v > 0; v /= 10) digits++;
    f.gutter = o->no_line_numbers ? CUI__ED_GAP : 12 + (float)digits * f.cw + 14;
    f.height = o->height > 0 ? o->height : 320;

    cui__edf_requests(&f);

    f.br = cui__prev_rect(ui, f.lid);
    f.known = cui__has_prev_rect(ui, f.lid) && f.br.w > 0;
    if (!f.known) { ui->animating = true; f.br.w = 480; f.br.h = f.height - 2 - (st->mode ? 41 : 0); }
    f.code_w = CUI_MAX(1.0f, f.br.w - f.gutter - CUI__ED_GAP);
    f.view_h = CUI_MAX((double)f.lh, (double)f.br.h - 2 * CUI__ED_INSET);
    f.content_h = (double)ed_visual_line(&E, E.nl, NULL) * f.lh;
    f.max_sy = CUI_MAX(0.0, f.content_h - f.view_h);

    /* input */
    f.mods = ui->mods;
    f.shift = (f.mods & CUI_MOD_SHIFT) != 0; f.prim = (f.mods & CUI_MOD_PRIMARY) != 0;
    cui__edf_bar_keys(&f);
    cui__edf_pointer(&f);
    f.focused = ui->focus == f.lid;
    if (!f.focused) st->tab_free = false;
    if (f.focused) cui__edf_keys(&f);

    /* build */
    bool dark = ui->mode == CUI_THEME_DARK;
    int outer = cui__node_new(ui, f.id);
    cui_node *on = &ui->nodes[outer];
    on->w = o->width.kind ? o->width : CUI_FILL;
    on->h = o->height < 0 ? CUI_FILL : CUI_PX(f.height);
    on->min_h = 80;
    on->radius = CUI_CORNERS(ui->theme.radius_control);
    cui_color bg = o->bg.a ? o->bg : (dark ? cui_mix(CUI_C(ui, SURFACE), CUI_C(ui, BACKGROUND), 0.4f) : CUI_C(ui, SURFACE_MUTED));
    on->bg = bg;   /* the code block's surface */
    on->border = o->no_chrome ? 0 : 1;
    cui__tween(ui, &st->focus_t, (ui->focus == f.lid || ui->focus == f.fid || ui->focus == f.gid) ? 1.0f : 0.0f, CUI__T_FOCUS);
    on->border_color = cui_mix(CUI_C(ui, BORDER), cui__edge_on(ui), st->focus_t * 0.7f);
    on->flags |= CUI_NF_CLIP;
    cui__open(ui, outer);
    if (st->mode) cui__edf_build_bar(&f);
    cui__edf_follow_caret(&f);
    cui__edf_build_lines(&f, &L, json, dark);
    if (f.focused) cui__wakeup_after(ui, 0.53f);
    if (f.focused && ui->platform.set_text_input_rect) {
        int cl = CUI_CLAMP(f.caret_line, 0, E.nl - 1);
        int ls = E.ls[cl], le = cui__ed_end(&E, cl);
        int cp = CUI_CLAMP(e->cursor, ls, le);
        float cxp = f.gx + CUI__ED_GAP - st->sx + cui__ed_w(ui, f.size, E.tab, f.cw, E.buf, ls, cp);
        cui_rect cr = { cxp, f.br.y + CUI__ED_INSET + (float)((double)f.caret_line * f.lh - st->sy), 1, f.lh };
        ui->platform.set_text_input_rect(ui->platform.user, cr);
    }
    if (f.focused && !o->no_chrome) cui__focus_ring(ui, outer, ui->focus_visible ? 1.0f : 0.0f);
    cui__close(ui);   /* outer */
    ui->last_id = f.id;

    res.changed = E.changed;
    res.refused = E.refused;
    res.focused = ui->focus == f.lid || ui->focus == f.fid || ui->focus == f.gid;
    res.cursor = e->cursor; res.anchor = e->anchor;
    res.line = f.caret_line + 1; res.column = f.caret_col + 1;
    res.line_count = E.nl;
    res.length = E.len;
    return res;
}
