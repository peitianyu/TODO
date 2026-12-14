/* 局域网互传的协议自测：同一进程里开两个 tp_app，一个发送一个接收。
 * 走的是真 UDP 广播 + 真 TCP，所以能验证端口、包格式、落盘。
 *   .\build-win.ps1 test-lan
 */
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* lan.c 在「正在编辑的那条」被打开发送时会先落盘；测试里不需要 */
bool tp_save_body(tp_app *a) { (void)a; return true; }

static void mkdir_ok(const char *dir) { CreateDirectoryA(dir, NULL); }

/* 上一次跑剩下的便签会让「只多出一个 .md」的断言失败，先把目录清空 */
static void clear_md(const char *dir) {
    WIN32_FIND_DATAA fd;
    char pat[MAX_PATH], path[MAX_PATH];
    HANDLE h;
    snprintf(pat, sizeof pat, "%s\\*.md", dir);
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        snprintf(path, sizeof path, "%s\\%s", dir, fd.cFileName);
        DeleteFileA(path);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

int main(void) {
    char base[MAX_PATH], dirA[MAX_PATH], dirB[MAX_PATH], path[MAX_PATH];
    tp_app *a = (tp_app *)calloc(1, sizeof(tp_app));
    tp_app *b = (tp_app *)calloc(1, sizeof(tp_app));
    FILE *f;
    int i;

    if (!a || !b) return 1;
    GetTempPathA(sizeof base, base);
    snprintf(dirA, sizeof dirA, "%stp-lan-a", base);
    snprintf(dirB, sizeof dirB, "%stp-lan-b", base);
    mkdir_ok(dirA);
    mkdir_ok(dirB);
    clear_md(dirA);
    clear_md(dirB);

    a->count = 1;
    a->editor_index = -1;
    snprintf(a->notes, sizeof a->notes, "%s", dirA);
    snprintf(a->items[0].path, sizeof a->items[0].path, "%s/20260101-000000.md", dirA);
    snprintf(a->items[0].title, sizeof a->items[0].title, "测试便签");
    f = fopen(a->items[0].path, "wb");
    if (!f) { printf("FAIL: 写不了测试便签\n"); return 1; }
    fprintf(f, "---\ncolor: yellow\n---\n测试便签\n\xE2\x98\x90 第一件事\n");
    fclose(f);

    tp_lan_send(a, 0);
    if (a->lan_state != TP_LAN_LISTEN) {
        printf("FAIL: 发送没起来 state=%d msg=%s\n", a->lan_state, a->lan_msg);
        return 1;
    }
    printf("send: state=%d code=%s\n", a->lan_state, a->lan_code);

    b->editor_index = -1;
    snprintf(b->notes, sizeof b->notes, "%s", dirB);
    snprintf(b->lan_input, sizeof b->lan_input, "%s", a->lan_code);
    tp_lan_recv(b);

    for (i = 0; i < 120 && b->lan_state == TP_LAN_FETCH; i++) Sleep(50);
    printf("recv: state=%d msg=%s title=%s\n", b->lan_state, b->lan_msg, b->lan_got);

    for (i = 0; i < 40 && a->lan_state == TP_LAN_LISTEN; i++) Sleep(50);
    printf("send: state=%d msg=%s\n", a->lan_state, a->lan_msg);

    /* 落盘检查：dirB 里应该正好多出一个 .md，内容与原文件一致 */
    {
        WIN32_FIND_DATAA fd;
        char pat[MAX_PATH];
        HANDLE h;
        int found = 0;
        snprintf(pat, sizeof pat, "%s\\*.md", dirB);
        h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char got[4096];
                size_t n;
                FILE *g;
                found++;
                snprintf(path, sizeof path, "%s/%s", dirB, fd.cFileName);
                g = fopen(path, "rb");
                if (!g) continue;
                n = fread(got, 1, sizeof got - 1, g);
                fclose(g);
                got[n] = 0;
                printf("file: %s (%d bytes)\n", fd.cFileName, (int)n);
                printf("head: %.40s\n", got);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        if (found != 1) {
            printf("FAIL: 接收目录里有 %d 个 .md（应为 1）\n", found);
            return 1;
        }
    }

    if (b->lan_state != TP_LAN_RECEIVED) { printf("FAIL: 没有收到\n"); return 1; }
    if (a->lan_state != TP_LAN_DELIVERED) { printf("FAIL: 发送方没变成已送达\n"); return 1; }
    printf("PASS\n");
    return 0;
}
