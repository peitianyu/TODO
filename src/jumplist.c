/* 任务栏跳转列表：右键任务栏图标时，在菜单里直接列出「最近常用」的 6 条便签，点一下切过去。
 *
 * 做法（Windows 7+）：
 *   1. SetCurrentProcessExplicitAppUserModelID：给进程一个固定的 AppUserModelID。
 *      任务栏按它把窗口和已固定的快捷方式归成一组；不设的话只能拿到按 exe 路径
 *      隐式生成的 ID，没法和我们自己的跳转列表对上。
 *   2. 已固定的旧快捷方式里没有这个 ID → 启动时给 %APPDATA% 下指向本 exe 的
 *      .lnk 补上 System.AppUserModel.ID（相当于系统重新固定一次时写的内容）。
 *   3. ICustomDestinationList：BeginList → AppendCategory("最近常用", 6 个
 *      IShellLinkW，参数 --note "<路径>") → CommitList。
 *
 * 便签路径是系统代码页字节（见 store.c 的路径约定），标题是 UTF-8，转宽字符时
 * 注意分别用 CP_ACP / CP_UTF8。全部是尽力而为：任何一步失败都不影响界面。 */
#include "app.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <hstring.h>
#include <shobjidl.h>
#include <objectarray.h>
#include <propsys.h>
#include <wchar.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 固定值，别随便改：改了以后旧的固定快捷方式 / 跳转列表文件就对不上了
 * （启动时会自动给现有快捷方式补 ID，但用户删掉快捷方式重钉也一样）。 */
static const wchar_t k_aumid[] = L"Peitianyu.TodoPlus";

/* 不用 propkey.h 里的 PKEY_*：那些宏依赖 libuuid 里的 GUID 定义，
 * 这里手写两个用到的 PROPERTYKEY，减少链接依赖。 */
static const PROPERTYKEY k_pkey_appid = {
    { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5
}; /* PKEY_AppUserModel_ID */
static const PROPERTYKEY k_pkey_title = {
    { 0xF29F85E0, 0x4FF9, 0x1068, { 0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9 } }, 2
}; /* PKEY_Title（跳转列表条目显示的名字） */

static bool g_com;   /* CoInitializeEx 成功：后面的 COM 调用才合法 */

static bool pv_str(PROPVARIANT *pv, const wchar_t *s) {
    memset(pv, 0, sizeof *pv);
    pv->vt = VT_LPWSTR;
    size_t n = wcslen(s) + 1;
    pv->pwszVal = (LPWSTR)CoTaskMemAlloc(n * sizeof(wchar_t));
    if (!pv->pwszVal) {
        pv->vt = VT_EMPTY;
        return false;
    }
    memcpy(pv->pwszVal, s, n * sizeof(wchar_t));
    return true;
}

/* 给一个 .lnk 补上 AppUserModel.ID（目标不是本 exe 就跳过） */
static void patch_lnk(const wchar_t *lnk, const wchar_t *exe_w) {
    IShellLinkW *psl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&psl)))
        return;
    IPersistFile *ppf = NULL;
    if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf))) {
        if (SUCCEEDED(ppf->lpVtbl->Load(ppf, lnk, STGM_READ))) {
            wchar_t target[MAX_PATH];
            target[0] = 0;
            if (SUCCEEDED(psl->lpVtbl->GetPath(psl, target, MAX_PATH, NULL, 0)) &&
                _wcsicmp(target, exe_w) == 0) {
                IPropertyStore *pps = NULL;
                if (SUCCEEDED(SHGetPropertyStoreFromParsingName(lnk, NULL, GPS_READWRITE,
                                                                &IID_IPropertyStore,
                                                                (void **)&pps))) {
                    bool same = false;
                    PROPVARIANT cur;
                    memset(&cur, 0, sizeof cur);
                    if (SUCCEEDED(pps->lpVtbl->GetValue(pps, &k_pkey_appid, &cur))) {
                        if (cur.vt == VT_LPWSTR && cur.pwszVal &&
                            wcscmp(cur.pwszVal, k_aumid) == 0)
                            same = true;
                        PropVariantClear(&cur);
                    }
                    if (!same) {
                        PROPVARIANT want;
                        if (pv_str(&want, k_aumid)) {
                            if (SUCCEEDED(pps->lpVtbl->SetValue(pps, &k_pkey_appid, &want)))
                                pps->lpVtbl->Commit(pps);
                            PropVariantClear(&want);
                        }
                    }
                    pps->lpVtbl->Release(pps);
                }
            }
        }
        ppf->lpVtbl->Release(ppf);
    }
    psl->lpVtbl->Release(psl);
}

