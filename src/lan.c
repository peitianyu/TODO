/* 局域网便签互传（仅 Windows）：一次投递一份便签，5 位码，2 分钟内有效。
 *
 *   发送方：点「发送到局域网」→ 随机 5 位码，临时监听 TCP 120 秒
 *   接收方：输入这 5 位码 → UDP 广播找「谁有这个码」→ 命中者回自己的端口
 *           → 接收方主动 TCP 连过去拉走正文 → 落进 notes\
 *
 * 接收方全程只做 TCP 客户端（出站连接），不需要对局域网开门；
 * 发送方也只在「发送」窗口期内监听，送达 / 超时 / 取消就关端口。
 * 5 位码只用来防误收，不加密、不防抓包；错误 3 次直接销毁这次会话。
 *
 * 线程约定与 update.c 相同：网络线程只写 tp_app 里的 lan_state / lan_msg /
 * lan_got，界面每帧读，不加锁。
 */
#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#define LAN_TCP_PORT 47823
#define LAN_UDP_PORT 47824
#define LAN_SECONDS  120
#define LAN_MAX      (TP_BODY_CAP + TP_FRONT_CAP)
#define LAN_NAME     40

typedef struct {
    tp_app *a;
    char code[8];                 /* 5 位码 */
    char own[LAN_NAME];           /* 本机显示名（计算机名） */
    volatile int cancel;          /* 主线程置 1：线程尽快退出 */
    time_t until;                 /* 发送会话截止 */
    char *payload;                /* 发送方：便签全文（线程负责释放） */
    int   plen;
    unsigned int ip;              /* 接收方：命中的对方地址 */
    unsigned short port;
} lan_ctx;

/* 正在等待的发送会话：取消时要通知它 */
static lan_ctx *volatile g_sending;

static unsigned int rd32(const unsigned char *b) {
    return ((unsigned int)b[0] << 24) | ((unsigned int)b[1] << 16) |
           ((unsigned int)b[2] << 8) | b[3];
}

static void wr32(unsigned char *b, unsigned int v) {
    b[0] = (unsigned char)(v >> 24);
    b[1] = (unsigned char)(v >> 16);
    b[2] = (unsigned char)(v >> 8);
    b[3] = (unsigned char)v;
}

static bool send_all(SOCKET s, const void *buf, int n) {
    const char *p = (const char *)buf;
    while (n > 0) {
        int k = send(s, p, n, 0);
        if (k <= 0) return false;
        p += k;
        n -= k;
    }
    return true;
}

static int recv_all(SOCKET s, void *buf, int n) {
    char *p = (char *)buf;
    int got = 0;
    while (got < n) {
        int k = recv(s, p + got, n - got, 0);
        if (k <= 0) return got;
        got += k;
    }
    return got;
}

/* 界面上显示的名字：默认就用计算机名，够区分同一网络里的几台机器 */
static void own_name(char *out, size_t cap) {
    char host[64] = "";
    DWORD n = (DWORD)sizeof host;
    if (GetComputerNameA(host, &n) && host[0]) snprintf(out, cap, "%s", host);
    else snprintf(out, cap, "便签");
}

static void set_state(lan_ctx *c, int state, const char *msg) {
    if (msg) snprintf(c->a->lan_msg, sizeof c->a->lan_msg, "%s", msg);
    c->a->lan_state = state;
}

/* ---- 发送方 ------------------------------------------------------------- */

