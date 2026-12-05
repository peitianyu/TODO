/* 便签里的图片：剪贴板位图存成 PNG，路径放进 assets/。
 * 单独成文件，方便 store.c 保持“纯文件格式”的职责。 */
#include "app.h"

#include <cui/cui_render.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#ifdef _WIN32
#include <windows.h>

bool tp_clipboard_has_image(void) {
    return IsClipboardFormatAvailable(CF_DIB) != 0;
}

bool tp_clipboard_has_text(void) {
    return IsClipboardFormatAvailable(CF_UNICODETEXT) != 0 ||
           IsClipboardFormatAvailable(CF_TEXT) != 0;
}

/* 读剪贴板里的 CF_DIB，转成 RGBA 后写 PNG。 */
bool tp_save_clipboard_image(const char *path) {
    if (!OpenClipboard(NULL)) return false;
    bool ok = false;
    HANDLE h = GetClipboardData(CF_DIB);
    if (h) {
        const BITMAPINFOHEADER *bi = (const BITMAPINFOHEADER *)GlobalLock(h);
        if (bi && (bi->biBitCount == 24 || bi->biBitCount == 32) && bi->biWidth > 0 && bi->biHeight != 0) {
            int w = (int)bi->biWidth;
            int hgt = bi->biHeight < 0 ? -(int)bi->biHeight : (int)bi->biHeight;
            bool bottom_up = bi->biHeight > 0;
            int bpp = bi->biBitCount / 8;
            size_t head = (size_t)bi->biSize;
            if (bi->biCompression == BI_BITFIELDS) head += (bi->biBitCount == 32 ? 12 : 12);
            const unsigned char *src = (const unsigned char *)bi + head;
            size_t stride = ((size_t)w * (size_t)bpp + 3u) & ~(size_t)3u;

            unsigned char *px = (unsigned char *)malloc((size_t)w * (size_t)hgt * 4);
            if (px) {
                for (int y = 0; y < hgt; y++) {
                    const unsigned char *row = src + (size_t)(bottom_up ? hgt - 1 - y : y) * stride;
                    unsigned char *dst = px + (size_t)y * (size_t)w * 4;
                    for (int x = 0; x < w; x++) {
                        dst[x * 4 + 0] = row[x * bpp + 2];
                        dst[x * 4 + 1] = row[x * bpp + 1];
                        dst[x * 4 + 2] = row[x * bpp + 0];
                        dst[x * 4 + 3] = bpp == 4 ? row[x * 4 + 3] : 255;
                    }
                }
                ok = cui_write_png(path, px, w, hgt, w * 4);
                free(px);
            }
        }
        if (bi) GlobalUnlock(h);
    }
    CloseClipboard();
    return ok;
}

/* 把 RGBA（自上而下）装成 32bpp DIB 放进剪贴板；CF_DIB 是聊天工具最通用的格式 */
bool tp_clipboard_set_rgba(const unsigned char *rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return false;
    size_t stride = (size_t)w * 4;
    size_t img = stride * (size_t)h;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + img);
    if (!mem) return false;
    BITMAPINFOHEADER *bi = (BITMAPINFOHEADER *)GlobalLock(mem);
    if (!bi) {
        GlobalFree(mem);
        return false;
    }
    bi->biSize = sizeof *bi;
    bi->biWidth = w;
    bi->biHeight = h;              /* 正数：DIB 自下而上 */
    bi->biPlanes = 1;
    bi->biBitCount = 32;
    bi->biCompression = BI_RGB;
    bi->biSizeImage = (DWORD)img;
    bi->biXPelsPerMeter = bi->biYPelsPerMeter = 0;
    bi->biClrUsed = bi->biClrImportant = 0;

    unsigned char *dst = (unsigned char *)(bi + 1);
    for (int y = 0; y < h; y++) {
        const unsigned char *src = rgba + (size_t)(h - 1 - y) * stride;
        unsigned char *row = dst + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            row[x * 4 + 0] = src[x * 4 + 2];   /* B */
            row[x * 4 + 1] = src[x * 4 + 1];   /* G */
            row[x * 4 + 2] = src[x * 4 + 0];   /* R */
            row[x * 4 + 3] = 255;              /* 分享出去不透明，免得被当成透明图 */
        }
    }
    GlobalUnlock(mem);

    if (!OpenClipboard(NULL)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_DIB, mem) != NULL;   /* 成功后内存归系统 */
    CloseClipboard();
    if (!ok) GlobalFree(mem);
    return ok;
}
#else
bool tp_clipboard_has_image(void) { return false; }
bool tp_clipboard_has_text(void) { return false; }
bool tp_save_clipboard_image(const char *path) { (void)path; return false; }
bool tp_clipboard_set_rgba(const unsigned char *rgba, int w, int h) {
    (void)rgba; (void)w; (void)h;
    return false;
}
#endif

/* assets/<便签名>-<时间戳>.png，rel 是写进 Markdown 的相对路径。 */
bool tp_asset_path(tp_app *a, char *rel, size_t relcap, char *abs, size_t abscap) {
    char dir[TP_PATH_CAP];
    snprintf(dir, sizeof dir, "%.400s/assets", a->notes);
    tp_ensure_dir(dir);

    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);

    char name[128];
    snprintf(name, sizeof name, "%s.png", stamp);
    for (int i = 2; i < 200; i++) {
        snprintf(abs, abscap, "%s/%s", dir, name);
        FILE *f = fopen(abs, "rb");
        if (!f) break;
        fclose(f);
        snprintf(name, sizeof name, "%s-%d.png", stamp, i);
    }
    snprintf(rel, relcap, "assets/%s", name);
    return true;
}
