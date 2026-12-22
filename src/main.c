/* 便签：列表 + 弹窗的最小实现。
 *
 *   ./build.sh lib       用 gcc 编 CUI → lib/libcui.a
 *   ./build.sh dev       tcc 编本工程 → bin/app_dev
 *   ./build.sh release   gcc 编本工程 → bin/app
 *   ./build.sh shot x.png 无头渲染一张图
 */
#include "app.h"

#include <cui/cui_app.h>
#include <cui/cui_render.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
static HWND g_self_hwnd;
static bool g_sticker;          /* 贴纸形态：影响拖拽带与咬边吸附 */static int  g_opacity;          /* 当前便签的透明度百分比（0 = 没设） */static HICON g_tray_icon;
static bool g_tray_added;       /* 列表进程常驻托盘 */
static bool g_quit;             /* 托盘菜单「退出」：允许真的关窗 */
#define TP_WM_TRAY   (WM_APP + 1)
#define TP_HOTKEY_ID 1
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

/* 更新要换掉 app.exe：给本程序的其它实例（可能常驻托盘）发这个消息，它们就真退出。
 * RegisterWindowMessage 同一个字符串在系统范围内拿到同一个 id，所以两边各注各的也能对得上。 */
static UINT quit_msg(void) {
    static UINT id;
    if (!id) id = RegisterWindowMessageA("TodoPlusQuit");
    return id;
}
#endif

/* CUI 内置字体不含中文与 ☐/☑，按顺序挂回退字体：中文用系统字体，符号用 DejaVu。
 *
 * Windows 下用只读文件映射（MapViewOfFile）把字体交给 stb_truetype，不整份读进堆：
 * simhei 9MB + msyh 19MB + seguisym 2MB 每个进程都 malloc 的话，光字体就 30MB 私有
 * 内存；映射后只有实际渲染用到的字形页会进工作集，其余页由系统按需换入/回收。
 * 映射要活到进程退出（CUI 是惰性读字形数据的），所以句柄记在静态表里不释放。 */
#ifdef _WIN32
typedef struct { const void *view; HANDLE map, file; } tp_font_map;
#define TP_FONT_MAP_MAX 16
static tp_font_map g_font_maps[TP_FONT_MAP_MAX];
static int g_font_map_count;

static cui_font load_font_mapped(cui_ctx *ui, const char *path) {
    if (g_font_map_count >= TP_FONT_MAP_MAX) return -1;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER size;
    HANDLE map = NULL;
    void *view = NULL;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 0x7fffffffLL) {
        map = CreateFileMappingA(file, NULL, PAGE_READONLY, 0, 0, NULL);
        if (map) view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
    }
    cui_font f = view ? cui_font_load_memory(ui, view, (size_t)size.QuadPart, false) : -1;
    if (f < 0) {
        if (view) UnmapViewOfFile(view);
        if (map) CloseHandle(map);
        CloseHandle(file);
        return -1;
    }
    g_font_maps[g_font_map_count++] = (tp_font_map){ view, map, file };
    return f;
}
#endif

static void add_fallback(cui_ctx *ui, const char *path) {
#ifdef _WIN32
    cui_font f = load_font_mapped(ui, path);
#else
    cui_font f = cui_font_load_file(ui, path);
#endif
    if (f < 0) return;
    cui_font_add_fallback(ui, CUI_FONT_BODY, f);
    cui_font_add_fallback(ui, CUI_FONT_MEDIUM, f);
    cui_font_add_fallback(ui, CUI_FONT_DISPLAY, f);
    cui_font_add_fallback(ui, CUI_FONT_MONO, f);
    printf("回退字体: %s\n", path);
}

/* 默认用 CUI 的软件渲染：Windows 上创建 OpenGL 上下文会把显卡驱动整份加载
 * （本机 AMD atio6axx.dll 约 69MB + 驱动私有堆，合计 ~90MB），启动内存从
 * ~20MB 直接变成 150MB+。--gpu 或环境变量 CUI_RENDERER=opengl|gl|gpu 才走
 * 硬件 OpenGL；AUTO 在没有硬件 GL 的机器上会自己退回软件渲染。 */
static bool want_hardware_renderer(void) {
    const char *e = getenv("CUI_RENDERER");
    return e && (!strcmp(e, "opengl") || !strcmp(e, "gl") || !strcmp(e, "gpu"));
}

static void load_fonts(cui_ctx *ui) {
    static const char *cjk[] = {
        "/mnt/c/Windows/Fonts/simhei.ttf",
        "/mnt/c/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
        "C:/Windows/Fonts/msyh.ttc",
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        NULL,
    };
    static const char *symbols[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/ttf-dejavu/DejaVuSans.ttf",
        "C:/Windows/Fonts/seguisym.ttf",
        NULL,
    };
    for (int i = 0; cjk[i]; i++) add_fallback(ui, cjk[i]);
    for (int i = 0; symbols[i]; i++) add_fallback(ui, symbols[i]);
}