static DWORD WINAPI send_thread(LPVOID param) {
    lan_ctx *c = (lan_ctx *)param;
    SOCKET tcp = INVALID_SOCKET, udp = INVALID_SOCKET;
    bool wsa_ok = false;
    WSADATA wsa;
    SOCKADDR_IN ta, ua;
    u_long nb = 1;
    int one = 1;
    int wrong = 0;
    bool delivered = false;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        set_state(c, TP_LAN_FAILED, "网络初始化失败");
        goto done;
    }
    wsa_ok = true;

    tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (tcp == INVALID_SOCKET || udp == INVALID_SOCKET) {
        set_state(c, TP_LAN_FAILED, "建不了网络套接字");
        goto done;
    }

    memset(&ta, 0, sizeof ta);
    ta.sin_family = AF_INET;
    ta.sin_addr.s_addr = INADDR_ANY;
    ta.sin_port = htons(LAN_TCP_PORT);
    ua = ta;
    ua.sin_port = htons(LAN_UDP_PORT);

    setsockopt(tcp, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    if (bind(tcp, (SOCKADDR *)&ta, sizeof ta) != 0 || listen(tcp, 2) != 0) {
        set_state(c, TP_LAN_FAILED, "打不开端口 47823（另一个窗口正在发送，或防火墙拦住了）");
        goto done;
    }
    if (bind(udp, (SOCKADDR *)&ua, sizeof ua) != 0) {
        set_state(c, TP_LAN_FAILED, "打不开端口 47824（防火墙拦住了？）");
        goto done;
    }
    ioctlsocket(tcp, FIONBIO, &nb);
    ioctlsocket(udp, FIONBIO, &nb);

    while (!c->cancel && time(NULL) < c->until) {
        fd_set rf;
        struct timeval tv;
        FD_ZERO(&rf);
        FD_SET(tcp, &rf);
        FD_SET(udp, &rf);
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        if (select(0, &rf, NULL, NULL, &tv) <= 0) continue;

        /* 有人在找这个码：回「我这儿有，端口多少，我叫什么」 */
        if (FD_ISSET(udp, &rf)) {
            unsigned char buf[LAN_NAME + 16];
            SOCKADDR_IN from;
            int fl = (int)sizeof from;
            int n = recvfrom(udp, (char *)buf, (int)sizeof buf, 0, (SOCKADDR *)&from, &fl);
            if (n >= 9 && memcmp(buf, "TPQ1", 4) == 0 && memcmp(buf + 4, c->code, 5) == 0) {
                unsigned char out[LAN_NAME + 16];
                int nl = (int)strlen(c->own);
                memcpy(out, "TPA1", 4);
                wr32(out + 4, (unsigned int)LAN_TCP_PORT);
                out[8] = (unsigned char)nl;
                memcpy(out + 9, c->own, (size_t)nl);
                sendto(udp, (char *)out, 9 + nl, 0, (SOCKADDR *)&from, fl);
            }
        }

        /* 有人来取正文 */
        if (FD_ISSET(tcp, &rf)) {
            SOCKADDR_IN from;
            int fl = (int)sizeof from;
            SOCKET s = accept(tcp, (SOCKADDR *)&from, &fl);
            unsigned char hdr[9];
            if (s == INVALID_SOCKET) continue;
            {
                DWORD tmo = 3000;
                setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof tmo);
                setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof tmo);
            }
            if (recv_all(s, hdr, 9) == 9 && memcmp(hdr, "TPG1", 4) == 0 &&
                memcmp(hdr + 4, c->code, 5) == 0) {
                unsigned char *out = (unsigned char *)malloc((size_t)c->plen + 8);
                bool ok = false;
                if (out) {
                    memcpy(out, "TPD1", 4);
                    wr32(out + 4, (unsigned int)c->plen);
                    memcpy(out + 8, c->payload, (size_t)c->plen);
                    ok = send_all(s, out, c->plen + 8);
                    free(out);
                }
                shutdown(s, SD_BOTH);
                closesocket(s);
                if (ok) {
                    delivered = true;
                    break;
                }
            } else {
                static const unsigned char err[5] = { 'T', 'P', 'E', '1', 1 };
                send_all(s, err, 5);
                shutdown(s, SD_BOTH);
                closesocket(s);
                if (++wrong >= 3) {
                    set_state(c, TP_LAN_FAILED, "验证码输错 3 次，这次发送已作废");
                    goto done;
                }
            }
        }
    }

    if (delivered) set_state(c, TP_LAN_DELIVERED, "对方已经收下");
    else if (!c->cancel) set_state(c, TP_LAN_FAILED, "已超时：2 分钟内没有人来接收");

done:
    if (tcp != INVALID_SOCKET) closesocket(tcp);
    if (udp != INVALID_SOCKET) closesocket(udp);
    if (wsa_ok) WSACleanup();
    g_sending = NULL;
    free(c->payload);
    free(c);
    return 0;
}

/* ---- 接收方 ------------------------------------------------------------- */

/* 从便签正文里取第一行做标题（跳过 front matter），给界面提示用 */
static void note_title(const char *data, char *out, size_t cap) {
    const char *s = data;
    size_t i = 0;
    out[0] = 0;
    if (!s) return;
    if (strncmp(s, "---", 3) == 0) {
        s += 3;
        while (*s) {
            if (strncmp(s, "---", 3) == 0) {
                s += 3;
                break;
            }
            s = strchr(s, '\n');
            if (!s) break;
            s++;
        }
    }
    while (*s == '\r' || *s == '\n') s++;
    while (s[i] && s[i] != '\r' && s[i] != '\n' && i + 1 < cap) {
        out[i] = s[i];
        i++;
    }
    out[i] = 0;
}

