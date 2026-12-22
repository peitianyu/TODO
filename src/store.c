/* 便签文件层：扫描 notes 目录下的 .md，解析 front matter 与正文，原子保存。
 *
 * 文件格式：
 *   ---
 *   color: yellow
 *   ---
 *
 *   ☐ 一条任务
 *   普通文字
 */
#include "app.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static const cui_color k_palette[TP_COLOR_COUNT] = {
    { 254, 243, 199, 255 }, /* yellow */
    { 220, 252, 231, 255 }, /* green  */
    { 252, 231, 243, 255 }, /* pink   */
    { 237, 233, 254, 255 }, /* purple */
    { 219, 234, 254, 255 }, /* blue   */
    { 229, 231, 235, 255 }, /* gray   */
};

static const char *k_color_names[TP_COLOR_COUNT] = {
    "yellow", "green", "pink", "purple", "blue", "gray",
};

const cui_color *tp_palette(void) { return k_palette; }

const char *tp_color_name(int c) {
    if (c < 0 || c >= TP_COLOR_COUNT) return k_color_names[TP_YELLOW];
    return k_color_names[c];
}

/* ---- 行工具 ---- */

static const char *line_next(const char *p) {
    const char *e = strchr(p, '\n');
    return e ? e + 1 : p + strlen(p);
}

static size_t line_len(const char *p) {
    const char *e = strchr(p, '\n');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n && p[n - 1] == '\r') n--;
    return n;
}

/* 返回正文起点；front_len 是 front matter 的字节数（0 表示没有）。
 * cat / cat_cap 非空时读出 `category:`（也认 `cat:`），空字符串 = 未分类。
 * order / has_order 非空时读出手动排序的 `order:`（没写 has_order 为 false）。 */
static size_t parse_front(const char *buf, size_t len, int *color, bool *pinned, bool *ontop,
                          bool *sticker, int *opacity, double *order, bool *has_order,
                          char *cat, size_t cat_cap, size_t *front_len) {
    *color = TP_YELLOW;
    if (pinned) *pinned = false;
    if (ontop) *ontop = false;
    if (sticker) *sticker = false;
    if (opacity) *opacity = 0;
    if (order) *order = 0;
    if (has_order) *has_order = false;
    if (cat && cat_cap) cat[0] = 0;
    *front_len = 0;

    size_t bom = 0;
    if (len >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB &&
        (unsigned char)buf[2] == 0xBF) {
        bom = 3;
        buf += 3;
        len -= 3;
    }
    if (len < 4) return bom;
    if (line_len(buf) != 3 || strncmp(buf, "---", 3) != 0) return bom;

    const char *end = buf + len;
    const char *p = line_next(buf);
    while (p < end) {
        size_t n = line_len(p);
        if (n == 3 && strncmp(p, "---", 3) == 0) {
            const char *after = line_next(p);
            *front_len = bom + (size_t)(after - buf);
            return *front_len;
        }
        if (n > 6 && strncmp(p, "color:", 6) == 0) {
            const char *v = p + 6;
            size_t vl = n - 6;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            char tmp[32];
            size_t c = vl < sizeof tmp - 1 ? vl : sizeof tmp - 1;
            memcpy(tmp, v, c);
            tmp[c] = 0;
            for (int i = 0; i < TP_COLOR_COUNT; i++)
                if (strcmp(tmp, k_color_names[i]) == 0) *color = i;
        }
        if (pinned && n > 7 && strncmp(p, "pinned:", 7) == 0) {
            const char *v = p + 7;
            size_t vl = n - 7;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            if (vl >= 4 && (strncmp(v, "true", 4) == 0 || strncmp(v, "yes", 3) == 0 || v[0] == '1'))
                *pinned = true;
        }
        if (ontop && n > 6 && strncmp(p, "ontop:", 6) == 0) {
            const char *v = p + 6;
            size_t vl = n - 6;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            if (vl >= 4 && (strncmp(v, "true", 4) == 0 || strncmp(v, "yes", 3) == 0 || v[0] == '1'))
                *ontop = true;
        }
        if (sticker && n > 8 && strncmp(p, "sticker:", 8) == 0) {
            const char *v = p + 8;
            size_t vl = n - 8;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            if (vl >= 4 && (strncmp(v, "true", 4) == 0 || strncmp(v, "yes", 3) == 0 || v[0] == '1'))
                *sticker = true;
        }
        if (opacity && n > 8 && strncmp(p, "opacity:", 8) == 0) {
            const char *v = p + 8;
            size_t vl = n - 8;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            int pct = 0;
            for (size_t i = 0; i < vl && v[i] >= '0' && v[i] <= '9'; i++) pct = pct * 10 + (v[i] - '0');
            if (pct >= 20 && pct <= 100) *opacity = pct;   /* 太淡就没法点了，下限 20 */
        }
        if (order && has_order && n > 6 && strncmp(p, "order:", 6) == 0) {
            const char *v = p + 6;
            size_t vl = n - 6;
            while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
            char tmp[32];
            size_t c = vl < sizeof tmp - 1 ? vl : sizeof tmp - 1;
            memcpy(tmp, v, c);
            tmp[c] = 0;
            char *end = NULL;
            double d = strtod(tmp, &end);
            if (end && end != tmp) { *order = d; *has_order = true; }
        }
        if (cat && cat_cap) {
            const char *v = NULL;
            size_t vl = 0;
            if (n > 9 && strncmp(p, "category:", 9) == 0) { v = p + 9; vl = n - 9; }
            else if (n > 4 && strncmp(p, "cat:", 4) == 0) { v = p + 4; vl = n - 4; }
            if (v) {
                while (vl && (*v == ' ' || *v == '\t')) { v++; vl--; }
                while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t' || v[vl - 1] == '\r')) vl--;
                if (vl >= 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]) { v++; vl -= 2; }
                if (vl >= cat_cap) {
                    vl = cat_cap - 1;
                    while (vl && ((unsigned char)v[vl] & 0xC0) == 0x80) vl--;
                }
                memcpy(cat, v, vl);
                cat[vl] = 0;
            }
        }
        p = line_next(p);
    }
    return bom;
}

static const char *skip_marker(const char *p, size_t len, size_t *out_len) {
    size_t i = 0;
    while (i < len && (p[i] == ' ' || p[i] == '\t')) i++;
    if (i + 5 <= len && (memcmp(p + i, "- [ ]", 5) == 0 || memcmp(p + i, "- [x]", 5) == 0)) {
        i += 5;
    } else if (i + 3 <= len && (memcmp(p + i, "\xE2\x98\x90", 3) == 0 ||
                                memcmp(p + i, "\xE2\x98\x91", 3) == 0 ||
                                memcmp(p + i, "\xE2\x9C\x98", 3) == 0)) {
        i += 3;
    } else if (i + 3 <= len && (memcmp(p + i, "\xE2\x80\xA2", 3) == 0 ||
                                memcmp(p + i, "\xE2\x80\xA3", 3) == 0)) {
        i += 3;
    } else {
        while (i < len && (p[i] == '-' || p[i] == '*' || p[i] == '#')) i++;
    }
    while (i < len && (p[i] == ' ' || p[i] == '\t')) i++;
    *out_len = len - i;
    return p + i;
}

/* 拷贝并去掉尾部空白，不把 UTF-8 字符切成两半。 */
static void copy_trim(char *dst, size_t cap, const char *src, size_t len) {
    while (len && (src[len - 1] == ' ' || src[len - 1] == '\t' || src[len - 1] == '\r')) len--;
    if (len >= cap) {
        len = cap - 1;
        while (len && ((unsigned char)src[len] & 0xC0) == 0x80) len--;
    }
    memcpy(dst, src, len);
    dst[len] = 0;
}

static void strip_trailing_meta(char *s) {    for (;;) {
        size_t n = strlen(s);
        while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
        if (n < 2 || s[n - 1] != ')') return;
        char *open = strrchr(s, '(');
        if (!open) return;
        char *at = open;
        while (at > s && at[-1] != ' ' && at[-1] != '\t') at--;
        bool meta = !strncmp(at, "@started(", 9) || !strncmp(at, "@done(", 6) ||
                    !strncmp(at, "@cancelled(", 11) || !strncmp(at, "@est(", 5) ||
                    !strncmp(at, "@took(", 6) || !strncmp(at, "@due(", 5);
        if (!meta) return;
        *at = 0;
    }
}

/* ---- 标签 ---- */

/* 标签字符：字母数字、_、-，以及 UTF-8 多字节（中文标签也认） */
static bool tag_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c >= 0x80;
}

static bool tag_same(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++, cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == *b;
}

static void note_add_tag(tp_note *n, const char *tag, size_t len) {
    char buf[TP_TAG_LEN];
    if (!len) return;
    if (len >= sizeof buf) return;                 /* 过长的当拼写错误处理 */
    memcpy(buf, tag, len);
    buf[len] = 0;
    for (int i = 0; i < n->tag_count; i++)
        if (tag_same(n->tags[i], buf)) return;
    if (n->tag_count >= TP_NOTE_TAGS) return;
    snprintf(n->tags[n->tag_count], TP_TAG_LEN, "%s", buf);
    n->tag_count++;
}

/* 一行里的 #tag：`#` 前必须是行首或空白，避免 URL#frag / a#b；`# 标题` 不算 */
static void scan_line_tags(const char *p, size_t len, tp_note *n) {
    for (size_t i = 0; i < len; i++) {
        if (p[i] != '#') continue;
        if (i > 0 && p[i - 1] != ' ' && p[i - 1] != '\t') continue;
        size_t j = i + 1;
        while (j < len && tag_char((unsigned char)p[j])) j++;
        if (j > i + 1) note_add_tag(n, p + i + 1, j - i - 1);
        i = j - 1;
    }
}

/* ---- 截止日期 ---- */

static int today_ymd(void) {
    time_t t = time(NULL);
    struct tm *tmv = localtime(&t);
    if (!tmv) return 0;
    return (tmv->tm_year + 1900) * 10000 + (tmv->tm_mon + 1) * 100 + tmv->tm_mday;
}

/* 行内 @due(YYYY-MM-DD)，返回 YYYYMMDD */
static bool line_due(const char *p, size_t len, int *ymd) {
    for (size_t i = 0; i + 6 <= len; i++) {
        if (p[i] != '@' || memcmp(p + i, "@due(", 5) != 0) continue;
        char buf[16];
        size_t n = len - (i + 5);
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, p + i + 5, n);
        buf[n] = 0;
        int y = 0, m = 0, d = 0;
        if (sscanf(buf, "%d-%d-%d", &y, &m, &d) == 3 && y > 1970 &&
            m >= 1 && m <= 12 && d >= 1 && d <= 31) {
            *ymd = y * 10000 + m * 100 + d;
            return true;
        }
    }
    return false;
}

/* 行内时间戳，如 @started(2026-12-05T09:00:00) */
static bool line_stamp(const char *p, size_t len, const char *key, time_t *out) {
    size_t kl = strlen(key);
    for (size_t i = 0; i + kl <= len; i++) {
        if (memcmp(p + i, key, kl) != 0) continue;
        char buf[32];
        size_t n = len - (i + kl);
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, p + i + kl, n);
        buf[n] = 0;
        int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
        if (sscanf(buf, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) < 5) continue;
        struct tm tmv;
        memset(&tmv, 0, sizeof tmv);
        tmv.tm_year = y - 1900;
        tmv.tm_mon = mo - 1;
        tmv.tm_mday = d;
        tmv.tm_hour = h;
        tmv.tm_min = mi;
        tmv.tm_sec = s;
        time_t tt = mktime(&tmv);
        if (tt > 0) {
            *out = tt;
            return true;
        }
    }
    return false;
}