static void patch_lnks_in(const wchar_t *dir, const wchar_t *exe_w, int depth) {
    if (!dir || !dir[0] || depth < 0) return;
    wchar_t pat[MAX_PATH * 2];
    swprintf(pat, sizeof pat / sizeof pat[0], L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        wchar_t full[MAX_PATH * 2];
        swprintf(full, sizeof full / sizeof full[0], L"%ls\\%ls", dir, fd.cFileName);
        size_t n = wcslen(fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0) patch_lnks_in(full, exe_w, depth - 1);
        } else if (n > 4 && _wcsicmp(fd.cFileName + n - 4, L".lnk") == 0) {
            patch_lnk(full, exe_w);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* 任务栏固定目录的时间戳：固定 / 取消固定 / 改名会改它，用来判断要不要重扫 */
static long long dir_stamp(const wchar_t *dir) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(dir, GetFileExInfoStandard, &d)) return 0;
    ULARGE_INTEGER u;
    u.LowPart = d.ftLastWriteTime.dwLowDateTime;
    u.HighPart = d.ftLastWriteTime.dwHighDateTime;
    return (long long)u.QuadPart;
}

/* <root>/state/jumplist.txt：记「上次补 ID 时的 exe 路径 + 任务栏固定目录时间戳」。
 * 一样就跳过扫描（每次启动省几十毫秒）；用户重新固定 / 取消固定后时间戳变了会再扫。 */
static bool jump_state_file(char *dir, size_t dcap, char *file, size_t fcap) {
    char base[TP_PATH_CAP];
    const char *env = getenv("TODOPLUS_DIR");
    if (env && env[0]) {
        snprintf(base, sizeof base, "%s", env);
    } else {
        char exe[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, exe, (DWORD)sizeof exe);
        if (!n || n >= sizeof exe) return false;
        char *s1 = strrchr(exe, '\\'), *s2 = strrchr(exe, '/');
        char *slash = s1 > s2 ? s1 : s2;
        if (!slash || slash == exe + 2) return false;
        *slash = 0;
        snprintf(base, sizeof base, "%s", exe);
    }
    if (dir) snprintf(dir, dcap, "%.430s/state", base);
    if (file) snprintf(file, fcap, "%.430s/state/jumplist.txt", base);
    return true;
}

/* 任务栏固定项里指向本 exe 的快捷方式：补上同一个 AppUserModelID。
 * 只扫任务栏固定目录（扁平）；开始菜单 / 桌面快捷方式不参与任务栏分组，不用管。 */
static void patch_shortcuts(void) {
    wchar_t exe_w[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe_w, (DWORD)(sizeof exe_w / sizeof exe_w[0]));
    if (!n || n >= sizeof exe_w / sizeof exe_w[0]) return;
    wchar_t appdata[MAX_PATH];
    if (!GetEnvironmentVariableW(L"APPDATA", appdata, (DWORD)(sizeof appdata / sizeof appdata[0])) ||
        !appdata[0])
        return;
    wchar_t dir[MAX_PATH * 2];
    swprintf(dir, sizeof dir / sizeof dir[0],
             L"%ls\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar", appdata);

    char exe_a[MAX_PATH];
    DWORD an = GetModuleFileNameA(NULL, exe_a, (DWORD)sizeof exe_a);
    if (!an || an >= sizeof exe_a) return;
    long long stamp = dir_stamp(dir);

    char state_dir[TP_PATH_CAP], state_file[TP_PATH_CAP];
    bool have_state = jump_state_file(state_dir, sizeof state_dir, state_file, sizeof state_file);
    if (have_state) {
        FILE *f = fopen(state_file, "rb");
        if (f) {
            char line[TP_PATH_CAP + 64];
            bool skip = false;
            if (fgets(line, sizeof line, f)) {
                size_t ln = strlen(line);
                while (ln && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) line[--ln] = 0;
                char *tab = strrchr(line, '\t');   /* 路径里可能有空格，从右侧找分隔符 */
                if (tab) {
                    *tab = 0;
                    if (atoll(tab + 1) == stamp && strcmp(line, exe_a) == 0) skip = true;
                }
            }
            fclose(f);
            if (skip) return;
        }
    }

    patch_lnks_in(dir, exe_w, 0);

    if (have_state && tp_ensure_dir(state_dir)) {
        FILE *f = fopen(state_file, "wb");
        if (f) {
            fprintf(f, "%s\t%lld\n", exe_a, stamp);
            fclose(f);
        }
    }
}