#ifdef _WIN32
static HANDLE g_note_mutex = NULL;
static HANDLE g_list_mutex = NULL;

static bool note_lock_acquire(const char *path) {
    unsigned h = 2166136261u;
    for (const char *p = path; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    char name[64];
    snprintf(name, sizeof name, "Local\\TodoPlus-%08X", h);
    g_note_mutex = CreateMutexA(NULL, TRUE, name);
    return g_note_mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS;
}

static bool list_lock_acquire(void) {
    g_list_mutex = CreateMutexA(NULL, TRUE, "Local\\TodoPlusList");
    return g_list_mutex != NULL && GetLastError() != ERROR_ALREADY_EXISTS;
}
#endif

/* ------------------------------------------------------------------------ */
/* 同一份数据只开一个窗口：重复启动时把已有窗口调到最前，而不是报错。       */
/* 先按窗口属性（TodoPlusList / TodoPlusNote）认出本程序的窗口，再用        */
/* WM_COPYDATA 问「这条便签/列表是你吗？」；不能只看回包值——Notepad++ 等    */
/* 程序对 WM_COPYDATA 也会返回 1，所以用自己的应答码 TP_CD_REPLY。           */
/* ------------------------------------------------------------------------ */
#ifdef _WIN32
#define TP_CD_NOTE 0x54504E54u   /* 'TPNT' */
#define TP_CD_LIST 0x54504C53u   /* 'TPLS' */
#define TP_CD_REPLY 0x54505259u  /* 'TPRY'：认领窗口的应答；不能用 1，别的程序也会回 1 */

static WNDPROC g_prev_wndproc = NULL;
static char g_watch_path[TP_PATH_CAP];   /* 本窗口负责的便签（空 = 列表窗口） */

static bool same_path(const char *a, const char *b) {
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

static void bring_to_front(HWND h) {    ShowWindow(h, SW_RESTORE);
    DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
    DWORD target = GetWindowThreadProcessId(h, NULL);
    bool attach = fg && target && fg != target;
    if (attach) AttachThreadInput(fg, target, TRUE);
    BringWindowToTop(h);
    SetForegroundWindow(h);
    if (attach) AttachThreadInput(fg, target, FALSE);
}

static int dpi_of(HWND h) {
    typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
    static PFN_GetDpiForWindow f;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE u = GetModuleHandleA("user32.dll");
        if (u) f = (PFN_GetDpiForWindow)(void *)GetProcAddress(u, "GetDpiForWindow");
    }
    UINT d = f ? f(h) : 96;
    return d ? (int)d : 96;
}

/* 热键/托盘都走「把列表拿出来」这一条路；不新建便签 */
static void show_list(HWND h) {
    if (!h) return;
    ShowWindow(h, SW_SHOW);
    bring_to_front(h);
}

static void tray_add(HWND h) {
    if (!h) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof nid);
    nid.cbSize = sizeof nid;
    nid.hWnd = h;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = TP_WM_TRAY;
    nid.hIcon = g_tray_icon ? g_tray_icon : LoadIconA(NULL, IDI_APPLICATION);
    lstrcpynW(nid.szTip, L"Todo+ 便签（Ctrl+Alt+N）",
              (int)(sizeof nid.szTip / sizeof nid.szTip[0]));
    g_tray_added = Shell_NotifyIconW(NIM_ADD, &nid) != 0;
}

static void tray_remove(HWND h) {
    if (!h || !g_tray_added) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof nid);
    nid.cbSize = sizeof nid;
    nid.hWnd = h;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_tray_added = false;
}

static void tray_menu(HWND h) {
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING, 1, L"打开便签列表");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 2, L"退出");
    SetForegroundWindow(h);   /* 不先设前台，点菜单外面不会消失 */
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, NULL);
    PostMessageA(h, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == 1) {
        show_list(h);
    } else if (cmd == 2) {
        g_quit = true;
        PostMessageA(h, WM_CLOSE, 0, 0);
    }
}