/* 写进 notes\：文件名用当前时间戳，同名加 -2、-3…，绝不覆盖已有便签 */
static bool save_note(tp_app *a, const char *data, int len) {
    time_t t = time(NULL);
    struct tm *tmv = localtime(&t);
    char stamp[32], path[TP_PATH_CAP];
    FILE *f;
    size_t w;
    int i;

    if (!tmv) return false;
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", tmv);
    snprintf(path, sizeof path, "%.400s/%.40s.md", a->notes, stamp);
    for (i = 2; i < 100; i++) {
        f = fopen(path, "rb");
        if (!f) break;
        fclose(f);
        snprintf(path, sizeof path, "%.400s/%.40s-%d.md", a->notes, stamp, i);
    }
    f = fopen(path, "wb");
    if (!f) return false;
    w = fwrite(data, 1, (size_t)len, f);
    fclose(f);
    return w == (size_t)len;
}

static DWORD WINAPI recv_thread(LPVOID param) {
    lan_ctx *c = (lan_ctx *)param;
    tp_app *a = c->a;
    SOCKET u = INVALID_SOCKET, s = INVALID_SOCKET;
    bool wsa_ok = false;
    WSADATA wsa;
    unsigned char q[LAN_NAME + 16];
    SOCKADDR_IN to;
    int nl, i;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        set_state(c, TP_LAN_FAILED, "网络初始化失败");
        goto done;
    }
    wsa_ok = true;

    u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u == INVALID_SOCKET) {
        set_state(c, TP_LAN_FAILED, "建不了网络套接字");
        goto done;
    }
    {
        int bc = 1;
        SOCKADDR_IN me;
        setsockopt(u, SOL_SOCKET, SO_BROADCAST, (const char *)&bc, sizeof bc);
        memset(&me, 0, sizeof me);
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = INADDR_ANY;
        me.sin_port = 0;
        bind(u, (SOCKADDR *)&me, sizeof me);
    }

    nl = (int)strlen(c->own);
    memcpy(q, "TPQ1", 4);
    memcpy(q + 4, c->code, 5);
    q[9] = (unsigned char)nl;
    memcpy(q + 10, c->own, (size_t)nl);

    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(LAN_UDP_PORT);
    to.sin_addr.s_addr = INADDR_BROADCAST;

    /* 广播太容易丢，问三次，每次等 0.4 秒 */
    for (i = 0; i < 3 && !c->cancel; i++) {
        fd_set rf;
        struct timeval tv;
        sendto(u, (const char *)q, 10 + nl, 0, (SOCKADDR *)&to, sizeof to);
        FD_ZERO(&rf);
        FD_SET(u, &rf);
        tv.tv_sec = 0;
        tv.tv_usec = 400000;
        if (select(0, &rf, NULL, NULL, &tv) > 0) {
            SOCKADDR_IN from;
            int fl = (int)sizeof from;
            unsigned char buf[LAN_NAME + 16];
            int n = recvfrom(u, (char *)buf, (int)sizeof buf, 0, (SOCKADDR *)&from, &fl);
            if (n >= 9 && memcmp(buf, "TPA1", 4) == 0) {
                c->ip = from.sin_addr.s_addr;
                c->port = (unsigned short)rd32(buf + 4);
                break;
            }
        }
    }
    if (!c->ip) {
        if (!c->cancel)
            set_state(c, TP_LAN_FAILED, "没找到对方（码不对、已超时，或不在同一个网络）");
        goto done;
    }

    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        set_state(c, TP_LAN_FAILED, "建不了网络套接字");
        goto done;
    }
    {
        SOCKADDR_IN sa;
        DWORD tmo = 4000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof tmo);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof tmo);
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = c->ip;
        sa.sin_port = htons(c->port);
        if (connect(s, (SOCKADDR *)&sa, sizeof sa) != 0) {
            set_state(c, TP_LAN_FAILED, "对方没响应（可能是防火墙）");
            goto done;
        }
    }
    {
        unsigned char req[9];
        unsigned char hdr[8];
        unsigned int len;
        char *buf;
        memcpy(req, "TPG1", 4);
        memcpy(req + 4, c->code, 5);
        if (!send_all(s, req, 9)) {
            set_state(c, TP_LAN_FAILED, "对方没响应（可能是防火墙）");
            goto done;
        }
        if (recv_all(s, hdr, 8) != 8) {
            set_state(c, TP_LAN_FAILED, "对方没把内容发过来");
            goto done;
        }
        if (memcmp(hdr, "TPE1", 4) == 0) {
            set_state(c, TP_LAN_FAILED, "验证码不对");
            goto done;
        }
        if (memcmp(hdr, "TPD1", 4) != 0) {
            set_state(c, TP_LAN_FAILED, "对方的回复看不懂");
            goto done;
        }
        len = rd32(hdr + 4);
        if (len == 0 || len > LAN_MAX) {
            set_state(c, TP_LAN_FAILED, "内容大小不对");
            goto done;
        }
        buf = (char *)malloc((size_t)len + 1);
        if (!buf) {
            set_state(c, TP_LAN_FAILED, "内存不够");
            goto done;
        }
        if (recv_all(s, buf, (int)len) != (int)len) {
            free(buf);
            set_state(c, TP_LAN_FAILED, "内容没传完");
            goto done;
        }
        buf[len] = 0;
        if (!save_note(a, buf, (int)len)) {
            free(buf);
            set_state(c, TP_LAN_FAILED, "收下来了，但写不进 notes 目录");
            goto done;
        }
        note_title(buf, a->lan_got, sizeof a->lan_got);
        free(buf);
        set_state(c, TP_LAN_RECEIVED, "已经存进便签列表");
    }

