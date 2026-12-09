/* 窗口位置/大小的记忆：每个窗口一个 ini 文件，放在 <root>/state/windows/。
 *
 * 位置用 CUI 的 cui_window_placement：x/y 是内容左上角的桌面坐标，
 * width/height 是逻辑点（不是物理像素），最大化的状态也一起存。
 * 不写进便签 md —— 便签文件只放内容与 front matter。
 *
 * 文件按窗口 key 分开（列表 = "list"，便签 = "note-<文件名>"），
 * 这样列表进程与多个便签进程同时退出也不会互相覆盖。
 */
#include "app.h"

#include <stdio.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* 文件名：保留字母数字与 -_，其余换成 _，再接 key 的 FNV 哈希避免碰撞 */
static void key_slug(const char *key, char *out, size_t cap) {
    size_t o = 0;
    for (const char *p = key; *p && o + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        out[o++] = ok ? (char)c : '_';
    }
    out[o] = 0;
    if (!o) snprintf(out, cap, "window");
}

static void state_path(char *out, size_t cap, const char *root, const char *key) {
    char slug[48];
    key_slug(key, slug, sizeof slug);
    unsigned h = 2166136261u;
    for (const char *p = key; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    snprintf(out, cap, "%.380s/state/windows/%s-%08X.ini", root, slug, h);
}

static void ensure_parent_dirs(const char *root) {
    char d2[TP_PATH_CAP];
    snprintf(d2, sizeof d2, "%.400s/state/windows", root);
    tp_ensure_dir(d2);
}

bool tp_window_placement_load(const char *root, const char *key, cui_window_placement *out) {
    if (!root || !root[0] || !key || !out) return false;

    char path[TP_PATH_CAP];
    state_path(path, sizeof path, root, key);

    FILE *f = fopen(path, "rb");
    if (!f) return false;

    int x = 0, y = 0, w = 0, h = 0, maximized = 0;
    unsigned got = 0;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "x=%d", &v) == 1) { x = v; got |= 1u; }
        else if (sscanf(line, "y=%d", &v) == 1) { y = v; got |= 2u; }
        else if (sscanf(line, "w=%d", &v) == 1) { w = v; got |= 4u; }
        else if (sscanf(line, "h=%d", &v) == 1) { h = v; got |= 8u; }
        else if (sscanf(line, "max=%d", &v) == 1) { maximized = v; got |= 16u; }
    }
    fclose(f);

    if ((got & 15u) != 15u) return false;          /* 缺字段按没有处理 */
    if (w < 200 || h < 150 || w > 10000 || h > 10000) return false;

    out->x = x;
    out->y = y;
    out->width = w;
    out->height = h;
    out->state = maximized ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
    out->has_position = true;
    return true;
}

/* 图片窗口的「钉住」：单独一份状态，跟着窗口 key 走不划算（图片窗口共用一个 key） */
bool tp_image_ontop_load(const char *root) {
    if (!root || !root[0]) return false;
    char path[TP_PATH_CAP];
    snprintf(path, sizeof path, "%.400s/state/image.ini", root);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    int v = 0;
    char line[64];
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "ontop=%d", &v) == 1) break;
    fclose(f);
    return v != 0;
}

void tp_image_ontop_save(const char *root, bool on) {
    if (!root || !root[0]) return;
    char dir[TP_PATH_CAP], path[TP_PATH_CAP];
    snprintf(dir, sizeof dir, "%.400s/state", root);
    tp_ensure_dir(dir);
    snprintf(path, sizeof path, "%.400s/state/image.ini", root);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "ontop=%d\n", on ? 1 : 0);
    fclose(f);
}

bool tp_window_placement_save(const char *root, const char *key, const cui_window_placement *p) {
    if (!root || !root[0] || !key || !p) return false;
    if (p->width < 100 || p->height < 100) return false;   /* 异常值不落盘 */

    ensure_parent_dirs(root);

    char path[TP_PATH_CAP];
    state_path(path, sizeof path, root, key);

    FILE *f = fopen(path, "wb");
    if (!f) return false;
    int ok = fprintf(f, "x=%d\ny=%d\nw=%d\nh=%d\nmax=%d\n", p->x, p->y, p->width, p->height,
                     p->state == CUI_WINDOW_MAXIMIZED ? 1 : 0) > 0;
    if (fclose(f) != 0) ok = 0;
    return ok != 0;
}