/* 拦截 WM_COPYDATA：别的实例来问「这条便签/列表是不是你」，是就自己跳到最前 */
static LRESULT CALLBACK tp_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    /* 「要更新了，都退出」：常驻托盘的列表窗口也得让位，否则 exe 换不掉 */
    if (msg == quit_msg()) {
        g_quit = true;
        PostMessageA(hwnd, WM_CLOSE, 0, 0);
        return 0;
    }
    /* 列表常驻托盘：关闭只是藏起来，真正退出走托盘菜单 */
    if (msg == WM_CLOSE && !g_watch_path[0] && g_tray_added && !g_quit) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == WM_HOTKEY && wp == TP_HOTKEY_ID) {
        show_list(hwnd);
        return 0;
    }
    if (msg == TP_WM_TRAY) {
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            show_list(hwnd);
            break;
        case WM_RBUTTONUP:
            tray_menu(hwnd);
            break;
        }
        return 0;
    }
    /* 贴纸没有标题栏：顶部一条窄带当拖拽区，右上角留给按钮 */
    if (msg == WM_NCHITTEST && g_sticker && lp) {
        LRESULT r = g_prev_wndproc ? CallWindowProcA(g_prev_wndproc, hwnd, msg, wp, lp)
                                   : DefWindowProcA(hwnd, msg, wp, lp);
        if (r == HTCLIENT) {
            POINT p = { (short)LOWORD((DWORD_PTR)lp), (short)HIWORD((DWORD_PTR)lp) };
            ScreenToClient(hwnd, &p);
            RECT cr;
            GetClientRect(hwnd, &cr);
            int dpi = dpi_of(hwnd);
            int strip = 46 * dpi / 96;      /* 拖拽带高度 */
            int keep = 140 * dpi / 96;      /* 右上角退出/关闭按钮留给客户区 */
            if (p.y >= 0 && p.y < strip && p.x < cr.right - keep) return HTCAPTION;
        }
        return r;
    }
    /* 贴纸拖到屏幕边缘时吸附过去 */
    if (msg == WM_MOVING && g_sticker && lp) {
        RECT *pr = (RECT *)lp;
        MONITORINFO mi;
        mi.cbSize = sizeof mi;
        HMONITOR mon = MonitorFromRect(pr, MONITOR_DEFAULTTONEAREST);
        if (mon && GetMonitorInfoA(mon, &mi)) {
            const RECT *w = &mi.rcWork;
            const int S = 18 * dpi_of(hwnd) / 96;
            int dx = 0, dy = 0;
            if (pr->left >= w->left - S && pr->left <= w->left + S) dx = w->left - pr->left;
            else if (pr->right >= w->right - S && pr->right <= w->right + S) dx = w->right - pr->right;
            if (pr->top >= w->top - S && pr->top <= w->top + S) dy = w->top - pr->top;
            else if (pr->bottom >= w->bottom - S && pr->bottom <= w->bottom + S) dy = w->bottom - pr->bottom;
            if (dx || dy) OffsetRect(pr, dx, dy);
        }
        return TRUE;
    }
    if (msg == WM_COPYDATA && lp) {
        const COPYDATASTRUCT *cd = (const COPYDATASTRUCT *)lp;
        const char *what = (const char *)cd->lpData;
        if (what && cd->cbData > 0) {
            if (cd->dwData == TP_CD_LIST && !g_watch_path[0]) {
                bring_to_front(hwnd);
                return TP_CD_REPLY;
            }
            if (cd->dwData == TP_CD_NOTE && g_watch_path[0] && same_path(what, g_watch_path)) {
                bring_to_front(hwnd);
                return TP_CD_REPLY;
            }
        }
        return 0;
    }
    return g_prev_wndproc ? CallWindowProcA(g_prev_wndproc, hwnd, msg, wp, lp)
                          : DefWindowProcA(hwnd, msg, wp, lp);
}

static void hook_window(HWND hwnd, const char *watch, const char *prop) {
    snprintf(g_watch_path, sizeof g_watch_path, "%s", watch ? watch : "");
    if (!hwnd) return;
    SetPropA(hwnd, prop, (HANDLE)1);
    g_prev_wndproc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)tp_wnd_proc);
}

typedef struct {
    unsigned kind;
    const char *arg;
    bool found;
} ask_state;
static ask_state g_ask;

static BOOL CALLBACK ask_proc(HWND hwnd, LPARAM lp) {
    (void)lp;
    /* 只问本程序的窗口：窗口属性能告诉它是什么（隐藏到托盘的也要问）
     * 不能只看 WM_COPYDATA 的返回值——Notepad++ 等别的程序也会回 1。 */
    const char *want = g_ask.kind == TP_CD_LIST ? "TodoPlusList" : "TodoPlusNote";
    if (!GetPropA(hwnd, want)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    COPYDATASTRUCT cd;
    cd.dwData = g_ask.kind;
    cd.cbData = (DWORD)(strlen(g_ask.arg) + 1);
    cd.lpData = (void *)g_ask.arg;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutA(hwnd, WM_COPYDATA, (WPARAM)hwnd, (LPARAM)&cd, SMTO_ABORTIFHUNG, 300, &res) &&
        res == TP_CD_REPLY) {
        g_ask.found = true;
        return FALSE;
    }
    return TRUE;
}

