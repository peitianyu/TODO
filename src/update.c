/* 检查更新：问 GitHub 最新的 release，比版本号，发现新版就把 release 里的
 * app.exe 下载下来换掉自己。
 *
 * 网络请求放独立线程里跑，界面每帧只看 tp_app 里那几个状态字段，不会卡住拖动。
 * 替换必须等本进程退出（Windows 不许覆盖正在运行的 exe），所以交给一个临时
 * .cmd：它等旧进程消失再 move /y，然后重新启动。
 *
 * 用 WinINet 而不是 WinHTTP：WinINet 走当前用户的 IE/系统代理（含 PAC），
 * WinHTTP 默认直连——开着代理的机器上直连 github.com 会一直超时。 */
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wininet.h>

#define TP_UA "TodoPlus/" TP_APP_VERSION

/* ---- 版本号比较（1.3.0 / v1.3.0 都认） -------------------------------- */

static void ver_nums(const char *s, int v[3]) {
    v[0] = v[1] = v[2] = 0;
    if (!s) return;
    if (*s == 'v' || *s == 'V') s++;
    sscanf(s, "%d.%d.%d", &v[0], &v[1], &v[2]);
}

/* a > b 返回正数，相等 0 */
static int ver_cmp(const char *a, const char *b) {
    int x[3], y[3];
    ver_nums(a, x);
    ver_nums(b, y);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}

/* 显示用：去掉前面的 v */
static void strip_v(const char *in, char *out, size_t cap) {
    if (in && (*in == 'v' || *in == 'V')) in++;
    snprintf(out, cap, "%.*s", (int)cap - 1, in ? in : "");
}

/* ---- 上一次检查的时间，存在 <root>/state/update.txt -------------------- */

static void state_file(const tp_app *a, char *out, size_t cap) {
    snprintf(out, cap, "%.400s/state", a->root);
    tp_ensure_dir(out);
    snprintf(out, cap, "%.400s/state/update.txt", a->root);
}