/* 行内 @est(30m) / @est(1h30m) / @est(90)，返回分钟；没有或为 0 返回 0 */
static int line_est_min(const char *p, size_t len) {
    for (size_t i = 0; i + 6 <= len; i++) {
        if (p[i] != '@' || memcmp(p + i, "@est(", 5) != 0) continue;
        const char *s = p + i + 5;
        const char *e = memchr(s, ')', len - (i + 5));
        if (!e) continue;
        int total = 0, any = 0;
        while (s < e) {
            while (s < e && !(*s >= '0' && *s <= '9')) s++;
            if (s >= e) break;
            int v = 0;
            while (s < e && *s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
            char u = s < e ? *s : 0;
            if (u == 'h' || u == 'H') { total += v * 60; s++; }
            else if (u == 'm' || u == 'M') { total += v; s++; }
            else total += v;                 /* 纯数字按分钟 */
            any = 1;
        }
        return any ? total : 0;
    }
    return 0;
}

static void analyse_body(const char *body, size_t len, tp_note *n) {
    n->title[0] = 0;
    n->preview[0] = 0;
    n->open_tasks = 0;
    n->done_tasks = 0;
    n->tag_count = 0;
    n->due_today = false;
    n->overdue = false;
    n->est_over = false;

    const char *end = body + len;
    const char *p = body;
    int got_title = 0, got_preview = 0;

    while (p < end) {
        size_t ln = line_len(p);
        size_t off = 0;
        while (off < ln && (p[off] == ' ' || p[off] == '\t')) off++;
        const char *q = p + off;
        size_t ql = ln - off;

        if (ql >= 3 && memcmp(q, "\xE2\x98\x90", 3) == 0) n->open_tasks++;
        else if (ql >= 3 && memcmp(q, "\xE2\x98\x91", 3) == 0) n->done_tasks++;
        else if (ql >= 5 && memcmp(q, "- [ ]", 5) == 0) n->open_tasks++;
        else if (ql >= 5 && memcmp(q, "- [x]", 5) == 0) n->done_tasks++;

        /* 未完成的任务行才有截止日期意义；完成 / 取消的不再提醒 */
        bool open_task = (ql >= 3 && memcmp(q, "\xE2\x98\x90", 3) == 0) ||
                         (ql >= 5 && memcmp(q, "- [ ]", 5) == 0);
        int ymd = 0;
        if (open_task && line_due(p, ln, &ymd)) {
            int today = today_ymd();
            if (ymd < today) n->overdue = true;
            else if (ymd == today) n->due_today = true;
        }
        /* 同一行有 @started 与 @est，且已用超过预计 → 超时 */
        int est = open_task ? line_est_min(p, ln) : 0;
        if (est > 0) {
            time_t st = 0;
            if (line_stamp(p, ln, "@started(", &st) &&
                (long long)time(NULL) - (long long)st > (long long)est * 60)
                n->est_over = true;
        }

        scan_line_tags(p, ln, n);

        size_t sl = 0;
        const char *s = skip_marker(p, ln, &sl);
        if (sl) {
            if (!got_title) {
                copy_trim(n->title, sizeof n->title, s, sl);
                strip_trailing_meta(n->title);
                got_title = 1;
            } else if (got_preview < 2) {
                char tmp[96];
                copy_trim(tmp, sizeof tmp, s, sl);
                strip_trailing_meta(tmp);
                size_t used = strlen(n->preview);
                if (used + 1 < sizeof n->preview)
                    snprintf(n->preview + used, sizeof n->preview - used, "%s%s",
                             used ? "  \xC2\xB7  " : "", tmp);
                got_preview++;
            }
        }
        p = line_next(p);
    }
}

/* 超时的任务行号（1 基）：未完成 + 同行 @started/@est + 已用超过预计 */
int tp_over_lines(const char *body, int *out, int cap) {
    int n = 0, line = 1;
    if (!body || !out || cap <= 0) return 0;
    const char *p = body;
    while (*p) {
        size_t len = line_len(p);
        size_t off = 0;
        while (off < len && (p[off] == ' ' || p[off] == '\t')) off++;
        const char *q = p + off;
        size_t ql = len - off;
        bool open_task = (ql >= 3 && memcmp(q, "\xE2\x98\x90", 3) == 0) ||
                         (ql >= 5 && memcmp(q, "- [ ]", 5) == 0);
        if (open_task) {
            int est = line_est_min(p, len);
            time_t st = 0;
            if (est > 0 && line_stamp(p, len, "@started(", &st) &&
                (long long)time(NULL) - (long long)st > (long long)est * 60) {
                if (n < cap) out[n] = line;
                n++;
            }
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
        line++;
    }
    return n;
}

static char *read_file(const char *path, size_t *out_len) {    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    if (out_len) *out_len = rd;
    return buf;
}

static void front_apply_color(char *front, size_t cap, const char *color) {
    if (!front[0]) {
        snprintf(front, cap, "---\ncolor: %s\n---\n", color);
        return;
    }
    char out[TP_FRONT_CAP];
    size_t o = 0;
    bool replaced = false;
    const char *p = front;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        size_t ln = len;
        while (ln && (p[ln - 1] == '\n' || p[ln - 1] == '\r')) ln--;
        if (!replaced && ln > 6 && strncmp(p, "color:", 6) == 0) {
            int w = snprintf(out + o, sizeof out - o, "color: %s\n", color);
            if (w > 0) o += (size_t)w;
            replaced = true;
        } else if (o + len < sizeof out) {
            memcpy(out + o, p, len);
            o += len;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[o] = 0;
    if (!replaced) {
        snprintf(front, cap, "---\ncolor: %s\n---\n", color);
        return;
    }
    snprintf(front, cap, "%s", out);
}

static bool write_note_file(const char *path, const char *front, const char *body) {
    char tmp[TP_PATH_CAP + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;

    size_t fl = strlen(front), bl = strlen(body);
    bool ok = fwrite(front, 1, fl, f) == fl && fwrite(body, 1, bl, f) == bl;
    if (fflush(f) != 0) ok = false;
    fclose(f);

    if (!ok) { remove(tmp); return false; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp);
        return false;
    }
#else
    if (rename(tmp, path) != 0) { remove(tmp); return false; }
#endif
    return true;
}

static void read_meta(const char *path, tp_note *n, bool front_cat) {
    size_t len = 0;
    char *buf = read_file(path, &len);
    if (!buf) return;
    size_t fl = 0;
    int color = TP_YELLOW;
    bool pinned = false, ontop = false, sticker = false;
    int opacity = 0;
    char cat[TP_CAT_LEN];
    size_t body_off = parse_front(buf, len, &color, &pinned, &ontop, &sticker, &opacity,
                                  &n->order, &n->has_order,
                                  front_cat ? cat : NULL, front_cat ? sizeof cat : 0, &fl);
    n->color = color;
    n->pinned = pinned;
    n->ontop = ontop;
    n->sticker = sticker;
    n->opacity = opacity;
    if (front_cat) snprintf(n->cat, sizeof n->cat, "%s", cat);
    analyse_body(buf + body_off, len - body_off, n);
    free(buf);
}

static int cmp_note(const void *pa, const void *pb) {
    const tp_note *x = pa, *y = pb;
    if (x->pinned != y->pinned) return x->pinned ? -1 : 1;   /* 置顶的排前面 */
    /* 手动排过序的按 order 升序；没排过的（新加的 / 从外面拿进来的）排在后面 */
    if (x->has_order || y->has_order) {
        if (!y->has_order) return -1;
        if (!x->has_order) return 1;
        if (x->order < y->order) return -1;
        if (x->order > y->order) return 1;
    }
    if (x->mtime < y->mtime) return 1;
    if (x->mtime > y->mtime) return -1;
    return strcmp(y->name, x->name);
}

static void local_time(time_t t, struct tm *out) {
    struct tm *tmp = localtime(&t);
    if (tmp) *out = *tmp;
    else memset(out, 0, sizeof *out);
}

#ifdef _WIN32
static bool file_mtime(const char *path, long long *out) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &d)) return false;
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    ULARGE_INTEGER u;
    u.LowPart = d.ftLastWriteTime.dwLowDateTime;
    u.HighPart = d.ftLastWriteTime.dwHighDateTime;
    if (out) *out = (long long)(u.QuadPart / 10000000ULL) - 11644473600LL;
    return true;
}
#else
static bool file_mtime(const char *path, long long *out) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (out) *out = (long long)st.st_mtime;
    return true;
}
#endif

/* dst 已存在时在扩展名前加 -<时间戳>：name-1699999999.md（仍以 .md 结尾，回收站能扫到） */
static void unique_path(const char *dst, char *out, size_t cap) {
    if (!file_mtime(dst, NULL)) {
        snprintf(out, cap, "%s", dst);
        return;
    }
    size_t n = strlen(dst), keep = n;
    if (n > 3 && strcmp(dst + n - 3, ".md") == 0) keep = n - 3;
    if (keep + 32 >= cap) keep = cap - 32;
    memcpy(out, dst, keep);
    snprintf(out + keep, cap - keep, "-%lld%s", (long long)time(NULL),
             dst + keep);
}

static void add_note_file_at(tp_app *a, const char *dir, const char *cat, const char *name) {    size_t nl = strlen(name);
    if (nl < 4 || strcmp(name + nl - 3, ".md") != 0) return;
    if (a->count >= TP_MAX_NOTES) return;

    tp_note *n = &a->items[a->count];
    memset(n, 0, sizeof *n);
    snprintf(n->name, sizeof n->name, "%.95s", name);
    snprintf(n->path, sizeof n->path, "%.400s/%.95s", dir, name);
    snprintf(n->cat, sizeof n->cat, "%.63s", cat ? cat : "");

    long long mt = 0;
    if (!file_mtime(n->path, &mt)) return;
    n->mtime = mt;
    read_meta(n->path, n, cat == NULL);
    a->count++;
}

/* 一个目录里的 .md（不看子目录）；cat == NULL 表示便签目录（分类取 front matter），
 * 否则把该目录名当作分类写进每条便签（归档 / 回收站）。 */
static void scan_flat(tp_app *a, const char *dir, const char *cat) {
#ifdef _WIN32
    char pat[TP_PATH_CAP];
    snprintf(pat, sizeof pat, "%.400s/*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            add_note_file_at(a, dir, cat, fd.cFileName);
        } while (a->count < TP_MAX_NOTES && FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && a->count < TP_MAX_NOTES) {
            if (e->d_name[0] == '.') continue;
            add_note_file_at(a, dir, cat, e->d_name);
        }
        closedir(d);
    }
#endif
}

/* 目录名是系统 ANSI（Windows 上是 GBK 之类），CUI 只认 UTF-8：两边各存一份。
 * 读目录时把 ANSI 转 UTF-8 给界面，落盘时再转回 ANSI。 */