/* 已经有窗口认领就把它调到最前并返回 true */
static bool focus_existing(unsigned kind, const char *arg) {
    g_ask.kind = kind;
    g_ask.arg = arg ? arg : "";
    g_ask.found = false;
    EnumWindows(ask_proc, 0);
    return g_ask.found;
}
#endif

void tp_focus_list_window(void) {
#ifdef _WIN32
    if (focus_existing(TP_CD_LIST, "")) return;

    /* 列表窗口已关闭：重新起一个 */
    char exe[MAX_PATH];
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return;
    char cmd[MAX_PATH + 4];
    snprintf(cmd, sizeof cmd, "\"%s\"", exe);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#endif
}

void tp_close_window(void) {
    if (g_self_hwnd) PostMessageA(g_self_hwnd, WM_CLOSE, 0, 0);
}

#ifdef _WIN32
static BOOL CALLBACK quit_ours_proc(HWND h, LPARAM lp) {
    if (GetPropA(h, "TodoPlusList") || GetPropA(h, "TodoPlusNote") || GetPropA(h, "TodoPlusImage"))
        PostMessageA(h, (UINT)lp, 0, 0);
    return TRUE;
}
#endif

/* 更新时用：让本程序所有窗口都退出（另开一个进程窗口也一起），而不是只收进托盘 */
void tp_quit_all(void) {
#ifdef _WIN32
    EnumWindows(quit_ours_proc, (LPARAM)quit_msg());
#endif
    tp_close_window();
}