static time_t last_check(const tp_app *a) {
    char path[TP_PATH_CAP];
    state_file(a, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    long long t = 0;
    if (fscanf(f, "checked=%lld", &t) != 1) t = 0;
    fclose(f);
    return (time_t)t;
}

static void save_check_time(tp_app *a) {
    char path[TP_PATH_CAP];
    state_file(a, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "checked=%lld\n", (long long)time(NULL));
    fclose(f);
}

/* ---- HTTP -------------------------------------------------------------- */

static HINTERNET inet_open(void) {
    HINTERNET inet = InternetOpenA(TP_UA, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!inet) return NULL;
    DWORD ms = 15000;
    InternetSetOptionA(inet, INTERNET_OPTION_CONNECT_TIMEOUT, &ms, sizeof ms);
    InternetSetOptionA(inet, INTERNET_OPTION_SEND_TIMEOUT, &ms, sizeof ms);
    ms = 30000;
    InternetSetOptionA(inet, INTERNET_OPTION_RECEIVE_TIMEOUT, &ms, sizeof ms);
    return inet;   /* 走系统代理：WinINet 自己处理 PAC / 代理认证 / 跳转 */
}

/* GET 一个 URL，返回可以读的句柄（非 200 直接关掉返回 NULL）。 */
static HINTERNET inet_get(HINTERNET inet, const char *url) {
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_CACHE_WRITE |
                  INTERNET_FLAG_KEEP_CONNECTION;
    HINTERNET h = InternetOpenUrlA(inet, url, NULL, 0, flags, 0);
    if (!h) return NULL;
    DWORD code = 0, len = sizeof code;
    if (!HttpQueryInfoA(h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &code, &len, NULL) ||
        code != 200) {
        InternetCloseHandle(h);
        return NULL;
    }
    return h;
}

/* 取 URL 的文本内容（release 的 JSON 很小，整块读进内存）。失败返回 NULL。 */
static char *http_get_text(const char *url) {
    HINTERNET inet = inet_open();
    if (!inet) return NULL;
    char *body = NULL;
    HINTERNET h = inet_get(inet, url);
    if (h) {
        size_t cap = 8192, used = 0;
        body = (char *)malloc(cap);
        DWORD got = 0;
        char chunk[4096];
        while (body) {
            if (!InternetReadFile(h, chunk, sizeof chunk, &got)) { free(body); body = NULL; break; }
            if (got == 0) break;
            if (used + got + 1 > cap) {
                size_t ncap = cap * 2;
                char *nb = (char *)realloc(body, ncap);
                if (!nb) { free(body); body = NULL; break; }
                body = nb;
                cap = ncap;
            }
            memcpy(body + used, chunk, got);
            used += got;
        }
        if (body) body[used] = 0;
        InternetCloseHandle(h);
    }
    InternetCloseHandle(inet);
    return body;
}

/* 下载到文件，进度写进 a->update_progress。 */
static bool http_download_file(const char *url, const char *path, tp_app *a) {
    HINTERNET inet = inet_open();
    if (!inet) return false;
    bool ok = false;
    HINTERNET h = inet_get(inet, url);
    if (h) {
        /* 总长度只用来算进度；有些地址不给，那就一直显示不确定进度 */
        DWORD total = 0, tl = sizeof total;
        if (!HttpQueryInfoA(h, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &total, &tl, NULL))
            total = 0;
        a->update_progress = total > 0 ? 0 : -1;

        FILE *f = fopen(path, "wb");
        if (f) {
            ok = true;
            DWORD got = 0;
            unsigned char chunk[16384];
            unsigned long long done = 0;
            while (InternetReadFile(h, chunk, sizeof chunk, &got) && got > 0) {
                if (fwrite(chunk, 1, got, f) != got) { ok = false; break; }
                done += got;
                if (total > 0) {
                    int pct = (int)(done * 100 / total);
                    a->update_progress = pct > 99 ? 99 : pct;
                }            }
            if (fclose(f) != 0) ok = false;
            if (!ok) remove(path);
        }
        InternetCloseHandle(h);
    }
    InternetCloseHandle(inet);
    return ok;
}

/* ---- JSON 里抠两个字段：tag_name 与 app.exe 的下载地址 ------------------ */

static bool json_str(const char *from, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = from ? strstr(from, pat) : NULL;
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = 0;
    return i > 0;
}

/* release 里的附件地址：挑结尾是 /app.exe 的那一个 */
static bool json_asset_url(const char *json, char *out, size_t cap) {
    const char *p = json;
    char url[1024];
    size_t want = strlen(TP_UPDATE_ASSET);
    while (json_str(p, "browser_download_url", url, sizeof url)) {
        size_t n = strlen(url);
        if (n > want && !strcmp(url + n - want, TP_UPDATE_ASSET) && url[n - want - 1] == '/') {
            snprintf(out, cap, "%.*s", (int)cap - 1, url);
            return true;
        }
        p = strstr(p, "\"browser_download_url\"");
        if (!p) break;
        p += 22;
    }
    return false;
}

/* ---- 两个线程 ---------------------------------------------------------- */

static DWORD WINAPI check_thread(LPVOID p) {
    tp_app *a = (tp_app *)p;
    char url[256];
    snprintf(url, sizeof url, "https://api.github.com/repos/%s/releases/latest", TP_REPO_SLUG);

    char *json = http_get_text(url);
    if (!json) {
        snprintf(a->update_msg, sizeof a->update_msg, "连不上 GitHub，检查网络或代理后再试");
        a->update_state = TP_UPD_FAILED;
        return 0;
    }

    char tag[64] = "";
    if (!json_str(json, "tag_name", tag, sizeof tag)) {
        snprintf(a->update_msg, sizeof a->update_msg, "GitHub 的回应里没有版本号（可能被限流了）");
        a->update_state = TP_UPD_FAILED;
        free(json);
        return 0;
    }

    char ver[32];
    strip_v(tag, ver, sizeof ver);
    if (ver_cmp(ver, TP_APP_VERSION) > 0) {
        snprintf(a->update_ver, sizeof a->update_ver, "%s", ver);
        if (json_asset_url(json, a->update_url, sizeof a->update_url)) {
            a->update_state = TP_UPD_AVAILABLE;
            save_check_time(a);
        } else {
            snprintf(a->update_msg, sizeof a->update_msg, "release v%s 里没有 %s", ver, TP_UPDATE_ASSET);
            a->update_state = TP_UPD_FAILED;
        }
    } else {
        a->update_state = TP_UPD_LATEST;
        save_check_time(a);
    }
    free(json);
    return 0;
}

static void exe_path(char *out, size_t cap) {
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    if (!n || n >= cap) out[0] = 0;
}

/* 程序目录（app.exe 所在）：新程序要下到这里才能直接换 */
static bool app_dir(char *out, size_t cap) {
    exe_path(out, cap);
    char *s1 = strrchr(out, '/');
    char *s2 = strrchr(out, '\\');
    char *slash = s1 > s2 ? s1 : s2;
    if (!slash) return false;
    *slash = 0;
    return true;
}

static DWORD WINAPI download_thread(LPVOID p) {
    tp_app *a = (tp_app *)p;
    char dir[TP_PATH_CAP];
    a->update_progress = 0;
    if (!app_dir(dir, sizeof dir)) {
        snprintf(a->update_msg, sizeof a->update_msg, "找不到程序目录");
        a->update_state = TP_UPD_FAILED;
        return 0;
    }
    /* 后面要拼进 .cmd 的 move 命令，用反斜杠免得 cmd 把 “/” 当开关 */
    snprintf(a->update_file, sizeof a->update_file, "%s\\%s.new", dir, TP_UPDATE_ASSET);
    if (!http_download_file(a->update_url, a->update_file, a)) {
        snprintf(a->update_msg, sizeof a->update_msg, "下载失败，检查网络或代理后再试");
        a->update_file[0] = 0;
        a->update_state = TP_UPD_FAILED;
        return 0;
    }
    a->update_progress = 100;
    a->update_state = TP_UPD_READY;
    return 0;
}

/* ---- 替换：写一个临时 .cmd，等本进程退出后覆盖并重启 -------------------- */

static bool write_swap_script(char *out, size_t cap, const char *exe, const char *fresh) {
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(sizeof tmp, tmp);
    if (!n || n >= sizeof tmp) return false;
    snprintf(out, cap, "%stodo-plus-update.cmd", tmp);

    FILE *f = fopen(out, "wb");
    if (!f) return false;
    fprintf(f,
            "@echo off\r\n"
            "rem 由 Todo+ 生成：等旧进程退出后用自己的新副本替换 app.exe，再启动\r\n"
            "for /l %%%%i in (1,1,30) do (\r\n"
            "  >nul 2>&1 move /y \"%s\" \"%s\" && goto run\r\n"
            "  >nul ping -n 2 127.0.0.1\r\n"
            ")\r\n"
            "rem 换不动（还有别的窗口开着？）就先开原来的，至少别让人打不开\r\n"
            "start \"\" \"%s\"\r\n"
            "goto bye\r\n"
            ":run\r\n"
            "start \"\" \"%s\"\r\n"
            ":bye\r\n"
            "del \"%%~f0\"\r\n",
            fresh, exe, exe, exe);
    fclose(f);
    return true;
}

void tp_update_apply(tp_app *a) {
    char exe[TP_PATH_CAP], script[MAX_PATH + 64], cmdline[MAX_PATH * 3];
    if (!a->update_file[0]) return;
    exe_path(exe, sizeof exe);
    if (!write_swap_script(script, sizeof script, exe, a->update_file)) {
        snprintf(a->update_msg, sizeof a->update_msg, "写不了临时脚本，稍后再试");
        a->update_state = TP_UPD_FAILED;
        return;
    }
    snprintf(cmdline, sizeof cmdline, "cmd.exe /s /c \"\"%s\"\"", script);
    {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    if (a->dirty) tp_save_body(a);
    a->update_dlg = false;
    tp_quit_all();   /* 关掉本程序所有窗口（含托盘的列表）→ 脚本才能换掉 exe → 新版自己启动 */
}

void tp_update_check(tp_app *a, bool manual) {
    if (a->update_state == TP_UPD_CHECKING || a->update_state == TP_UPD_DOWNLOADING) return;
    a->update_manual = manual;
    a->update_progress = -1;
    a->update_msg[0] = 0;
    a->update_ver[0] = 0;
    a->update_url[0] = 0;
    a->update_state = TP_UPD_CHECKING;
    HANDLE h = CreateThread(NULL, 0, check_thread, a, 0, NULL);
    if (h) CloseHandle(h);
    else {
        snprintf(a->update_msg, sizeof a->update_msg, "起不了网络线程");
        a->update_state = TP_UPD_FAILED;
    }
    if (manual) a->update_dlg = true;
}

void tp_update_download(tp_app *a) {
    if (a->update_state != TP_UPD_AVAILABLE || !a->update_url[0]) return;
    a->update_progress = 0;
    a->update_msg[0] = 0;
    a->update_state = TP_UPD_DOWNLOADING;
    HANDLE h = CreateThread(NULL, 0, download_thread, a, 0, NULL);
    if (h) CloseHandle(h);
    else {
        snprintf(a->update_msg, sizeof a->update_msg, "起不了下载线程");
        a->update_state = TP_UPD_FAILED;
    }
    a->update_dlg = true;
}

void tp_update_auto(tp_app *a) {
    if (a->update_auto_done) return;
    a->update_auto_done = true;
    if (time(NULL) - last_check(a) < 24 * 3600) return;   /* 一天看一次就够 */
    tp_update_check(a, false);
}

#else   /* !_WIN32：别的平台不做在线更新 */

void tp_update_apply(tp_app *a) { (void)a; }
void tp_update_check(tp_app *a, bool manual) {
    (void)manual;
    snprintf(a->update_msg, sizeof a->update_msg, "只有 Windows 版支持在线更新");
    a->update_state = TP_UPD_FAILED;
    a->update_dlg = true;
}
void tp_update_download(tp_app *a) { (void)a; }
void tp_update_auto(tp_app *a) { (void)a; }

#endif

/* 状态一变就决定要不要让用户看见（每帧调一次，很便宜） */
void tp_update_poll(tp_app *a) {
    if (a->update_state == a->update_seen) return;
    int prev = a->update_seen;
    a->update_seen = a->update_state;
    if (a->update_state == TP_UPD_CHECKING || a->update_state == TP_UPD_DOWNLOADING) return;

    if (prev == TP_UPD_CHECKING) {
        /* 手动检查：什么结果都要说一句；后台检查：只有发现新版才打扰 */
        if (a->update_manual || a->update_state == TP_UPD_AVAILABLE) a->update_dlg = true;
        a->update_manual = false;
    } else if (a->update_state == TP_UPD_READY || a->update_state == TP_UPD_FAILED) {
        a->update_dlg = true;   /* 下载完了 / 下载失败：把结果摆出来 */
    }
}