static void name_to_utf8(const char *in, char *out, size_t cap) {
#ifdef _WIN32
    wchar_t w[256];
    if (MultiByteToWideChar(CP_ACP, 0, in, -1, w, 256) > 0 &&
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return;
#endif
    size_t n = strlen(in);
    if (n >= cap) n = cap - 1;
    memcpy(out, in, n);
    out[n] = 0;
}

static void name_from_utf8(const char *in, char *out, size_t cap) {
#ifdef _WIN32
    wchar_t w[256];
    if (MultiByteToWideChar(CP_UTF8, 0, in, -1, w, 256) > 0 &&
        WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return;
#endif
    size_t n = strlen(in);
    if (n >= cap) n = cap - 1;
    memcpy(out, in, n);
    out[n] = 0;
}

/* 读目录里的子目录名 */
static void scan_subdirs(tp_app *a) {
    a->cat_count = 0;
#ifdef _WIN32
    char pat[TP_PATH_CAP];
    snprintf(pat, sizeof pat, "%.400s/*", a->archive);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (fd.cFileName[0] == '.' || a->cat_count >= TP_CAT_MAX) continue;
            snprintf(a->cat_dir[a->cat_count], TP_CAT_LEN, "%.63s", fd.cFileName);
            name_to_utf8(fd.cFileName, a->cats[a->cat_count], TP_CAT_LEN);
            a->cat_count++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(a->archive);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && a->cat_count < TP_CAT_MAX) {
            if (e->d_name[0] == '.') continue;
            char p[TP_PATH_CAP];
            snprintf(p, sizeof p, "%.400s/%.63s", a->archive, e->d_name);
            struct stat st;
            if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            snprintf(a->cat_dir[a->cat_count], TP_CAT_LEN, "%.63s", e->d_name);
            name_to_utf8(e->d_name, a->cats[a->cat_count], TP_CAT_LEN);
            a->cat_count++;
        }
        closedir(d);
    }
#endif
    /* 冒泡排序（分类不多），两个数组一起动 */
    for (int i = 1; i < a->cat_count; i++)
        for (int j = i; j > 0 && strcmp(a->cats[j - 1], a->cats[j]) > 0; j--) {
            char t[TP_CAT_LEN];
            memcpy(t, a->cats[j - 1], TP_CAT_LEN);
            memcpy(a->cats[j - 1], a->cats[j], TP_CAT_LEN);
            memcpy(a->cats[j], t, TP_CAT_LEN);
            memcpy(t, a->cat_dir[j - 1], TP_CAT_LEN);
            memcpy(a->cat_dir[j - 1], a->cat_dir[j], TP_CAT_LEN);
            memcpy(a->cat_dir[j], t, TP_CAT_LEN);
        }
}

void tp_scan_categories(tp_app *a) { scan_subdirs(a); }

/* 所有便签用到的标签去重后排序，给列表顶部的 chips；筛选标签消失时回到全部 */
static int cmp_tag_str(const void *pa, const void *pb) {
    return strcmp((const char *)pa, (const char *)pb);
}

static void collect_tags(tp_app *a) {
    a->tag_count = 0;
    for (int i = 0; i < a->count; i++) {
        const tp_note *n = &a->items[i];
        for (int t = 0; t < n->tag_count; t++) {
            bool found = false;
            for (int k = 0; k < a->tag_count; k++)
                if (tag_same(a->tags[k], n->tags[t])) { found = true; break; }
            if (!found && a->tag_count < TP_TAGS_MAX)
                snprintf(a->tags[a->tag_count++], TP_TAG_LEN, "%s", n->tags[t]);
        }
    }
    qsort(a->tags, (size_t)a->tag_count, TP_TAG_LEN, cmp_tag_str);

    if (a->tag_filter[0]) {
        bool found = false;
        for (int k = 0; k < a->tag_count; k++)
            if (tag_same(a->tags[k], a->tag_filter)) { found = true; break; }
        if (!found) a->tag_filter[0] = 0;
    }

    /* 今日 / 逾期计数；筛选值没有对应便签时回到全部 */
    a->due_today_count = 0;
    a->overdue_count = 0;
    for (int i = 0; i < a->count; i++) {
        if (a->items[i].due_today) a->due_today_count++;
        if (a->items[i].overdue) a->overdue_count++;
    }
    if (a->due_filter == 1 && !a->due_today_count) a->due_filter = 0;
    if (a->due_filter == 2 && !a->overdue_count) a->due_filter = 0;
}

/* 便签视图的分类：front matter 里 category: 的合集（去重排序），给顶部 chips */
static int cmp_cat_str(const void *pa, const void *pb) {
    return strcmp((const char *)pa, (const char *)pb);
}

static void collect_note_cats(tp_app *a) {
    a->note_cat_count = 0;
    a->note_none_count = 0;
    for (int i = 0; i < a->count; i++) {
        const char *c = a->items[i].cat;
        if (!c[0]) { a->note_none_count++; continue; }
        bool found = false;
        for (int k = 0; k < a->note_cat_count; k++)
            if (strcmp(a->note_cats[k], c) == 0) { found = true; break; }
        if (!found && a->note_cat_count < TP_CAT_MAX)
            snprintf(a->note_cats[a->note_cat_count++], TP_CAT_LEN, "%s", c);
    }
    qsort(a->note_cats, (size_t)a->note_cat_count, TP_CAT_LEN, cmp_cat_str);

    /* 分类消失时回到全部；“未分类”是固定分区，选中后不自动清掉
     * （归档视图的 cat_filter 不在这里管） */
    if (a->cat_filter >= a->note_cat_count) a->cat_filter = TP_CAT_ALL;
}

void tp_store_reload(tp_app *a) {
    /* 目录被手工删掉 / 同步工具拿走时自己重建，不用重启 */
    tp_ensure_dir(a->notes);
    tp_ensure_dir(a->trash);
    tp_ensure_dir(a->archive);
    a->count = 0;
    scan_subdirs(a);
    if (a->view == TP_VIEW_NOTES) {
        scan_flat(a, a->notes, NULL);
    } else if (a->view == TP_VIEW_ARCHIVE) {
        if (a->cat_filter == TP_CAT_ALL || a->cat_filter == TP_CAT_NONE)
            scan_flat(a, a->archive, "");        /* 未分类的归档 */
        for (int c = 0; c < a->cat_count; c++) {
            if (a->cat_filter != TP_CAT_ALL && a->cat_filter != c) continue;
            char dir[TP_PATH_CAP];
            snprintf(dir, sizeof dir, "%.400s/%s", a->archive, a->cat_dir[c]);
            scan_flat(a, dir, a->cats[c]);
        }
        if (a->cat_filter >= a->cat_count) a->cat_filter = TP_CAT_ALL;
    } else {
        scan_flat(a, a->trash, "");
    }

    qsort(a->items, (size_t)a->count, sizeof(tp_note), cmp_note);
    /* 选中项按文件名跟随：重排（置顶 / 外部改动）后仍指向同一条便签，文件没了就取消选中 */
    if (a->selected >= 0) {
        char keep[96] = "";
        if (a->selected < a->count) snprintf(keep, sizeof keep, "%s", a->items[a->selected].name);
        int idx = -1;
        for (int i = 0; keep[0] && i < a->count; i++)
            if (strcmp(a->items[i].name, keep) == 0) { idx = i; break; }
        a->selected = idx;
    }
    collect_tags(a);
    if (a->view == TP_VIEW_NOTES) {
        collect_note_cats(a);
    } else {
        a->note_cat_count = 0;          /* 归档 / 回收站不显示便签分类 chips */
        a->note_none_count = 0;
    }
}

/* 逐级创建目录（支持多级路径），返回最终目录是否存在 */
bool tp_ensure_dir(const char *path) {
    if (!path || !path[0]) return false;
    char tmp[TP_PATH_CAP];
    size_t n = strlen(path);
    if (n >= sizeof tmp) n = sizeof tmp - 1;
    memcpy(tmp, path, n);
    tmp[n] = 0;

    for (size_t i = 1; i <= n; i++) {
        bool at_end = i == n;
        if (!at_end && tmp[i] != '/' && tmp[i] != '\\') continue;
        char sep = tmp[i];
        tmp[i] = 0;
        /* 盘符本身（C:）不能 CreateDirectory；UNC 前缀里的失败也无妨 */
        bool skip = (i == 2 && tmp[1] == ':');
#ifdef _WIN32
        if (!skip) CreateDirectoryA(tmp, NULL);
#else
        if (!skip) mkdir(tmp, 0755);
#endif
        tmp[i] = sep;
    }

#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

/* 执行文件所在目录（默认把便签就存在这里）。 */
static bool exe_dir(char *out, size_t cap) {
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
    if (!n || n >= sizeof buf) return false;
    snprintf(out, cap, "%s", buf);
#else
    char buf[1024];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return false;
    buf[n] = 0;
    snprintf(out, cap, "%s", buf);
#endif
    char *s1 = strrchr(out, '/');
    char *s2 = strrchr(out, '\\');
    char *slash = s1 > s2 ? s1 : s2;
    if (!slash || slash == out + 2) return false;   /* 根目录不考虑 */
    *slash = 0;
    return true;
}

/* 应用里的路径（命令行参数、目录枚举）是系统代码页字节，而 CUI 的图片解码
 * 按 UTF-8 认路径（cui_image.c 里开了 STBI_WINDOWS_UTF8），两者不一致时
 * 含非 ASCII 字符的目录就会“图片丢失”。交给 CUI 之前统一转成 UTF-8。 */
void tp_path_utf8(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
#ifdef _WIN32
    wchar_t w[TP_PATH_CAP];
    int wn = MultiByteToWideChar(CP_ACP, 0, in, -1, w, (int)(sizeof w / sizeof w[0]));
    if (wn > 0 && WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return;
#endif
    snprintf(out, cap, "%s", in);
}

/* 反过来：给子进程用。CreateProcessA 与 CRT 都按系统代码页收命令行参数，
 * 而 Markdown 里的图片路径是 UTF-8，直接传过去会变成乱码路径。 */
void tp_path_ansi(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
#ifdef _WIN32
    wchar_t w[TP_PATH_CAP];
    int wn = MultiByteToWideChar(CP_UTF8, 0, in, -1, w, (int)(sizeof w / sizeof w[0]));
    if (wn > 0 && WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)cap, NULL, NULL) > 0) return;
#endif
    snprintf(out, cap, "%.*s", (int)cap - 1, in);
}

/* 只准备目录（图片窗口这种不需要便签数据的形态用）：root、notes/trash/archive
 * 与 UTF-8 版便签目录（窗口位置记忆、图片路径都靠它们）。 */
bool tp_store_paths(tp_app *a) {
    const char *env = getenv("TODOPLUS_DIR");
    if (env && env[0]) {
        snprintf(a->root, sizeof a->root, "%s", env);
    } else if (!exe_dir(a->root, sizeof a->root)) {
        const char *home = getenv("HOME");
        if (!home || !home[0]) home = getenv("USERPROFILE");
        if (!home || !home[0]) return false;
        snprintf(a->root, sizeof a->root, "%s/TodoPlus", home);
    }
    /* 便签放在 root 下的 notes/（默认 root 就是执行文件所在目录） */
    snprintf(a->notes, sizeof a->notes, "%.480s/notes", a->root);
    tp_path_utf8(a->notes, a->notes8, sizeof a->notes8);   /* 图片解码按 UTF-8 认路径 */
    snprintf(a->trash, sizeof a->trash, "%.480s/trash", a->root);
    snprintf(a->archive, sizeof a->archive, "%.480s/archive", a->notes);

    return tp_ensure_dir(a->root) && tp_ensure_dir(a->notes) && tp_ensure_dir(a->trash) &&
           tp_ensure_dir(a->archive);
}

bool tp_store_init(tp_app *a) {
    memset(a, 0, sizeof *a);
    a->selected = -1;
    a->editor_index = -1;
    a->cat_filter = TP_CAT_ALL;
    a->ctx_index = -1;
    a->act_kind = TP_ACT_NONE;
    a->arc_target_name[0] = 0;

    if (!tp_store_paths(a)) return false;

    tp_store_reload(a);
    return true;
}