void tp_set_topmost(bool on) {
#ifdef _WIN32
    if (g_self_hwnd)
        SetWindowPos(g_self_hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    (void)on;
#endif
}

/* 窗口透明度：pct 是当前便签的百分比（0/100 = 不透明）。贴纸不另设时默认 92。
 * 分层窗口（WS_EX_LAYERED）只在需要时挂上，否则普通窗口保持系统默认。 */
void tp_apply_opacity(int pct) {
    if (pct < 20) pct = 0;          /* 没设或太淡（太淡就点不到了） */
    if (pct > 100) pct = 100;
    g_opacity = pct;                /* 记住当前值，贴纸切换时回用 */
#ifdef _WIN32
    if (!g_self_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE);
    bool custom = pct > 0 && pct < 100;
    int alpha = custom ? pct * 255 / 100 : (g_sticker ? 236 : 255);
    bool layered = custom || g_sticker;
    if (layered) {
        SetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(g_self_hwnd, 0, (BYTE)alpha, LWA_ALPHA);
    } else {
        SetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        SetLayeredWindowAttributes(g_self_hwnd, 0, 255, LWA_ALPHA);
    }
#else
    (void)pct;
#endif
}

/* 当前窗口的透明度百分比：0 表示不透明（贴纸自己那层半透明不算在内） */
int tp_get_opacity(void) {
    return g_opacity;
}

/* 桌面贴纸：半透明 + 总在最上 + 不抢焦点（点它不激活）；关掉时恢复普通窗口 */
void tp_apply_sticker(bool on) {
#ifdef _WIN32
    if (!g_self_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE);
    if (on) {
        g_sticker = true;
        SetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_NOACTIVATE);
        SetWindowPos(g_self_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        g_sticker = false;
        SetWindowLongPtrA(g_self_hwnd, GWL_EXSTYLE, ex & ~(WS_EX_LAYERED | WS_EX_NOACTIVATE));
        SetWindowPos(g_self_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    tp_apply_opacity(g_opacity);   /* 贴纸默认 92%，用户设过的透明度优先 */
#else
    (void)on;
#endif
}

void tp_spawn_note_path(const char *path) {
#ifdef _WIN32
    char exe[MAX_PATH];
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return;
    char cmd[2048];
    snprintf(cmd, sizeof cmd, "\"%s\" --note \"%s\"", exe, path);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#else
    (void)path;
#endif
}

/* 点便签里的内联图片：另开一个进程窗口看这张图（可以缩放、拖动、旋转，
 * 不挤在便签窗口里，也能拖到另一块屏幕） */
void tp_open_image_window(tp_app *a, const char *rel) {
#ifdef _WIN32
    if (!rel || !rel[0]) return;
    char abs8[TP_PATH_CAP], ansi[TP_PATH_CAP], exe[MAX_PATH], cmd[2048];
    if (rel[0] == '/' || (rel[0] && rel[1] == ':'))
        snprintf(abs8, sizeof abs8, "%s", rel);
    else
        snprintf(abs8, sizeof abs8, "%.400s/%s", a->notes8, rel);
    tp_path_ansi(abs8, ansi, sizeof ansi);    /* 子进程按系统代码页收命令行参数 */
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return;
    snprintf(cmd, sizeof cmd, "\"%s\" --image \"%s\"", exe, ansi);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#else
    (void)a;
    (void)rel;
#endif
}

/* 旋转 90°：渲染器只画轴对齐的四边形，所以把像素重排到新缓冲再换纹理。
 * 转回 0° 时丢掉副本，直接用原图。 */
void tp_image_rotate(cui_ctx *ui, tp_app *a, int dir) {
    if (!a || !a->img_px) return;
    const unsigned char *cur = a->img_rot_px ? a->img_rot_px : a->img_px;
    int cw = a->img_rot_px ? a->img_rot_w : a->img_w;
    int ch = a->img_rot_px ? a->img_rot_h : a->img_h;
    int nw = ch, nh = cw;                     /* 转 90° 宽高互换 */
    unsigned char *dst = (unsigned char *)malloc((size_t)nw * (size_t)nh * 4);
    if (!dst) return;
    for (int y = 0; y < ch; y++) {
        const unsigned char *row = cur + (size_t)y * (size_t)cw * 4;
        for (int x = 0; x < cw; x++) {
            /* 顺时针：(x,y) → (nw-1-y, x)；逆时针：(x,y) → (y, nh-1-x) */
            size_t di = dir > 0 ? ((size_t)x * (size_t)nw + (size_t)(nw - 1 - y)) * 4
                                : ((size_t)(nh - 1 - x) * (size_t)nw + (size_t)y) * 4;
            memcpy(dst + di, row + (size_t)x * 4, 4);
        }
    }
    free(a->img_rot_px);
    a->img_rot_px = NULL;
    a->img_rot = (a->img_rot + (dir > 0 ? 1 : 3)) & 3;
    if (a->img_rot == 0) {                    /* 转回原样：丢掉副本 */
        free(dst);
        nw = a->img_w;
        nh = a->img_h;
        if (a->img_tex) cui_image_destroy(ui, a->img_tex);
        a->img_tex = cui_image_create(ui, nw, nh, a->img_px);
    } else {
        a->img_rot_px = dst;
        a->img_rot_w = nw;
        a->img_rot_h = nh;
        if (a->img_tex) cui_image_destroy(ui, a->img_tex);
        a->img_tex = cui_image_create(ui, nw, nh, dst);
    }
    memset(&a->img_view, 0, sizeof a->img_view);   /* 换了方向：回到「适应窗口」 */
}

void tp_open_note_window(tp_app *a, int index) {
    if (!a || index < 0 || index >= a->count) return;
#ifdef _WIN32
    tp_spawn_note_path(a->items[index].path);
#else
    a->selected = index;
    if (tp_load_body(a, index)) a->editor_open = true;
#endif
}

/* 把当前渲染帧（不含导出时隐藏的标题栏）写入剪贴板 */
static bool copy_window_image(cui_app *win, cui_ctx *ui) {
    const cui_draw_data *dd = cui_get_draw_data(ui);
    if (!dd) return false;
    int w = dd->width_px, h = dd->height_px;
    if (w <= 0 || h <= 0) return false;
    unsigned char *px = calloc((size_t)w * (size_t)h, 4);
    bool ok = px && cui_app_screenshot(win, px, w, h) && tp_clipboard_set_rgba(px, w, h);
    free(px);
    return ok;
}

int main(int argc, char **argv) {
    tp_jumplist_init();   /* AppUserModelID + COM：要在建任何窗口之前（任务栏跳转列表用） */
    const char *shot = NULL;
    const char *note_path = NULL;
    const char *image_path = NULL;
    int frames = 60;
    int open_index = -1;
    int caret_line = 0, caret_col = 1;
    int hover_index = -1;
    int spawn_index = -1;
    bool focus_list = false;
    bool dark = false, gpu = false;
    bool start_archive = false;
    bool start_trash = false;
    bool copy_png = false;
    bool update_check = false;
    int click_x = -1, click_y = -1;
    int rclick_x = -1, rclick_y = -1;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--open") && i + 1 < argc) open_index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--caret") && i + 1 < argc) sscanf(argv[++i], "%d:%d", &caret_line, &caret_col);
        else if (!strcmp(argv[i], "--note") && i + 1 < argc) note_path = argv[++i];
        else if (!strcmp(argv[i], "--image") && i + 1 < argc) image_path = argv[++i];
        else if (!strcmp(argv[i], "--hover") && i + 1 < argc) hover_index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spawn") && i + 1 < argc) spawn_index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--focus-list")) focus_list = true;
        else if (!strcmp(argv[i], "--click") && i + 1 < argc) sscanf(argv[++i], "%d:%d", &click_x, &click_y);
        else if (!strcmp(argv[i], "--rclick") && i + 1 < argc) sscanf(argv[++i], "%d:%d", &rclick_x, &rclick_y);
        else if (!strcmp(argv[i], "--archive")) start_archive = true;
        else if (!strcmp(argv[i], "--trash")) start_trash = true;
        else if (!strcmp(argv[i], "--copy-png")) copy_png = true;
        else if (!strcmp(argv[i], "--update-check")) update_check = true;
        else if (!strcmp(argv[i], "--dark")) dark = true;
        else if (!strcmp(argv[i], "--gpu")) gpu = true;
        else {
            fprintf(stderr, "用法: %s [--shot out.png] [--frames N] [--open N] [--caret L:C] [--hover N] "
                            "[--note PATH] [--image PATH] [--click X:Y] [--rclick X:Y] [--archive] [--trash] "
                            "[--copy-png] [--spawn N] [--focus-list] [--update-check] [--dark] "
                            "[--gpu (硬件 OpenGL，默认软件渲染)]\n",
                    argv[0]);
            return 2;
        }
    }

    /* 不带参数启动：接着上次关掉的那个窗口——上次是便签就开那条便签，不再每次都开列表 */
    char last_note[TP_PATH_CAP];
    bool explicit_mode = note_path || image_path || shot || copy_png || focus_list || spawn_index >= 0 ||
                         open_index >= 0 || start_archive || start_trash || hover_index >= 0 || update_check;
    bool resumed_last = false;
    if (!explicit_mode && tp_last_open_note(last_note, sizeof last_note)) {
        note_path = last_note;
        resumed_last = true;
    }

    static tp_app app;
    bool note_mode = note_path != NULL;
    bool image_mode = image_path != NULL;
    if (image_mode) {
        /* 图片窗口：只要目录（窗口位置记忆），不扫便签，也不抢列表的单实例锁 */
        if (!tp_store_paths(&app)) {
            fputs("无法初始化数据目录（HOME / USERPROFILE / TODOPLUS_DIR）\n", stderr);
            return 1;
        }
        app.image_mode = true;
        tp_path_utf8(image_path, app.image_path, sizeof app.image_path);
        const char *i1 = strrchr(image_path, '/');
        const char *i2 = strrchr(image_path, '\\');
        const char *ibase = i1 > i2 ? i1 : i2;
        char name8[128];
        tp_path_utf8(ibase ? ibase + 1 : image_path, name8, sizeof name8);
        snprintf(app.image_name, sizeof app.image_name, "%s", name8);
        app.image_ontop = tp_image_ontop_load(app.root);   /* 上次钉住就还钉住 */
    } else if (note_mode) {
#ifdef _WIN32
        /* 同一条便签重复打开：把已有窗口调到最前面，不弹错误框，也不开第二个 */
        if (!shot && !note_lock_acquire(note_path)) {
            focus_existing(TP_CD_NOTE, note_path);
            return 0;
        }
#endif
        if (!tp_open_single(&app, note_path)) {
            if (!resumed_last) {
                fprintf(stderr, "无法打开便签: %s\n", note_path);
                return 1;
            }
            /* 上次的便签打不开：退回列表，别卡住启动 */
            note_path = NULL;
            note_mode = false;
        } else if (!shot && !copy_png) {
            tp_last_open_save(note_path);   /* 记住这条便签，下次接着开 */
            tp_recent_touch(note_path);     /* 记一次使用：任务栏跳转列表按「最近最常用」排 */
            tp_jumplist_update();
        }
    }
    if (!note_mode && !image_mode) {
#ifdef _WIN32
        /* 列表也只开一个：再次启动 exe 就把旧窗口提到前面，免得两个进程抢同一个 notes 目录 */
        if (!shot && spawn_index < 0 && !list_lock_acquire()) {
            focus_existing(TP_CD_LIST, "");
            return 0;
        }
#endif
        if (!tp_store_init(&app)) {
            fputs("无法初始化数据目录（HOME / USERPROFILE / TODOPLUS_DIR）\n", stderr);
            return 1;
        }
        if (!shot && !copy_png) {
            tp_last_open_save(NULL);   /* 开的是列表：下次启动仍开列表 */
            tp_jumplist_update();      /* 已删 / 已归档的便签别留在跳转列表里 */
        }
        app.force_hover = hover_index;
        app.selected = -1;
        if (start_archive) {
            app.view = TP_VIEW_ARCHIVE;
            tp_store_reload(&app);
        } else if (start_trash) {
            app.view = TP_VIEW_TRASH;
            tp_store_reload(&app);
        }
        printf("便签目录: %s（%d 条）\n", app.notes, app.count);
    }

    if (!note_mode && spawn_index >= 0) {
        tp_open_note_window(&app, spawn_index);
        return 0;
    }