done:
    if (u != INVALID_SOCKET) closesocket(u);
    if (s != INVALID_SOCKET) closesocket(s);
    if (wsa_ok) WSACleanup();
    free(c);
    return 0;
}

/* ---- 主线程接口 --------------------------------------------------------- */

void tp_lan_send(tp_app *a, int index) {
    FILE *f;
    long size;
    char *payload;
    lan_ctx *c;
    HANDLE h;

    if (index < 0 || index >= a->count) return;
    if (a->lan_state == TP_LAN_LISTEN || a->lan_state == TP_LAN_FETCH) return;

    /* 正在编辑这一条：先把正文落盘，发出去的是磁盘上的最终内容 */
    if (index == a->editor_index && a->dirty) tp_save_body(a);

    f = fopen(a->items[index].path, "rb");
    if (!f) {
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "便签文件打不开");
        return;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > LAN_MAX) {
        fclose(f);
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "便签是空的，或者太大");
        return;
    }
    payload = (char *)malloc((size_t)size + 1);
    if (!payload || fread(payload, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(payload);
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "便签读不出来");
        return;
    }
    fclose(f);
    payload[size] = 0;

    c = (lan_ctx *)calloc(1, sizeof *c);
    if (!c) {
        free(payload);
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "内存不够");
        return;
    }

    srand((unsigned)(GetTickCount() ^ GetCurrentProcessId() ^ (unsigned)time(NULL)));
    snprintf(a->lan_code, sizeof a->lan_code, "%05d", rand() % 100000);

    c->a = a;
    c->payload = payload;
    c->plen = (int)size;
    c->until = time(NULL) + LAN_SECONDS;
    snprintf(c->code, sizeof c->code, "%s", a->lan_code);
    own_name(c->own, sizeof c->own);

    snprintf(a->lan_got, sizeof a->lan_got, "%s", a->items[index].title);
    snprintf(a->lan_msg, sizeof a->lan_msg, "等对方在另一台电脑上输入这个码");
    a->lan_until = (double)c->until;
    a->lan_state = TP_LAN_LISTEN;
    g_sending = c;

    h = CreateThread(NULL, 0, send_thread, c, 0, NULL);
    if (h) {
        CloseHandle(h);
    } else {
        g_sending = NULL;
        free(c->payload);
        free(c);
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "起不了网络线程");
    }
}

void tp_lan_cancel(tp_app *a) {
    (void)a;
    if (g_sending) g_sending->cancel = 1;
    g_sending = NULL;   /* 线程自己会释放上下文 */
}

void tp_lan_recv(tp_app *a) {
    lan_ctx *c;
    HANDLE h;

    if (a->lan_state == TP_LAN_FETCH) return;
    if (strlen(a->lan_input) != 5) {
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "请输入 5 位数字");
        return;
    }
    c = (lan_ctx *)calloc(1, sizeof *c);
    if (!c) {
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "内存不够");
        return;
    }
    c->a = a;
    snprintf(c->code, sizeof c->code, "%s", a->lan_input);
    own_name(c->own, sizeof c->own);

    a->lan_state = TP_LAN_FETCH;
    snprintf(a->lan_msg, sizeof a->lan_msg, "正在同一网络里找…");
    h = CreateThread(NULL, 0, recv_thread, c, 0, NULL);
    if (h) CloseHandle(h);
    else {
        free(c);
        a->lan_state = TP_LAN_FAILED;
        snprintf(a->lan_msg, sizeof a->lan_msg, "起不了网络线程");
    }
}

#else   /* !_WIN32：别的平台不做局域网互传 */

void tp_lan_send(tp_app *a, int index) {
    (void)index;
    a->lan_state = TP_LAN_FAILED;
    snprintf(a->lan_msg, sizeof a->lan_msg, "只有 Windows 版支持局域网互传");
}

void tp_lan_cancel(tp_app *a) { (void)a; }

void tp_lan_recv(tp_app *a) {
    a->lan_state = TP_LAN_FAILED;
    snprintf(a->lan_msg, sizeof a->lan_msg, "只有 Windows 版支持局域网互传");
}

#endif