bool tp_new_note_near(const char *note_path, char *out, size_t cap) {
    char dir[TP_PATH_CAP];
    snprintf(dir, sizeof dir, "%s", note_path);
    char *s1 = strrchr(dir, '/');
    char *s2 = strrchr(dir, '\\');
    char *slash = s1 > s2 ? s1 : s2;
    if (!slash) return false;
    *slash = 0;

    time_t t = time(NULL);
    struct tm tmv;
    local_time(t, &tmv);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);

    char name[96];
    snprintf(name, sizeof name, "%s.md", stamp);
    char path[TP_PATH_CAP];
    snprintf(path, sizeof path, "%.400s/%.95s", dir, name);
    for (int i = 2; i < 100; i++) {
        long long mt = 0;
        if (!file_mtime(path, &mt)) break;
        snprintf(name, sizeof name, "%s-%d.md", stamp, i);
        snprintf(path, sizeof path, "%.400s/%.95s", dir, name);
    }
    if (!write_note_file(path, "---\ncolor: yellow\n---\n", "")) return false;
    snprintf(out, cap, "%s", path);
    return true;
}

bool tp_open_single(tp_app *a, const char *path) {
    if (!path || !path[0]) return false;
    memset(a, 0, sizeof *a);
    a->selected = 0;
    a->editor_index = 0;
    a->force_hover = -1;
    a->cat_filter = TP_CAT_ALL;
    a->ctx_index = -1;
    a->act_kind = TP_ACT_NONE;
    a->arc_target_name[0] = 0;

    tp_note *n = &a->items[0];
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    const char *base = slash > bslash ? slash : bslash;
    base = base ? base + 1 : path;
    snprintf(n->name, sizeof n->name, "%.95s", base);
    snprintf(n->path, sizeof n->path, "%s", path);
    a->count = 1;

    /* 便签目录固定是 <root>/notes（图片 assets/ 在这里）：归档 / 回收站里的便签
     * 文件不在 notes/ 直属目录，若拿便签所在目录当 notes，`assets/xxx.png` 就全成
     * 「图片丢失」。只有外部路径（不在本程序 root 下）才退回按便签位置推。 */
    char app_root[TP_PATH_CAP] = "";
    const char *env = getenv("TODOPLUS_DIR");
    if (env && env[0]) snprintf(app_root, sizeof app_root, "%.*s", (int)sizeof app_root - 1, env);
    else if (!exe_dir(app_root, sizeof app_root)) app_root[0] = 0;
    bool under_root = false;
    if (app_root[0]) {
        size_t bl = strlen(app_root);
        under_root = strlen(path) > bl && strncmp(path, app_root, bl) == 0 &&
                     (path[bl] == '/' || path[bl] == '\\');
    }
    if (under_root) {
        snprintf(a->root, sizeof a->root, "%.*s", (int)sizeof a->root - 1, app_root);
        snprintf(a->notes, sizeof a->notes, "%.480s/notes", app_root);
    } else {
        snprintf(a->notes, sizeof a->notes, "%.*s", (int)sizeof a->notes - 1, path);
        if (a->notes[0]) {
            char *s1 = strrchr(a->notes, '/');
            char *s2 = strrchr(a->notes, '\\');
            char *slash = s1 > s2 ? s1 : s2;
            if (slash) *slash = 0;
        }
        snprintf(a->root, sizeof a->root, "%s", a->notes);
        if (a->root[0]) {
            char *s1 = strrchr(a->root, '/');
            char *s2 = strrchr(a->root, '\\');
            char *slash = s1 > s2 ? s1 : s2;
            if (slash) *slash = 0;
        }
    }
    tp_path_utf8(a->notes, a->notes8, sizeof a->notes8);   /* 图片解码按 UTF-8 认路径 */
    snprintf(a->trash, sizeof a->trash, "%.500s/trash", a->root);
    snprintf(a->archive, sizeof a->archive, "%.480s/archive", a->notes);
    tp_ensure_dir(a->trash);

    long long mt = 0;
    if (file_mtime(n->path, &mt)) n->mtime = mt;
    read_meta(n->path, n, true);
    if (!tp_load_body(a, 0)) return false;
    a->editor_open = true;
    return true;
}

/* ---- 上次打开的窗口 ----------------------------------------------------
 * 存 <root>/state/last.txt，一行："note=<便签路径>" 或 "list"。
 * 不带参数启动时先读它：上次是便签就接着开那条便签，否则开列表。
 * root 与便签目录同一套规则（TODOPLUS_DIR 优先，否则执行文件所在目录）。 */
static bool last_open_base(char *out, size_t cap) {
    const char *env = getenv("TODOPLUS_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        return true;
    }
    return exe_dir(out, cap);
}

bool tp_last_open_note(char *out, size_t cap) {
    if (!out || cap < 2) return false;
    out[0] = 0;
    char base[TP_PATH_CAP], path[TP_PATH_CAP], line[TP_PATH_CAP];
    if (!last_open_base(base, sizeof base)) return false;
    snprintf(path, sizeof path, "%.430s/state/last.txt", base);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = false;
    if (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (strncmp(line, "note=", 5) == 0 && line[5]) {
            snprintf(out, cap, "%s", line + 5);
            ok = true;
        }
    }
    fclose(f);
    if (ok && !file_mtime(out, NULL)) {   /* 便签已删/移走：退回列表 */
        out[0] = 0;
        ok = false;
    }
    return ok;
}

bool tp_last_open_save(const char *note_path) {
    char base[TP_PATH_CAP], dir[TP_PATH_CAP], path[TP_PATH_CAP];
    if (!last_open_base(base, sizeof base)) return false;
    snprintf(dir, sizeof dir, "%.430s/state", base);
    if (!tp_ensure_dir(dir)) return false;
    snprintf(path, sizeof path, "%.430s/state/last.txt", base);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = note_path && note_path[0] ? fprintf(f, "note=%s\n", note_path) > 0
                                        : fprintf(f, "list\n") > 0;
    if (fclose(f) != 0) ok = false;
    return ok;
}

/* ---- 最近最常用（任务栏跳转列表用） ------------------------------------
 * 存 <root>/state/recent.tsv，每行：次数<TAB>最后打开(unix 秒)<TAB>便签路径。
 * 每次打开一条便签记一次；排序分 = 次数 / (1 + 距今天数/7)（一周衰减一半），
 * 兼顾「最近」与「常用」。取仍然存在的前 N 条交给 jumplist.c。 */
#define TP_RECENT_KEEP 64
typedef struct {
    int count;
    long long last;
    char path[TP_PATH_CAP];
} tp_recent_row;

static bool recent_same_path(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++, cb = (unsigned char)*b++;
        if (ca == '/') ca = '\\';
        if (cb == '/') cb = '\\';
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == *b;
}

static bool recent_paths(char *dir, size_t dcap, char *file, size_t fcap) {
    char base[TP_PATH_CAP];
    if (!last_open_base(base, sizeof base)) return false;
    if (dir) snprintf(dir, dcap, "%.430s/state", base);
    if (file) snprintf(file, fcap, "%.430s/state/recent.tsv", base);
    return true;
}

static int recent_load(tp_recent_row *rows, int max) {
    char path[TP_PATH_CAP];
    if (!rows || max <= 0 || !recent_paths(NULL, 0, path, sizeof path)) return 0;
    size_t len = 0;
    char *buf = read_file(path, &len);
    if (!buf) return 0;
    int n = 0;
    char *p = buf;
    while (*p && n < max) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        size_t ln = strlen(p);
        while (ln && p[ln - 1] == '\r') p[--ln] = 0;
        char *t1 = strchr(p, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (t1 && t2 && t2[1]) {
            *t1 = 0;
            *t2 = 0;
            rows[n].count = atoi(p);
            rows[n].last = atoll(t1 + 1);
            if (rows[n].count < 1) rows[n].count = 1;
            snprintf(rows[n].path, sizeof rows[n].path, "%s", t2 + 1);
            if (rows[n].path[0]) n++;
        }
        if (!e) break;
        p = e + 1;
    }
    free(buf);
    return n;
}

static void recent_save(const tp_recent_row *rows, int n) {
    char dir[TP_PATH_CAP], path[TP_PATH_CAP], tmp[TP_PATH_CAP + 8];
    if (!recent_paths(dir, sizeof dir, path, sizeof path)) return;
    if (!tp_ensure_dir(dir)) return;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    bool ok = true;
    for (int i = 0; i < n; i++)
        if (fprintf(f, "%d\t%lld\t%s\n", rows[i].count, rows[i].last, rows[i].path) < 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(tmp); return; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) remove(tmp);
#else
    if (rename(tmp, path) != 0) remove(tmp);
#endif
}

void tp_recent_touch(const char *note_path) {
    if (!note_path || !note_path[0]) return;
    tp_recent_row rows[TP_RECENT_KEEP];
    int n = recent_load(rows, TP_RECENT_KEEP);
    long long now = (long long)time(NULL);

    int at = -1;
    for (int i = 0; i < n; i++)
        if (recent_same_path(rows[i].path, note_path)) { at = i; break; }

    tp_recent_row cur;
    memset(&cur, 0, sizeof cur);
    snprintf(cur.path, sizeof cur.path, "%s", note_path);
    if (at >= 0) {
        cur = rows[at];
        if (cur.count < 99999) cur.count++;
    } else {
        cur.count = 1;
    }
    cur.last = now;

    /* 最近打开的排到文件最前；满了丢最旧的 */
    if (at >= 0) {
        for (int i = at; i > 0; i--) rows[i] = rows[i - 1];
    } else {
        if (n < TP_RECENT_KEEP) n++;
        for (int i = n - 1; i > 0; i--) rows[i] = rows[i - 1];
    }
    rows[0] = cur;
    recent_save(rows, n);
}

/* 跳转列表条目的标题：正文第一行有内容的文字（与列表卡片的标题同一套剥标记），
 * 读不到就退回文件名（去掉 .md）。 */
static void recent_title(const char *path, char *out, size_t cap) {
    out[0] = 0;
    size_t len = 0;
    char *buf = read_file(path, &len);
    if (buf) {
        size_t fl = 0;
        int color = TP_YELLOW;
        bool pinned = false, ontop = false, sticker = false;
        int opacity = 0;
        size_t off = parse_front(buf, len, &color, &pinned, &ontop, &sticker, &opacity,
                                 NULL, NULL, NULL, 0, &fl);
        const char *p = buf + off, *end = buf + len;
        while (p < end) {
            size_t ln = line_len(p), sl = 0;
            const char *s = skip_marker(p, ln, &sl);
            if (sl) {
                copy_trim(out, cap, s, sl);
                strip_trailing_meta(out);
                break;
            }
            p = line_next(p);
        }
        free(buf);
    }
    if (!out[0]) {
        const char *b1 = strrchr(path, '/'), *b2 = strrchr(path, '\\');
        const char *b = b2 > b1 ? b2 : b1;
        b = b ? b + 1 : path;
        snprintf(out, cap, "%s", b);
        size_t n = strlen(out);
        if (n > 3 && strcmp(out + n - 3, ".md") == 0) out[n - 3] = 0;
    }
}

typedef struct {
    double score;
    long long last;
    int idx;
} recent_pick;

static int cmp_recent_pick(const void *pa, const void *pb) {
    const recent_pick *x = pa, *y = pb;
    if (x->score < y->score) return 1;
    if (x->score > y->score) return -1;
    if (x->last < y->last) return 1;
    if (x->last > y->last) return -1;
    return 0;
}