#ifdef _WIN32
    if (update_check) {   /* 自检：查一次 GitHub，有新版本就顺手下载，结果打出来（可配合 --shot 看弹框） */
        tp_update_check(&app, true);
        for (int i = 0; i < 200 && app.update_state == TP_UPD_CHECKING; i++) Sleep(100);
        if (app.update_state == TP_UPD_AVAILABLE) {
            tp_update_download(&app);
            for (int i = 0; i < 600 && app.update_state == TP_UPD_DOWNLOADING; i++) Sleep(100);
        }
        fprintf(stderr, "update: state=%d ver=%s url=%s file=%s msg=%s\n",
                app.update_state, app.update_ver, app.update_url, app.update_file, app.update_msg);
        app.update_dlg = true;
        app.update_seen = app.update_state;
    }
#endif

    /* 窗口位置记忆：列表与每条便签各存一份，key 不同，进程同时退出也不会互相覆盖 */
    char wkey[128];
    if (image_mode) {
        snprintf(wkey, sizeof wkey, "image");          /* 图片窗口共一份 */
    } else if (note_mode) {
        const char *s1 = strrchr(note_path, '/');
        const char *s2 = strrchr(note_path, '\\');
        const char *base = s1 > s2 ? s1 : s2;
        snprintf(wkey, sizeof wkey, "note-%.100s", base ? base + 1 : note_path);
    } else {
        snprintf(wkey, sizeof wkey, "list");
    }
    cui_window_placement place;
    bool have_place = !shot && tp_window_placement_load(app.root, wkey, &place);

    cui_app *win = cui_app_create(&(cui_app_desc){
        .title = image_mode ? (app.image_name[0] ? app.image_name : "图片")
                            : (note_mode && app.items[0].title[0] ? app.items[0].title : "便签"),
        .width = image_mode ? 900 : note_mode ? 380 : 420,
        .height = image_mode ? 680 : note_mode ? 420 : 700,
        .placement = have_place ? &place : NULL,
        .custom_title_bar = true,
        .hidden = shot != NULL || copy_png,
        .continuous = shot != NULL || copy_png,
        .no_vsync = shot != NULL || copy_png,
        .theme = dark ? CUI_THEME_DARK : CUI_THEME_LIGHT,
        .renderer = (gpu || want_hardware_renderer()) ? CUI_RENDERER_AUTO : CUI_RENDERER_SOFTWARE,
        .accent = CUI_ACCENT_AMBER,
    });
    if (!win) {
        fputs("cui_app_create 失败：没有可用的窗口后端\n", stderr);
        return 1;
    }

    cui_ctx *ui = cui_app_ui(win);
    load_fonts(ui);

    if (image_mode && app.image_path[0]) {
        /* 像素留一份：旋转是重排像素后重建纹理（渲染器只画轴对齐的四边形） */
        app.img_px = cui_image_load_pixels(app.image_path, &app.img_w, &app.img_h);
        if (app.img_px)
            app.img_tex = cui_image_create(ui, app.img_w, app.img_h, app.img_px);
    }