void tp_jumplist_init(void) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    g_com = SUCCEEDED(hr);
    SetCurrentProcessExplicitAppUserModelID(k_aumid);
    if (g_com) patch_shortcuts();
}

/* 一个跳转列表条目：点它就用 --note "<路径>" 再开本 exe */
static IShellLinkW *make_note_link(const wchar_t *exe_w, const char *path_ansi,
                                   const char *title_u8) {
    wchar_t path_w[TP_PATH_CAP], title_w[TP_TITLE_CAP], arg_w[TP_PATH_CAP + 32];
    if (!MultiByteToWideChar(CP_ACP, 0, path_ansi, -1, path_w,
                             (int)(sizeof path_w / sizeof path_w[0])))
        return NULL;
    if (!MultiByteToWideChar(CP_UTF8, 0, title_u8, -1, title_w,
                             (int)(sizeof title_w / sizeof title_w[0])))
        title_w[0] = 0;
    swprintf(arg_w, sizeof arg_w / sizeof arg_w[0], L"--note \"%ls\"", path_w);

    wchar_t work_w[MAX_PATH];
    wcscpy(work_w, exe_w);
    wchar_t *slash = wcsrchr(work_w, L'\\');
    if (slash) *slash = 0;

    IShellLinkW *psl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&psl)))
        return NULL;
    psl->lpVtbl->SetPath(psl, exe_w);
    psl->lpVtbl->SetArguments(psl, arg_w);
    if (title_w[0]) psl->lpVtbl->SetDescription(psl, title_w);
    psl->lpVtbl->SetWorkingDirectory(psl, work_w);
    psl->lpVtbl->SetIconLocation(psl, exe_w, 0);

    /* 跳转列表里显示的名字取 PKEY_Title（SetDescription 只在某些位置生效） */
    if (title_w[0]) {
        IPropertyStore *pps = NULL;
        if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPropertyStore, (void **)&pps))) {
            PROPVARIANT pv;
            if (pv_str(&pv, title_w)) {
                pps->lpVtbl->SetValue(pps, &k_pkey_title, &pv);
                pps->lpVtbl->Commit(pps);
                PropVariantClear(&pv);
            }
            pps->lpVtbl->Release(pps);
        }
    }
    return psl;
}

void tp_jumplist_update(void) {
    if (!g_com) return;
    wchar_t exe_w[MAX_PATH];
    DWORD en = GetModuleFileNameW(NULL, exe_w, (DWORD)(sizeof exe_w / sizeof exe_w[0]));
    if (!en || en >= sizeof exe_w / sizeof exe_w[0]) return;

    char paths[TP_JUMP_LIMIT][TP_PATH_CAP], titles[TP_JUMP_LIMIT][TP_TITLE_CAP];
    int count = tp_recent_list(TP_JUMP_LIMIT, paths, titles);

    ICustomDestinationList *pcdl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC_SERVER,
                                &IID_ICustomDestinationList, (void **)&pcdl)))
        return;

    UINT min_slots = 0;
    IObjectArray *removed = NULL;
    if (FAILED(pcdl->lpVtbl->BeginList(pcdl, &min_slots, &IID_IObjectArray, (void **)&removed))) {
        pcdl->lpVtbl->Release(pcdl);
        return;
    }

    if (count > 0) {
        IObjectCollection *poc = NULL;
        if (SUCCEEDED(CoCreateInstance(&CLSID_EnumerableObjectCollection, NULL,
                                       CLSCTX_INPROC_SERVER, &IID_IObjectCollection,
                                       (void **)&poc))) {
            int added = 0;
            for (int i = 0; i < count; i++) {
                IShellLinkW *psl = make_note_link(exe_w, paths[i], titles[i]);
                if (!psl) continue;
                if (SUCCEEDED(poc->lpVtbl->AddObject(poc, (IUnknown *)psl))) added++;
                psl->lpVtbl->Release(psl);
            }
            if (added > 0) {
                IObjectArray *poa = NULL;
                if (SUCCEEDED(poc->lpVtbl->QueryInterface(poc, &IID_IObjectArray, (void **)&poa))) {
                    pcdl->lpVtbl->AppendCategory(pcdl, L"最近常用", poa);
                    poa->lpVtbl->Release(poa);
                }
            }
            poc->lpVtbl->Release(poc);
        }
    }

    pcdl->lpVtbl->CommitList(pcdl);
    if (removed) removed->lpVtbl->Release(removed);
    pcdl->lpVtbl->Release(pcdl);
}

#else

void tp_jumplist_init(void) {}
void tp_jumplist_update(void) {}

#endif