int tp_recent_list(int limit, char out_paths[][TP_PATH_CAP],
                   char out_titles[][TP_TITLE_CAP]) {
    if (!out_paths || !out_titles || limit <= 0) return 0;
    if (limit > TP_JUMP_LIMIT) limit = TP_JUMP_LIMIT;

    tp_recent_row rows[TP_RECENT_KEEP];
    int n = recent_load(rows, TP_RECENT_KEEP);
    long long now = (long long)time(NULL);
    recent_pick picks[TP_RECENT_KEEP];
    int pn = 0;
    for (int i = 0; i < n; i++) {
        if (!file_mtime(rows[i].path, NULL)) continue;   /* 已删 / 已移走 */
        double age = rows[i].last < now ? (double)(now - rows[i].last) / 86400.0 : 0.0;
        picks[pn].score = (double)rows[i].count / (1.0 + age / 7.0);
        picks[pn].last = rows[i].last;
        picks[pn].idx = i;
        pn++;
    }
    qsort(picks, (size_t)pn, sizeof picks[0], cmp_recent_pick);

    int out_n = 0;
    for (int i = 0; i < pn && out_n < limit; i++) {
        const char *path = rows[picks[i].idx].path;
        snprintf(out_paths[out_n], TP_PATH_CAP, "%s", path);
        recent_title(path, out_titles[out_n], TP_TITLE_CAP);
        out_n++;
    }
    return out_n;
}

int tp_find_note(tp_app *a, const char *name) {    for (int i = 0; i < a->count; i++)
        if (strcmp(a->items[i].name, name) == 0) return i;
    return -1;
}

bool tp_load_body(tp_app *a, int index) {
    if (index < 0 || index >= a->count) return false;
    tp_note *n = &a->items[index];

    size_t len = 0;
    char *buf = read_file(n->path, &len);
    if (!buf) return false;

    size_t fl = 0;
    int color = n->color;
    bool pinned = n->pinned, ontop = a->ontop, sticker = n->sticker;
    int opacity = 0;
    size_t body_off = parse_front(buf, len, &color, &pinned, &ontop, &sticker, &opacity,
                                  NULL, NULL, NULL, 0, &fl);

    if (fl > 0 && fl < sizeof a->front) {
        memcpy(a->front, buf, fl);
        a->front[fl] = 0;
    } else {
        a->front[0] = 0;
        front_apply_color(a->front, sizeof a->front, tp_color_name(color));
    }

    size_t blen = len - body_off;
    if (blen >= sizeof a->body) blen = sizeof a->body - 1;
    memcpy(a->body, buf + body_off, blen);
    a->body[blen] = 0;
    free(buf);

    n->color = color;
    n->pinned = pinned;
    n->ontop = ontop;
    n->opacity = opacity;
    a->ontop = ontop;
    a->editor_index = index;
    snprintf(a->editor_name, sizeof a->editor_name, "%s", n->name);
    a->dirty = false;
    a->save_failed = false;
    return true;
}

bool tp_save_body(tp_app *a) {
    if (a->editor_index < 0 || a->editor_index >= a->count) return false;
    tp_note *n = &a->items[a->editor_index];

    front_apply_color(a->front, sizeof a->front, tp_color_name(n->color));
    if (!write_note_file(n->path, a->front, a->body)) {
        a->save_failed = true;
        return false;
    }

    long long mt = 0;
    if (file_mtime(n->path, &mt)) n->mtime = mt;
    read_meta(n->path, n, true);
    a->dirty = false;
    a->save_failed = false;
    return true;
}

/* 在 notes 目录里新建一条空便签；成功时把完整路径写入 out，不在本窗口打开。 */
bool tp_create_note(tp_app *a, char *out, size_t cap) {
    if (!tp_ensure_dir(a->notes)) return false;
    time_t t = time(NULL);
    struct tm tmv;
    local_time(t, &tmv);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);

    char name[96];
    snprintf(name, sizeof name, "%s.md", stamp);
    char path[TP_PATH_CAP];
    snprintf(path, sizeof path, "%.400s/%.95s", a->notes, name);

    for (int i = 2; i < 100; i++) {
        long long mt = 0;
        if (!file_mtime(path, &mt)) break;
        snprintf(name, sizeof name, "%s-%d.md", stamp, i);
        snprintf(path, sizeof path, "%.400s/%.95s", a->notes, name);
    }

    /* 已经手动排过序时，新便签排在最前（比最小 order 还小），
     * 否则按默认的 mtime 倒序（新便签本来就在最前） */
    double first = 0;
    bool has_first = false;
    for (int i = 0; i < a->count; i++) {
        if (!a->items[i].has_order) continue;
        if (!has_first || a->items[i].order < first) { first = a->items[i].order; has_first = true; }
    }
    char front[64];
    if (has_first) snprintf(front, sizeof front, "---\ncolor: yellow\norder: %.0f\n---\n", first - 1);
    else snprintf(front, sizeof front, "---\ncolor: yellow\n---\n");

    if (!write_note_file(path, front, "")) return false;

    tp_store_reload(a);
    if (out && cap) snprintf(out, cap, "%s", path);
    return true;
}

bool tp_delete_note(tp_app *a, int index) {
    if (index < 0 || index >= a->count) return false;

    char src[TP_PATH_CAP], dst[TP_PATH_CAP], target[TP_PATH_CAP];
    snprintf(src, sizeof src, "%s", a->items[index].path);
    snprintf(dst, sizeof dst, "%.400s/%.95s", a->trash, a->items[index].name);
    unique_path(dst, target, sizeof target);

    if (rename(src, target) != 0) return false;

    /* 记下这次移动：5 秒内可以反向 rename 撤销（trash 里同名时 target 带时间戳） */
    snprintf(a->undo_src, sizeof a->undo_src, "%s", src);
    snprintf(a->undo_dst, sizeof a->undo_dst, "%s", target);
    a->undo_until = (double)time(NULL) + 5.0;

    if (a->editor_open && strcmp(a->items[index].name, a->editor_name) == 0)
        a->editor_open = false;
    a->dirty = false;
    tp_store_reload(a);
    return true;
}

bool tp_undo_delete(tp_app *a) {
    if (!a->undo_src[0] || !a->undo_dst[0]) return false;

    char name[96];
    const char *s1 = strrchr(a->undo_src, '/');
    const char *s2 = strrchr(a->undo_src, '\\');
    const char *base = s1 > s2 ? s1 : s2;
    snprintf(name, sizeof name, "%.95s", base ? base + 1 : a->undo_src);

    /* 原位被新文件占了就不覆盖，放弃撤销 */
    if (file_mtime(a->undo_src, NULL)) {
        a->undo_src[0] = 0;
        a->undo_dst[0] = 0;
        a->undo_until = 0;
        return false;
    }
    if (rename(a->undo_dst, a->undo_src) != 0) return false;

    a->undo_src[0] = 0;
    a->undo_dst[0] = 0;
    a->undo_until = 0;
    tp_store_reload(a);
    a->selected = tp_find_note(a, name);   /* 恢复后仍选着这一条 */
    return true;
}

/* 便签在 notes/ 与 notes/archive/ 之间搬动。 */
static bool move_note(tp_app *a, int index, const char *to_dir) {
    if (index < 0 || index >= a->count) return false;
    char src[TP_PATH_CAP], dst[TP_PATH_CAP], target[TP_PATH_CAP];
    snprintf(src, sizeof src, "%s", a->items[index].path);
    snprintf(dst, sizeof dst, "%.400s/%.95s", to_dir, a->items[index].name);
    if (strcmp(src, dst) == 0) return true;
    unique_path(dst, target, sizeof target);
    if (rename(src, target) != 0) return false;
    if (a->editor_open && strcmp(a->items[index].name, a->editor_name) == 0) a->editor_open = false;
    a->dirty = false;
    tp_store_reload(a);
    return true;
}

bool tp_archive_note(tp_app *a, int index, const char *cat) {
    if (index < 0 || index >= a->count) return false;
    /* 归档目录就是分类：先写进 front matter，取消归档后列表里仍按这个分类显示 */
    tp_set_category(a, index, cat);
    char dir[TP_PATH_CAP];
    if (cat && cat[0]) {
        char nm[TP_CAT_LEN];
        name_from_utf8(cat, nm, sizeof nm);   /* 目录名用系统编码，界面传的是 UTF-8 */
        snprintf(dir, sizeof dir, "%.400s/%s", a->archive, nm);
        tp_ensure_dir(dir);              /* 分类目录不存在就建（archive 本身也可能被删） */
    } else {
        snprintf(dir, sizeof dir, "%s", a->archive);
    }
    return move_note(a, index, dir);
}

bool tp_unarchive_note(tp_app *a, int index) { return move_note(a, index, a->notes); }

/* ---- 回收站 ---- */

static int count_md_dir(const char *dir) {
    int n = 0;
#ifdef _WIN32
    char pat[TP_PATH_CAP];
    snprintf(pat, sizeof pat, "%.400s/*.md", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) n++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            size_t nl = strlen(e->name);
            if (nl > 3 && strcmp(e->name + nl - 3, ".md") == 0) n++;
        }
        closedir(d);
    }
#endif
    return n;
}

/* 清掉撤销记录（删除目标已改变） */
static void clear_undo(tp_app *a) {
    a->undo_src[0] = 0;
    a->undo_dst[0] = 0;
    a->undo_until = 0;
}

/* 从回收站还回到 notes\；同名时加 -时间戳，不覆盖现有便签 */
bool tp_restore_note(tp_app *a, int index) {
    if (index < 0 || index >= a->count) return false;
    char src[TP_PATH_CAP], dst[TP_PATH_CAP], target[TP_PATH_CAP];
    snprintf(src, sizeof src, "%s", a->items[index].path);
    snprintf(dst, sizeof dst, "%.400s/%.95s", a->notes, a->items[index].name);
    unique_path(dst, target, sizeof target);
    if (rename(src, target) != 0) return false;
    clear_undo(a);                 /* 撤销目标已经改变 */
    a->selected = -1;
    tp_store_reload(a);
    return true;
}

/* 彻底删除一份回收站文件（不可恢复） */
bool tp_purge_note(tp_app *a, int index) {
    if (index < 0 || index >= a->count) return false;
    char path[TP_PATH_CAP];
    snprintf(path, sizeof path, "%s", a->items[index].path);
    if (remove(path) != 0) return false;
    if (strcmp(path, a->undo_dst) == 0) clear_undo(a);
    a->selected = -1;
    tp_store_reload(a);
    return true;
}

int tp_count_trash(tp_app *a) { return count_md_dir(a->trash); }

int tp_empty_trash(tp_app *a) {
    int n = 0;
    const char *dir = a->trash;
#ifdef _WIN32
    char pat[TP_PATH_CAP];
    snprintf(pat, sizeof pat, "%.400s/*.md", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            char p[TP_PATH_CAP];
            snprintf(p, sizeof p, "%.400s/%.95s", dir, fd.cFileName);
            if (remove(p) == 0) n++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            size_t nl = strlen(e->name);
            if (nl <= 3 || strcmp(e->name + nl - 3, ".md") != 0) continue;
            char p[TP_PATH_CAP];
            snprintf(p, sizeof p, "%.400s/%.95s", dir, e->name);
            if (remove(p) == 0) n++;
        }
        closedir(d);
    }
#endif
    clear_undo(a);
    a->selected = -1;
    tp_store_reload(a);
    return n;
}