#ifdef _WIN32
    g_self_hwnd = (HWND)cui_app_native_window(win);
    if (g_self_hwnd) {
        /* 用 exe 里嵌入的图标（src\app.rc），任务栏/Alt-Tab 才认 */
        HICON ico = (HICON)LoadImageA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), IMAGE_ICON,
                                      GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
        HICON ico_sm = (HICON)LoadImageA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
        if (ico) SendMessageA(g_self_hwnd, WM_SETICON, ICON_BIG, (LPARAM)ico);
        if (ico_sm) SendMessageA(g_self_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)ico_sm);
        g_tray_icon = ico;
    }
    if (image_mode) {
        hook_window(g_self_hwnd, image_path, "TodoPlusImage");
        if (app.image_ontop) tp_set_topmost(true);   /* 上次钉住的图片窗口，开窗就总在最上层 */
    } else if (!note_mode) {
        HWND hwnd = g_self_hwnd;
        if (hwnd) hook_window(hwnd, "", "TodoPlusList");
    } else if (app.ontop) {
        tp_set_topmost(true);   /* 上次钉住的便签窗口，开窗就总在最上层 */
    }
    if (note_mode) hook_window(g_self_hwnd, note_path, "TodoPlusNote");
    if (note_mode && app.items[0].sticker) tp_apply_sticker(true);   /* 上次是贴纸，开窗就贴上 */
    if (note_mode) tp_apply_opacity(app.items[0].opacity);           /* 上次的透明度 */
    if (!note_mode && !shot && g_self_hwnd) {
        /* 列表常驻托盘 + 全局热键：只负责「打开列表」，不新建 */
        tray_add(g_self_hwnd);
        if (!RegisterHotKey(g_self_hwnd, TP_HOTKEY_ID, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'N'))
            fprintf(stderr, "热键 Ctrl+Alt+N 注册失败（可能被其他程序占用）\n");
    }