int tp_count_category(tp_app *a, const char *cat) {
    char dir[TP_PATH_CAP];
    if (cat && cat[0]) {
        char nm[TP_CAT_LEN];
        name_from_utf8(cat, nm, sizeof nm);
        snprintf(dir, sizeof dir, "%.400s/%s", a->archive, nm);
    } else {
        snprintf(dir, sizeof dir, "%s", a->archive);
    }
    return count_md_dir(dir);
}

int tp_count_archived(tp_app *a) {
    int n = tp_count_category(a, "");        /* 未分类 */
    for (int c = 0; c < a->cat_count; c++) n += tp_count_category(a, a->cats[c]);
    return n;
}

bool tp_set_color(tp_app *a, int index, int color) {
    if (index < 0 || index >= a->count) return false;
    if (color < 0 || color >= TP_COLOR_COUNT) return false;

    tp_note *n = &a->items[index];
    n->color = color;

    if (a->editor_open && index == a->editor_index) {
        front_apply_color(a->front, sizeof a->front, tp_color_name(color));
        return tp_save_body(a);
    }

    size_t len = 0;
    char *buf = read_file(n->path, &len);
    if (!buf) return false;

    size_t fl = 0;
    int old = 0;
    size_t off = parse_front(buf, len, &old, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, &fl);

    char front[TP_FRONT_CAP];
    if (fl > 0 && fl < sizeof front) {
        memcpy(front, buf, fl);
        front[fl] = 0;
    } else {
        front[0] = 0;
    }
    front_apply_color(front, sizeof front, tp_color_name(color));
    bool ok = write_note_file(n->path, front, buf + off);
    free(buf);
    return ok;
}

/* front matter 里增删一行 `key: true`（保持其它行不变）。key = "pinned" / "ontop"。 */
static void front_apply_flag(char *front, size_t cap, const char *key, bool on) {
    size_t kl = strlen(key);
    char line[64];
    int ll = snprintf(line, sizeof line, "%s: true\n", key);
    if (!front[0]) {
        snprintf(front, cap, on ? "---\ncolor: yellow\n%s: true\n---\n" : "---\ncolor: yellow\n---\n", key);
        return;
    }
    char out[TP_FRONT_CAP];
    size_t o = 0;
    bool had = false;
    const char *p = front;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        size_t ln = len;
        while (ln && (p[ln - 1] == '\n' || p[ln - 1] == '\r')) ln--;
        if (ln > kl && strncmp(p, key, kl) == 0 && p[kl] == ':') {
            had = true;
            if (on && ll > 0 && o + (size_t)ll < sizeof out) {
                memcpy(out + o, line, (size_t)ll);
                o += (size_t)ll;
            }
        } else if (o + len < sizeof out) {
            memcpy(out + o, p, len);
            o += len;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[o] = 0;
    if (!had && on) {   /* 新加一行，放在开头的 --- 之后 */
        const char *nl = strchr(out, '\n');
        if (nl) {
            snprintf(front, cap, "%.*s%s%s", (int)(nl - out + 1), out, line, nl + 1);
            return;
        }
    }
    snprintf(front, cap, "%s", out);
}

/* front matter 里写一行 `key: value`；value <= 0 时删掉这一行（其它行原样保留）。 */
static void front_apply_kv(char *front, size_t cap, const char *key, int value) {
    size_t kl = strlen(key);
    char line[64];
    int ll = snprintf(line, sizeof line, "%s: %d\n", key, value);
    if (!front[0]) {
        if (value <= 0) return;
        snprintf(front, cap, "---\ncolor: yellow\n%s---\n", line);
        return;
    }
    char out[TP_FRONT_CAP];
    size_t o = 0;
    bool had = false;
    const char *p = front;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        size_t ln = len;
        while (ln && (p[ln - 1] == '\n' || p[ln - 1] == '\r')) ln--;
        if (ln > kl && strncmp(p, key, kl) == 0 && p[kl] == ':') {
            had = true;
            if (value > 0 && ll > 0 && o + (size_t)ll < sizeof out) {
                memcpy(out + o, line, (size_t)ll);
                o += (size_t)ll;
            }
        } else if (o + len < sizeof out) {
            memcpy(out + o, p, len);
            o += len;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[o] = 0;
    if (!had && value > 0) {   /* 新加一行，放在开头 --- 之后 */
        const char *nl = strchr(out, '\n');
        if (nl) {
            snprintf(front, cap, "%.*s%s%s", (int)(nl - out + 1), out, line, nl + 1);
            return;
        }
    }
    snprintf(front, cap, "%s", out);
}

/* front matter 里写一行 `key: value`（字符串）；value 为空时删掉这一行。
 * 用于 category:，其它行原样保留。 */
static void front_apply_str(char *front, size_t cap, const char *key, const char *value) {
    size_t kl = strlen(key);
    char line[TP_CAT_LEN + 32];
    int ll = 0;
    if (value && value[0]) ll = snprintf(line, sizeof line, "%s: %s\n", key, value);
    if (!front[0]) {
        if (ll > 0) snprintf(front, cap, "---\ncolor: yellow\n%s---\n", line);
        return;
    }
    char out[TP_FRONT_CAP];
    size_t o = 0;
    bool had = false;
    const char *p = front;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        size_t ln = len;
        while (ln && (p[ln - 1] == '\n' || p[ln - 1] == '\r')) ln--;
        if (ln > kl && strncmp(p, key, kl) == 0 && p[kl] == ':') {
            had = true;
            if (ll > 0 && o + (size_t)ll < sizeof out) {
                memcpy(out + o, line, (size_t)ll);
                o += (size_t)ll;
            }
        } else if (o + len < sizeof out) {
            memcpy(out + o, p, len);
            o += len;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[o] = 0;
    if (!had && ll > 0) {   /* 新加一行，放在开头的 --- 之后 */
        const char *nl = strchr(out, '\n');
        if (nl) {
            snprintf(front, cap, "%.*s%s%s", (int)(nl - out + 1), out, line, nl + 1);
            return;
        }
    }
    snprintf(front, cap, "%s", out);
}

/* 分类：写在 front matter 的 category: 一行；空字符串 = 未分类（删掉那一行） */
bool tp_set_category(tp_app *a, int index, const char *cat) {
    if (index < 0 || index >= a->count) return false;
    tp_note *n = &a->items[index];

    const char *src = cat ? cat : "";
    while (*src == ' ' || *src == '\t') src++;
    char v[TP_CAT_LEN];
    copy_trim(v, sizeof v, src, strcspn(src, "\r\n"));
    if (strcmp(v, n->cat) == 0) return true;
    snprintf(n->cat, sizeof n->cat, "%s", v);

    if (a->editor_open && index == a->editor_index) {
        front_apply_str(a->front, sizeof a->front, "category", n->cat);
        return tp_save_body(a);      /* 立即落盘，重开后仍生效 */
    }

    size_t len = 0;
    char *buf = read_file(n->path, &len);
    if (!buf) return false;
    size_t fl = 0;
    int old = 0;
    size_t off = parse_front(buf, len, &old, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, &fl);
    char front[TP_FRONT_CAP];
    if (fl > 0 && fl < sizeof front) {
        memcpy(front, buf, fl);
        front[fl] = 0;
    } else {
        front[0] = 0;
    }
    front_apply_str(front, sizeof front, "category", n->cat);
    bool ok = write_note_file(n->path, front, buf + off);
    free(buf);
    return ok;
}

/* 窗口透明度：1..99 写进 front matter，>=100 就把那行删掉（等于默认不透明） */
bool tp_set_opacity(tp_app *a, int index, int pct) {
    if (index < 0 || index >= a->count) return false;
    if (pct > 100) pct = 100;
    if (pct < 0) pct = 0;
    tp_note *n = &a->items[index];
    n->opacity = pct >= 100 ? 0 : pct;

    if (a->editor_open && index == a->editor_index) {
        front_apply_kv(a->front, sizeof a->front, "opacity", n->opacity);
        return tp_save_body(a);      /* 立即落盘，重开后仍生效 */
    }

    size_t len = 0;
    char *buf = read_file(n->path, &len);
    if (!buf) return false;
    size_t fl = 0;
    int old = 0;
    size_t off = parse_front(buf, len, &old, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, &fl);
    char front[TP_FRONT_CAP];
    if (fl > 0 && fl < sizeof front) {
        memcpy(front, buf, fl);
        front[fl] = 0;
    } else {
        front[0] = 0;
    }
    front_apply_kv(front, sizeof front, "opacity", n->opacity);
    bool ok = write_note_file(n->path, front, buf + off);
    free(buf);
    return ok;
}

/* 写一个 front matter 标记：pinned（列表排序）/ ontop（窗口钉住）/ sticker（桌面贴纸） */
static bool set_note_flag(tp_app *a, int index, const char *key, bool on) {
    if (index < 0 || index >= a->count) return false;
    tp_note *n = &a->items[index];
    if (strcmp(key, "ontop") == 0) n->ontop = on;
    else if (strcmp(key, "sticker") == 0) n->sticker = on;
    else n->pinned = on;

    if (a->editor_open && index == a->editor_index) {
        front_apply_flag(a->front, sizeof a->front, key, on);
        return tp_save_body(a);      /* 立即落盘，重开后仍生效 */
    }

    size_t len = 0;
    char *buf = read_file(n->path, &len);
    if (!buf) return false;
    size_t fl = 0;
    int old = 0;
    size_t off = parse_front(buf, len, &old, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, &fl);
    char front[TP_FRONT_CAP];
    if (fl > 0 && fl < sizeof front) {
        memcpy(front, buf, fl);
        front[fl] = 0;
    } else {
        front[0] = 0;
    }
    front_apply_flag(front, sizeof front, key, on);
    bool ok = write_note_file(n->path, front, buf + off);
    free(buf);
    return ok;
}

/* 列表里的“置顶”：只是排序，排到列表最前 */
bool tp_set_pinned(tp_app *a, int index, bool pinned) {
    return set_note_flag(a, index, "pinned", pinned);
}

/* 手动排序（拖拽重排）：seq[] 是便签的新显示顺序（items 下标），
 * 按 1..count 把位置写进每条便签 front matter 的 order:。
 * 只改 order 一行，正文与其它标记原样保留。 */
bool tp_apply_order(tp_app *a, const int *seq, int count) {
    if (!seq) return false;
    bool ok = true;
    for (int k = 0; k < count; k++) {
        int index = seq[k];
        if (index < 0 || index >= a->count) continue;
        tp_note *n = &a->items[index];
        char val[16];
        snprintf(val, sizeof val, "%d", k + 1);

        size_t len = 0;
        char *buf = read_file(n->path, &len);
        if (!buf) { ok = false; continue; }
        size_t fl = 0;
        int old = 0;
        size_t off = parse_front(buf, len, &old, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, &fl);
        char front[TP_FRONT_CAP];
        if (fl > 0 && fl < sizeof front) {
            memcpy(front, buf, fl);
            front[fl] = 0;
        } else {
            front[0] = 0;
        }
        front_apply_str(front, sizeof front, "order", val);
        if (write_note_file(n->path, front, buf + off)) {
            n->order = (double)(k + 1);
            n->has_order = true;
        } else {
            ok = false;
        }
        free(buf);
    }
    return ok;
}

/* 便签窗口的“钉住”：窗口总在最上层，与列表排序无关 */
bool tp_set_ontop(tp_app *a, int index, bool ontop) {
    bool ok = set_note_flag(a, index, "ontop", ontop);
    a->ontop = ontop;
    return ok;
}

/* 桌面贴纸形态：无标题栏 + 半透明 + 不抢焦点，状态存 front matter */
bool tp_set_sticker(tp_app *a, int index, bool on) {
    return set_note_flag(a, index, "sticker", on);
}

static bool contains_ci(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    if (!nl) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nl) return true;
    }
    return false;
}

bool tp_note_matches(const tp_note *n, const char *q) {
    if (!q || !q[0]) return true;
    char hay[TP_TITLE_CAP + TP_PREV_CAP + 2];
    snprintf(hay, sizeof hay, "%s %s", n->title, n->preview);
    return contains_ci(hay, q);
}

bool tp_note_has_tag(const tp_note *n, const char *tag) {
    if (!n || !tag || !tag[0]) return false;
    for (int i = 0; i < n->tag_count; i++)
        if (tag_same(n->tags[i], tag)) return true;
    return false;
}

void tp_format_date(long long mtime, char *out, size_t cap) {
    time_t t = (time_t)mtime;
    struct tm tmv;
    local_time(t, &tmv);
    strftime(out, cap, "%m-%d %H:%M", &tmv);
}

/* 标题行：第一个有内容的行（1 基）；全是空行时返回 1。 */
int tp_title_line(const char *body) {
    if (!body) return 1;
    int line = 1;
    const char *p = body;
    for (;;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        size_t i = 0;
        while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r')) i++;
        if (i < n) return line;
        if (!e) return 1;
        p = e + 1;
        line++;
    }
}

/* 在 line_no 行的末尾插一行 "☐ "，返回新光标（力方框后一格）。 */
bool tp_add_task_after(char *buf, size_t cap, int line_no, int *caret) {
    if (!buf || line_no < 1) return false;
    size_t len = strlen(buf);
    size_t pos = 0;
    for (int i = 1; i < line_no; i++) {
        const char *nl = strchr(buf + pos, '\n');
        if (!nl) { pos = len; break; }
        pos = (size_t)(nl - buf) + 1;
    }
    if (pos <= len) {
        const char *nl = strchr(buf + pos, '\n');
        pos = nl ? (size_t)(nl - buf) : len;
    }
    int c2 = 0;
    if (!tp_insert_text(buf, cap, (int)pos, "\n\xE2\x98\x90 ", &c2)) return false;
    if (caret) *caret = c2;
    return true;
}

/* 行首一个方框：☐ ↔ ☑，或 - [ ] ↔ - [x]；普通行插入 "☐ "。
 * *caret（可选）拿到插入方框后光标应到的新偏移（行首 + 4），切换时不变。 */
bool tp_toggle_box_line(char *buf, int line_no, int *caret) {
    if (caret) *caret = -1;
    if (!buf || line_no < 1) return false;

    char *p = buf;
    for (int i = 1; i < line_no; i++) {
        char *nl = strchr(p, '\n');
        if (!nl) return false;
        p = nl + 1;
    }

    char *e = strchr(p, '\n');
    size_t len = e ? (size_t)(e - p) : strlen(p);
    size_t off = 0;
    while (off < len && (p[off] == ' ' || p[off] == '\t')) off++;

    if (off + 3 <= len && memcmp(p + off, "\xE2\x98\x90", 3) == 0) {
        memcpy(p + off, "\xE2\x98\x91", 3);
        return true;
    }
    if (off + 3 <= len && memcmp(p + off, "\xE2\x98\x91", 3) == 0) {
        memcpy(p + off, "\xE2\x98\x90", 3);
        return true;
    }
    if (off + 5 <= len && memcmp(p + off, "- [ ]", 5) == 0) {
        p[off + 3] = 'x';
        return true;
    }
    if (off + 5 <= len && memcmp(p + off, "- [x]", 5) == 0) {
        p[off + 3] = ' ';
        return true;
    }

    /* 插入新方框：丢掉行首空白，标记放到行首，后面留一格 */
    size_t rest = strlen(p + off);
    if (strlen(buf) + 4 >= TP_BODY_CAP) return false;
    memmove(p + 4, p + off, rest + 1);
    memcpy(p, "\xE2\x98\x90 ", 4);
    if (caret) *caret = (int)(p - buf) + 4;
    return true;
}

#define SYM_BOX    "\xE2\x98\x90"
#define SYM_DONE   "\xE2\x98\x91"
#define SYM_CANCEL "\xE2\x9C\x98"

/* 定位第 line_no 行（1 基），返回行首指针与内容长度（不含换行）。 */
static char *buf_line(char *buf, int line_no, size_t *len) {
    if (!buf || line_no < 1) return NULL;
    char *p = buf;
    for (int i = 1; i < line_no; i++) {
        char *nl = strchr(p, '\n');
        if (!nl) return NULL;
        p = nl + 1;
    }
    char *e = strchr(p, '\n');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    while (n && p[n - 1] == '\r') n--;
    *len = n;
    return p;
}

static bool insert_text(char *buf, char *at, const char *s, size_t n) {
    if (strlen(buf) + n >= TP_BODY_CAP) return false;
    memmove(at + n, at, strlen(at) + 1);
    memcpy(at, s, n);
    return true;
}

static bool drop_field(char *buf, char *p, size_t *len, const char *name) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i + nlen < *len; i++) {
        if (memcmp(p + i, name, nlen) != 0) continue;
        char *close = memchr(p + i, ')', *len - i);
        if (!close) return false;
        char *from = p + i;
        if (from > p && from[-1] == ' ') from--;
        size_t n = (size_t)(close + 1 - from);
        memmove(from, from + n, strlen(from + n) + 1);
        *len -= n;
        return true;
    }
    return false;
}