#endif

    if (!note_mode && open_index >= 0 && open_index < app.count) {
        app.selected = open_index;
        if (tp_load_body(&app, open_index)) app.editor_open = true;
    }
    if (!note_mode && caret_line > 0) tp_ui_request_caret(caret_line, caret_col);

    int drawn = 0;
    char last_title[240] = "";
    cui_window_placement last_place;
    bool have_last_place = false;
    int frame_no = 0;
    bool export_pending = false;
    /* 启动时后台看一眼有没有新版：一天一次，静默（只在发现新版时弹框） */
    if (!shot && !copy_png) tp_update_auto(&app);
    while (cui_app_frame(win)) {
        tp_update_poll(&app);   /* 网络线程出了结果 → 决定要不要摆到用户面前 */
        if (image_mode) {
            tp_ui_image(ui, &app);
        } else if (note_mode) {
            char t[240];
            snprintf(t, sizeof t, "%s%s", app.items[0].title[0] ? app.items[0].title : "便签",
                     app.dirty ? " \xE2\x80\xA2" : "");
            if (strcmp(t, last_title) != 0) {
                snprintf(last_title, sizeof last_title, "%s", t);
                cui_app_set_title(NULL, last_title);
            }
            tp_ui_note(ui, &app);
        } else {
            tp_ui_list(ui, &app);
        }
        /* 每帧记下当前 placement；关窗后窗口已销毁，那时再查就拿不到了 */
        if (!shot) {
            cui_window_placement pl;
            if (cui_app_placement(win, &pl) && pl.width >= 200 && pl.height >= 150) {
                last_place = pl;
                have_last_place = true;
            }
        }
        frame_no++;
        if (copy_png && frame_no == 2) app.export_request = true;   /* 与菜单点击同一条路 */
        if (!shot) {
            if (app.export_request) {
                app.export_request = false;
                app.export_mode = true;     /* 下一帧无标题栏/底栏 */
                export_pending = true;
            } else if (app.export_mode && export_pending) {
                export_pending = false;
                app.export_mode = false;
                bool ok = copy_window_image(win, ui);
                app.copy_ok_at = cui_time(ui);
                app.copy_failed = !ok;
            }
        }
        if (copy_png && app.copy_ok_at > 0) {
            bool ok = !app.copy_failed;
            cui_app_destroy(win);
            return ok ? 0 : 1;
        }
        if (shot && ++drawn >= frames) break;
#ifdef _WIN32
        if (shot && click_x >= 0 && drawn == frames - 12)
            SendMessageA(g_self_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(click_x, click_y));
        if (shot && click_x >= 0 && g_self_hwnd && drawn == frames - 11)
            SendMessageA(g_self_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(click_x, click_y));
        if (shot && click_x >= 0 && g_self_hwnd && drawn == frames - 10)
            SendMessageA(g_self_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(click_x, click_y));
        if (shot && rclick_x >= 0 && drawn == frames - 12)
            SendMessageA(g_self_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(rclick_x, rclick_y));
        if (shot && rclick_x >= 0 && g_self_hwnd && drawn == frames - 11)
            SendMessageA(g_self_hwnd, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(rclick_x, rclick_y));
        if (shot && rclick_x >= 0 && g_self_hwnd && drawn == frames - 10)
            SendMessageA(g_self_hwnd, WM_RBUTTONUP, 0, MAKELPARAM(rclick_x, rclick_y));
#endif
        if (note_mode && focus_list && drawn == 15) {
            tp_focus_list_window();
            break;
        }
    }

    /* 关窗时兜底保存 */
    if (app.dirty) tp_save_body(&app);

    /* 图片窗口：放掉像素与纹理 */
    if (image_mode) {
        if (app.img_tex) cui_image_destroy(ui, app.img_tex);
        cui_image_free_pixels(app.img_px);
        free(app.img_rot_px);
    }

    /* 列表进程退出：注销热键、拿掉托盘图标 */
#ifdef _WIN32
    if (!note_mode && !shot && g_self_hwnd) {
        UnregisterHotKey(g_self_hwnd, TP_HOTKEY_ID);
        tray_remove(g_self_hwnd);
    }
#endif

    /* 窗口位置与大小（用运行中最后一帧的 placement） */
    if (!shot && have_last_place) tp_window_placement_save(app.root, wkey, &last_place);

    if (shot) {
        const cui_draw_data *dd = cui_get_draw_data(ui);
        int w = dd->width_px, h = dd->height_px;
        unsigned char *px = w > 0 && h > 0 ? calloc((size_t)w * h, 4) : NULL;
        bool ok = px && cui_app_screenshot(win, px, w, h) && cui_write_png(shot, px, w, h, w * 4);
        printf("%s %s  %dx%d px  frames=%d  backend=%s\n", ok ? "wrote" : "FAILED", shot, w, h, drawn,
               cui_app_backend(win) ? cui_app_backend(win) : "?");
        free(px);
        cui_app_destroy(win);
        return ok ? 0 : 1;
    }

    cui_app_destroy(win);
    return 0;
}