static bool put_field(char *buf, char *p, size_t *len, const char *name) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i + nlen <= *len; i++)
        if (memcmp(p + i, name, nlen) == 0) return false;

    time_t t = time(NULL);
    struct tm tmv;
    local_time(t, &tmv);
    char stamp[64];
    snprintf(stamp, sizeof stamp, " %s%04d-%02d-%02dT%02d:%02d:%02d)", name,
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return insert_text(buf, p + *len, stamp, strlen(stamp));
}

/* 追加一个 “@name(value)” 字段（不带时间戳），已存在则不动 */
static bool put_field_text(char *buf, char *p, size_t *len, const char *name, const char *value) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i + nlen <= *len; i++)
        if (memcmp(p + i, name, nlen) == 0) return false;

    char tag[96];
    snprintf(tag, sizeof tag, " %s%s)", name, value);
    return insert_text(buf, p + *len, tag, strlen(tag));
}

/* 秒数 → "45s" / "30m" / "1h30m" / "2d3h"（与 @est 写法一致） */
void tp_format_duration(long long secs, char *out, size_t cap) {
    if (!out || cap < 2) return;
    out[0] = 0;
    if (secs < 0) secs = 0;
    long long d = secs / 86400, h = secs % 86400 / 3600, m = secs % 3600 / 60, s = secs % 60;
    if (d > 0) snprintf(out, cap, "%lldd%lldh", d, h);
    else if (h > 0) {
        if (m) snprintf(out, cap, "%lldh%02lldm", h, m);
        else snprintf(out, cap, "%lldh", h);
    } else if (m > 0) snprintf(out, cap, "%lldm", m);
    else snprintf(out, cap, "%llds", s);
}

/* 行首任务符号的状态：没有方框 = LINE_NONE（普通行） */
enum { LINE_NONE = 0, LINE_OPEN, LINE_DONE, LINE_CANCEL };

static int line_task_state(const char *p, size_t len) {
    size_t off = 0;
    while (off < len && (p[off] == ' ' || p[off] == '\t')) off++;
    if (off + 3 <= len) {
        if (!memcmp(p + off, SYM_BOX, 3)) return LINE_OPEN;
        if (!memcmp(p + off, SYM_DONE, 3)) return LINE_DONE;
        if (!memcmp(p + off, SYM_CANCEL, 3)) return LINE_CANCEL;
    }
    if (off + 5 <= len) {
        if (!memcmp(p + off, "- [ ]", 5)) return LINE_OPEN;
        if (!memcmp(p + off, "- [x]", 5)) return LINE_DONE;
        if (!memcmp(p + off, "- [-]", 5)) return LINE_CANCEL;
    }
    return LINE_NONE;
}

/* 把第 line_no 行改成 state 对应的方框；普通行先插一个 ☐（与 Ctrl+Enter 一致，丢掉行首空白）。
 * md 行保持 "- [ ]" 风格，符号行写 ☐/☑/✘。 */
static bool line_set_state(char *buf, int line_no, int state) {
    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    size_t off = 0;
    while (off < len && (p[off] == ' ' || p[off] == '\t')) off++;

    if (line_task_state(p, len) == LINE_NONE) {
        if (state == LINE_NONE) return true;
        if (strlen(buf) + 4 >= TP_BODY_CAP) return false;
        const char *sym = state == LINE_DONE ? SYM_DONE " "
                        : state == LINE_CANCEL ? SYM_CANCEL " " : SYM_BOX " ";
        size_t rest = strlen(p + off);
        memmove(p + 4, p + off, rest + 1);
        memcpy(p, sym, 4);
        return true;
    }

    char md = state == LINE_DONE ? 'x' : state == LINE_CANCEL ? '-' : ' ';
    const char *sym = state == LINE_DONE ? SYM_DONE
                    : state == LINE_CANCEL ? SYM_CANCEL : SYM_BOX;
    if (off + 5 <= len && p[off] == '-' && p[off + 1] == ' ') {
        char box[5] = { '-', ' ', '[', md, ']' };
        memcpy(p + off, box, 5);
    } else {
        memcpy(p + off, sym, 3);
    }
    return true;
}

/* 把第 line_no 行的 @started 结算成 @took(用时)：没有 @started 就什么都不做。
 * took 非空时把 "1h30m" 这样的文本抄出去（给底栏提示用）。 */
static bool settle_started(char *buf, int line_no, char *took, size_t cap) {
    if (took && cap) took[0] = 0;
    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    time_t st = 0;
    if (!line_stamp(p, len, "@started(", &st)) return false;

    long long secs = (long long)time(NULL) - (long long)st;
    if (secs < 0) secs = 0;
    char dur[32];
    tp_format_duration(secs, dur, sizeof dur);
    if (took && cap) snprintf(took, cap, "%s", dur);

    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@started(");
    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@took(");          /* 只留这一次的用时 */
    p = buf_line(buf, line_no, &len);
    put_field_text(buf, p, &len, "@took(", dur);
    return true;
}

/* Alt+D：完成 ⇄ 未完成。完成时停掉计时，并把用时记成 @took。 */
bool tp_toggle_done_line_took(char *buf, int line_no, char *took, size_t cap) {
    if (took && cap) took[0] = 0;
    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    bool was_done = line_task_state(p, len) == LINE_DONE;

    if (!line_set_state(buf, line_no, was_done ? LINE_OPEN : LINE_DONE)) return false;

    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@done(");
    if (was_done) return true;               /* 恢复未完成：@took 留着当记录 */

    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@cancelled(");
    settle_started(buf, line_no, took, cap); /* 完成即停止计时，并记下用时 */
    p = buf_line(buf, line_no, &len);
    return put_field(buf, p, &len, "@done(");
}

bool tp_toggle_done_line(char *buf, int line_no) {
    return tp_toggle_done_line_took(buf, line_no, NULL, 0);
}

/* 第 line_no 行已有的 @took(用时)，没有返回 false */
bool tp_line_took(const char *body, int line_no, char *out, size_t cap) {
    if (!body || !out || cap < 2) return false;
    out[0] = 0;
    size_t len = 0;
    char *p = buf_line((char *)body, line_no, &len);
    if (!p) return false;
    for (size_t i = 0; i + 6 <= len; i++) {
        if (memcmp(p + i, "@took(", 6) != 0) continue;
        const char *s = p + i + 6;
        const char *e = memchr(s, ')', len - (i + 6));
        if (!e || e == s) return false;
        snprintf(out, cap, "%.*s", (int)(e - s), s);
        return true;
    }
    return false;
}

/* Alt+C：取消 ⇄ 恢复。取消时同样停掉计时并记录用时。 */
bool tp_toggle_cancelled_line(char *buf, int line_no) {
    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    bool was_cancel = line_task_state(p, len) == LINE_CANCEL;

    if (!line_set_state(buf, line_no, was_cancel ? LINE_OPEN : LINE_CANCEL)) return false;

    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@cancelled(");
    if (was_cancel) return true;

    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@done(");
    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@started(");  /* 取消只停表… */
    p = buf_line(buf, line_no, &len);
    drop_field(buf, p, &len, "@took(");      /* …不留用时（用时只属于完成） */
    p = buf_line(buf, line_no, &len);
    return put_field(buf, p, &len, "@cancelled(");
}

/* Alt+S：开始 / 停止计时。已完成 / 已取消的行先重新打开（☐）并清掉旧标记与用时，
 * 然后开始计时——取消后想接着做就走这个键。 */
bool tp_toggle_started_line(char *buf, int line_no) {
    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    int state = line_task_state(p, len);
    if (state == LINE_DONE || state == LINE_CANCEL) {
        if (!line_set_state(buf, line_no, LINE_OPEN)) return false;
        p = buf_line(buf, line_no, &len);
        drop_field(buf, p, &len, "@done(");
        p = buf_line(buf, line_no, &len);
        drop_field(buf, p, &len, "@cancelled(");
        p = buf_line(buf, line_no, &len);
        drop_field(buf, p, &len, "@took(");
        p = buf_line(buf, line_no, &len);
        drop_field(buf, p, &len, "@started(");
        p = buf_line(buf, line_no, &len);
        return put_field(buf, p, &len, "@started(");
    }

    if (!line_set_state(buf, line_no, LINE_OPEN)) return false;

    p = buf_line(buf, line_no, &len);
    if (drop_field(buf, p, &len, "@started(")) return true;
    p = buf_line(buf, line_no, &len);
    return put_field(buf, p, &len, "@started(");
}

int tp_archive_done(char *buf, size_t cap) {
    static char out[TP_BODY_CAP];
    static char moved[TP_BODY_CAP];
    size_t total = strlen(buf);

    size_t arch_off = total;
    for (char *q = buf; q < buf + total;) {
        char *e = strchr(q, '\n');
        size_t n = e ? (size_t)(e - q) : strlen(q);
        size_t off = 0;
        while (off < n && (q[off] == ' ' || q[off] == '\t')) off++;
        if (n - off >= 10 && !memcmp(q + off, "## Archive", 10)) arch_off = (size_t)(q - buf);
        if (!e) break;
        q = e + 1;
    }

    size_t o = 0, m = 0;
    int count = 0;
    for (char *q = buf; q < buf + arch_off;) {
        char *e = strchr(q, '\n');
        size_t n = e ? (size_t)(e - q + 1) : (size_t)(buf + arch_off - q);
        size_t cl = n;
        while (cl && (q[cl - 1] == '\n' || q[cl - 1] == '\r')) cl--;
        size_t off = 0;
        while (off < cl && (q[off] == ' ' || q[off] == '\t')) off++;

        bool done = (cl - off >= 5 && !memcmp(q + off, "- [x]", 5)) ||
                    (cl - off >= 3 && !memcmp(q + off, SYM_DONE, 3));
        if (done) {
            if (m + n < sizeof moved) { memcpy(moved + m, q, n); m += n; }
            count++;
        } else if (o + n < sizeof out) {
            memcpy(out + o, q, n);
            o += n;
        }
        if (!e) break;
        q = e + 1;
    }

    if (arch_off == total) {
        const char *hdr = "\n## Archive\n";
        if (o + strlen(hdr) < sizeof out) { memcpy(out + o, hdr, strlen(hdr)); o += strlen(hdr); }
    } else {
        size_t rest = total - arch_off;
        if (o + rest < sizeof out) { memcpy(out + o, buf + arch_off, rest); o += rest; }
    }
    if (o + m < sizeof out) { memcpy(out + o, moved, m); o += m; }
    out[o] = 0;
    if (o + 1 > cap) return -1;
    memcpy(buf, out, o + 1);
    return count;
}

bool tp_timing_get(const char *body, tp_timing *t) {
    if (!t) return false;
    memset(t, 0, sizeof *t);
    if (!body) return false;

    const char *p = strstr(body, "@started(");
    if (!p) return false;
    time_t start = 0;
    if (!line_stamp(p, strlen(p), "@started(", &start)) return false;

    long long secs = (long long)time(NULL) - (long long)start;
    if (secs < 0) secs = 0;
    t->active = true;
    t->elapsed_sec = secs > 2147483647LL ? 2147483647 : (int)secs;

    /* 预计耗时取同一行（@started 所在行）的 @est */
    const char *eol = strchr(p, '\n');
    size_t ll = eol ? (size_t)(eol - p) : strlen(p);
    int est = line_est_min(p, ll);
    if (est > 0) {
        t->has_est = true;
        t->est_min = est;
        t->eta_sec = (long long)start + (long long)est * 60;
        t->over = secs > (long long)est * 60;
    }
    return true;
}

bool tp_started_elapsed(const char *body, char *out, size_t cap) {
    tp_timing tm;
    if (!tp_timing_get(body, &tm)) return false;
    long long s = tm.elapsed_sec;
    snprintf(out, cap, "\xE2\x8F\xB1 %02lld:%02lld:%02lld",
             s / 3600, (s / 60) % 60, s % 60);
    return true;
}

/* ---- Markdown 快捷键 ---- */

static int mark_line_start(const char *buf, int pos) {
    while (pos > 0 && buf[pos - 1] != '\n') pos--;
    return pos;
}

static int mark_line_end(const char *buf, int pos, size_t len) {
    while (pos < (int)len && buf[pos] != '\n') pos++;
    return pos;
}

bool tp_wrap_selection(char *buf, size_t cap, int cursor, int anchor, const char *open, const char *close,
                       int *caret) {
    if (!buf || !open || !close) return false;
    size_t len = strlen(buf);
    int a = anchor < cursor ? anchor : cursor;
    int b = anchor < cursor ? cursor : anchor;
    if (a < 0) a = 0;
    if (b > (int)len) b = (int)len;
    size_t ol = strlen(open), cl = strlen(close);
    if (len + ol + cl + 1 > cap) return false;

    memmove(buf + b + ol + cl, buf + b, len - (size_t)b + 1);   /* 尾段右移 */
    memmove(buf + a + ol, buf + a, (size_t)(b - a));            /* 选中的文字右移 */
    memcpy(buf + a, open, ol);
    memcpy(buf + b + ol, close, cl);
    if (caret) *caret = b + (int)ol;                             /* 无选区时落在标记中间 */
    return true;
}

bool tp_toggle_line_prefix(char *buf, size_t cap, int cursor, int anchor, const char *prefix, int *caret) {
    if (!buf || !prefix || !*prefix) return false;
    size_t len = strlen(buf);
    int a = anchor < cursor ? anchor : cursor;
    int b = anchor < cursor ? cursor : anchor;
    if (a < 0) a = 0;
    if (b > (int)len) b = (int)len;
    int start = mark_line_start(buf, a);
    int end = mark_line_end(buf, b, len);
    size_t pl = strlen(prefix);

    int starts[512];
    int n = 0;
    for (int p = start;;) {
        int e = mark_line_end(buf, p, len);
        if (e > p && n < 512) starts[n++] = p;   /* 空行不加前缀 */
        if (e >= end) break;
        p = e + 1;
    }
    if (!n) {   /* 全空行：也给当前行加上 */
        starts[n++] = start;
        if (len + pl + 1 > cap) return false;
        memmove(buf + start + pl, buf + start, len - (size_t)start + 1);
        memcpy(buf + start, prefix, pl);
        if (caret) *caret = start + (int)pl;
        return true;
    }

    bool all = true;
    for (int i = 0; i < n; i++) {
        int s = starts[i];
        int e = mark_line_end(buf, s, len);
        if ((size_t)(e - s) < pl || memcmp(buf + s, prefix, pl) != 0) {
            all = false;
            break;
        }
    }

    if (all) {   /* 去掉前缀：从后往前删 */
        for (int i = n - 1; i >= 0; i--) {
            int s = starts[i];
            memmove(buf + s, buf + s + pl, len - (size_t)(s + pl) + 1);
            len -= pl;
        }
        if (caret) *caret = end - (int)(pl * (size_t)n);
    } else {     /* 加上前缀：从后往前插 */
        if (len + pl * (size_t)n + 1 > cap) return false;
        for (int i = n - 1; i >= 0; i--) {
            int s = starts[i];
            memmove(buf + s + pl, buf + s, len - (size_t)s + 1);
            memcpy(buf + s, prefix, pl);
            len += pl;
        }
        if (caret) *caret = end + (int)(pl * (size_t)n);
    }
    return true;
}

/* 在 pos 处插入文本，*caret 返回插入后的光标偏移。 */
bool tp_insert_text(char *buf, size_t cap, int pos, const char *text, int *caret) {
    if (!buf || !text) return false;
    size_t len = strlen(buf), n = strlen(text);
    if (pos < 0) pos = 0;
    if ((size_t)pos > len) pos = (int)len;
    if (len + n + 1 > cap) return false;
    memmove(buf + pos + n, buf + pos, len - (size_t)pos + 1);
    memcpy(buf + pos, text, n);
    if (caret) *caret = pos + (int)n;
    return true;
}

/* Alt+E：当前行 @est 循环 15m → 30m → 1h → 2h → 删除；自定义值回到 15m。
 * 普通行先补成 ☐ 任务（预计时间只对任务有意义）。 */
bool tp_cycle_est(char *buf, size_t cap, int line_no, int *caret) {
    if (caret) *caret = -1;
    if (!buf) return false;

    size_t len = 0;
    char *p = buf_line(buf, line_no, &len);
    if (!p) return false;
    if (line_task_state(p, len) == LINE_NONE) {
        if (!line_set_state(buf, line_no, LINE_OPEN)) return false;
        len = 0;
        p = buf_line(buf, line_no, &len);
        if (!p) return false;
    }

    int cur = line_est_min(p, len);
    int next;
    if (cur == 0) next = 15;
    else if (cur == 15) next = 30;
    else if (cur == 30) next = 60;
    else if (cur == 60) next = 120;
    else if (cur == 120) next = 0;
    else next = 15;                 /* 手写的其它值：从头开始 */

    if (cur > 0 && !drop_field(buf, p, &len, "@est(")) return false;
    if (next > 0) {
        len = 0;
        p = buf_line(buf, line_no, &len);
        if (!p) return false;
        const char *lbl = next == 15 ? "15m" : next == 30 ? "30m" : next == 60 ? "1h" : "2h";
        char tag[24];
        int n = snprintf(tag, sizeof tag, "%s@est(%s)", len ? " " : "", lbl);
        if (n < 0) return false;
        if (!insert_text(buf, p + len, tag, (size_t)n)) return false;
    }
    return true;
}
