/* Todo+ 便签版：共享类型与接口。 */
#ifndef TP_APP_H
#define TP_APP_H

#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdbool.h>
#include <stddef.h>

#define TP_MAX_NOTES 512
#define TP_BODY_CAP  (512 * 1024)
#define TP_PATH_CAP  512
#define TP_TITLE_CAP 160
#define TP_PREV_CAP  256
#define TP_FRONT_CAP 1024
#define TP_CAT_MAX   12
#define TP_CAT_LEN   64
#define TP_TAG_LEN   24    /* 单个标签（不含 #） */
#define TP_NOTE_TAGS 8     /* 每条便签最多记几个标签 */
#define TP_TAGS_MAX  24    /* 列表顶部最多显示几个标签 */

/* 应用版本：改这里时同步 src/app.rc 的 FILEVERSION（scripts/release.ps1 核对两边） */
#define TP_APP_VERSION "1.9.0"
/* 检查更新走的仓库与 release 里的程序附件名 */
#define TP_REPO_SLUG   "peitianyu/TODO"
#define TP_UPDATE_ASSET "app.exe"

/* 分类筛选：-1 全部，-2 未分类，0..cat_count-1 对应 cats[i]（归档）/
 * note_cats[i]（便签视图） */
#define TP_CAT_ALL    (-1)
#define TP_CAT_NONE   (-2)
/* 列表当前显示的目录：便签 / 归档 / 回收站 */
enum { TP_VIEW_NOTES = 0, TP_VIEW_ARCHIVE = 1, TP_VIEW_TRASH = 2 };
/* 右键菜单选的动作（延后到列表循环结束后执行） */
enum { TP_ACT_NONE = 0, TP_ACT_PIN, TP_ACT_ARCHIVE, TP_ACT_UNARCHIVE, TP_ACT_RESTORE, TP_ACT_DELETE };
enum { TP_YELLOW = 0, TP_GREEN, TP_PINK, TP_PURPLE, TP_BLUE, TP_GRAY, TP_COLOR_COUNT };

typedef struct {
    char path[TP_PATH_CAP];
    char name[96];
    char title[TP_TITLE_CAP];
    char preview[TP_PREV_CAP];
    char cat[TP_CAT_LEN];             /* 分类：便签视图取 front matter 的 category:，
                                       * 归档视图取目录名（空 = 未分类） */
    char tags[TP_NOTE_TAGS][TP_TAG_LEN]; /* 正文里的 #标签（去重） */
    int  tag_count;
    int  open_tasks;
    int  done_tasks;
    long long mtime;
    double order;                     /* 手动排序：front matter 的 order:（没排过时 has_order = false） */
    bool has_order;                   /* 有没有手动排过序（拖拽重排落盘后为 true） */
    int  color;
    bool pinned;                      /* 列表置顶：只是排序，排到最前 */
    bool ontop;                       /* 窗口钉住：便签窗口总在最上层 */
    bool due_today;                   /* 有未完成任务今天到期 */
    bool overdue;                     /* 有未完成任务已过期 */
    bool est_over;                    /* 有计时中的任务超过预计耗时 */
    bool sticker;                     /* 桌面贴纸形态（存 front matter 的 sticker） */
    int  opacity;                     /* 窗口透明度百分比（0 = 没设，按 100 算） */
} tp_note;

typedef struct {
    char root[TP_PATH_CAP];
    char notes[TP_PATH_CAP];
    /* 同一个便签目录的 UTF-8 版：CUI 的图片解码按 UTF-8 认路径，
     * 便签目录含中文时（分类子目录常带中文）不能直接用 notes 拼图片路径 */
    char notes8[TP_PATH_CAP];
    char trash[TP_PATH_CAP];
    char archive[TP_PATH_CAP];
    int  view;                        /* TP_VIEW_NOTES / TP_VIEW_ARCHIVE / TP_VIEW_TRASH */
    char cats[TP_CAT_MAX][TP_CAT_LEN]; /* 归档分类（UTF-8，给界面用） */
    char cat_dir[TP_CAT_MAX][TP_CAT_LEN]; /* 同名目录的真实名字（Windows 是 ANSI） */
    int  cat_count;    int  cat_filter;                  /* TP_CAT_ALL / TP_CAT_NONE / 分类下标 */
    /* 便签视图的分类：front matter 里 category: 的合集（去重排序），给顶部 chips */
    char note_cats[TP_CAT_MAX][TP_CAT_LEN];
    int  note_cat_count;
    int  note_none_count;             /* 没写分类的便签条数（决定要不要出「未分类」chip） */
    int  ctx_index;                   /* 右键菜单作用的便签下标（-1 无） */
    int  act_kind;                    /* 菜单选的动作，循环结束后再执行 */
    int  act_index;                   /* 动作作用的便签下标 */
    char act_cat[TP_CAT_LEN];          /* 归档目标分类 */
    bool need_reload;                 /* 本帧改过筛选，帧末重读目录 */
    char arc_target_name[96];         /* 正在归档的便签名（空 = 无） */
    bool arc_new_open;                /* “新建分类”对话框 */
    char arc_new[TP_CAT_LEN];
    bool cat_dlg_open;                /* “设置分类”对话框（列表主视图） */
    int  cat_dlg_index;
    char cat_dlg_name[TP_CAT_LEN];

    tp_note items[TP_MAX_NOTES];
    int count;

    char query[96];
    int selected;
    /* 标签筛选：空 = 全部；tags/tag_count 由扫描后的 collect_tags 汇总 */
    char tag_filter[TP_TAG_LEN];
    char tags[TP_TAGS_MAX][TP_TAG_LEN];
    int  tag_count;
    /* 截止日期筛选：0 全部，1 今日，2 逾期 */
    int  due_filter;
    int  due_today_count, overdue_count;

    bool editor_open;
    bool editor_was_open;
    int  editor_index;
    char editor_name[96];
    char front[TP_FRONT_CAP];
    char body[TP_BODY_CAP];
    bool dirty;
    double dirty_at;
    bool save_failed;
    bool focus_editor;                /* 下一帧把焦点交给正文编辑器 */
    bool ontop;                       /* 便签窗口钉住（存到 front matter 的 ontop） */

    bool confirm_delete;
    int  pending_delete;
    bool pending_purge;               /* 确认框里是「彻底删除」（回收站视图） */
    bool confirm_empty;               /* 「清空回收站」确认框 */
    /* 导出图片：先无标题栏渲染一帧，再截图进剪贴板 */
    bool export_request;
    bool export_mode;
    double copy_ok_at;                /* 最近一次「复制为图片」的时间 */
    bool copy_failed;
    /* 完成任务时的用时提示：底栏显示 3 秒（不落盘） */
    char stat_text[64];
    double stat_at;
    /* 图片窗口（点便签里的内联图片另开一个进程）：像素存下来才能旋转 */
    bool image_mode;                  /* 本进程是图片查看窗口（--image） */
    char image_path[TP_PATH_CAP];     /* 图片绝对路径（UTF-8，CUI 读文件用） */
    char image_name[128];             /* 标题：文件名 */
    unsigned char *img_px;            /* 原图像素（RGBA，自上而下） */
    int  img_w, img_h;
    unsigned char *img_rot_px;        /* 旋转后的副本（img_rot != 0 时有效） */
    int  img_rot_w, img_rot_h;
    int  img_rot;                     /* 转了几个 90°（0..3） */
    cui_texture img_tex;              /* 当前显示用的纹理（像素改了就重建） */
    cui_image_view img_view;          /* 缩放/平移（旋转后清零 = 适应窗口） */
    bool image_ontop;                 /* 图片窗口钉住（总在最上层，存 state/image.ini） */
    /* 快捷键面板：F1 或底栏 ? 打开；不落盘 */
    bool help_open;
    bool opacity_dirty;               /* 滑条还在拖：先只改窗口，松手再落盘 */
    /* 删除可撤销：只保留最近一次，5 秒内把文件从 trash 移回原位 */
    char undo_src[TP_PATH_CAP];       /* 原路径 */
    char undo_dst[TP_PATH_CAP];       /* 实际移到 trash 的路径（重名时带时间戳） */
    double undo_until;                /* 截止时刻（time(NULL) 的秒数） */
    int  force_hover;                 /* 截图/测试用：强制悬停某张卡片 */
    /* 拖拽重排：按住卡片移动超过 4px 才算拖动，松手时把新顺序写进 front matter */
    int  drag_from;                   /* 正在拖的 items 下标（-1 = 没在拖） */
    int  drag_pos;                    /* 它在 drag_vis[] 里的位置 */
    float drag_press_y;               /* 按下时的鼠标 y */
    float drag_grab;                  /* 按下点距卡片顶部的偏移 */
    bool drag_active;                 /* 已越过阈值：卡片跟着鼠标实时换位 */
    int  drag_vis[TP_MAX_NOTES];      /* 可见便签的临时顺序（items 下标） */
    cui_rect card_rect[TP_MAX_NOTES]; /* 上一帧卡片矩形，用于悬停判定 */

    /* 检查更新：网络线程写、界面每帧读；只在字/状态之间通信，不加锁 */
    volatile int update_state;        /* TP_UPD_* */
    volatile int update_progress;     /* 下载百分比 0..100，-1 = 还不知道 */
    int  update_seen;                 /* 界面上次看到的状态，用来发现“刚出结果” */
    bool update_manual;               /* 手动点的检查：已是最新/失败也要给个结果 */
    bool update_dlg;                  /* 更新对话框开着 */
    bool update_auto_done;            /* 本次运行已经做过后台检查 */
    char update_ver[32];              /* 远端版本，如 1.4.0 */
    char update_url[512];             /* TP_UPDATE_ASSET 的下载地址 */
    char update_msg[160];             /* 失败原因 / 状态说明 */
    char update_file[TP_PATH_CAP];    /* 已下载的新程序（待替换） */

    /* 局域网互传（lan.c）：一次投递一份便签，5 位码，2 分钟有效。
     * 网络线程只写 lan_state / lan_msg / lan_got，界面每帧读，不加锁。 */
    int  lan_state;                   /* TP_LAN_* */
    char lan_code[8];                 /* 发送方显示的 5 位码 */
    char lan_input[8];                /* 接收方输入的码 */
    char lan_msg[160];                /* 结果 / 失败原因 */
    char lan_got[TP_TITLE_CAP];       /* 收到或发出的便签标题 */
    double lan_until;                 /* 发送会话截止时刻（time_t 秒） */
    bool lan_send_dlg;                /* 发送面板 */
    bool lan_recv_dlg;                /* 接收面板 */
} tp_app;

/* ---- store.c ---- */
bool tp_store_init(tp_app *a);
/* 只准备目录（root / notes / trash / archive 与 UTF-8 版便签目录），不扫便签 */
bool tp_store_paths(tp_app *a);
/* 逐级创建目录（支持多级路径）并确认最终目录存在 */
bool tp_ensure_dir(const char *path);
void tp_store_reload(tp_app *a);
bool tp_load_body(tp_app *a, int index);
bool tp_open_single(tp_app *a, const char *path);
/* 上次打开的窗口：读回上次的便签路径（文件已不在时返回 false）；note_path 传 NULL/"" 记成列表 */
bool tp_last_open_note(char *out, size_t cap);
bool tp_last_open_save(const char *note_path);
/* 最近最常用（任务栏跳转列表用）：state/recent.tsv 记打开次数与最后打开时间 */
#define TP_JUMP_LIMIT 6
void tp_recent_touch(const char *note_path);
/* 取最近最常用的前 limit 条仍存在的便签（limit <= TP_JUMP_LIMIT），
 * out_paths / out_titles 至少能放 limit 项；返回实际条数 */
int  tp_recent_list(int limit, char out_paths[][TP_PATH_CAP],
                    char out_titles[][TP_TITLE_CAP]);
bool tp_new_note_near(const char *note_path, char *out, size_t cap);
bool tp_save_body(tp_app *a);
bool tp_create_note(tp_app *a, char *out, size_t cap);
int  tp_find_note(tp_app *a, const char *name);
bool tp_delete_note(tp_app *a, int index);
/* 撤销最近一次删除：把文件从 trash 移回原位；原位已被占用则不覆盖 */
bool tp_undo_delete(tp_app *a);
/* 归档到 notes/archive/<cat>（cat 为空=未分类，目录不存在就建） */
bool tp_archive_note(tp_app *a, int index, const char *cat);
bool tp_unarchive_note(tp_app *a, int index);
/* 回收站：还回到 notes\、彻底删除、清空、计数 */
bool tp_restore_note(tp_app *a, int index);
bool tp_purge_note(tp_app *a, int index);
int  tp_empty_trash(tp_app *a);
int  tp_count_trash(tp_app *a);
int  tp_count_archived(tp_app *a);
int  tp_count_category(tp_app *a, const char *cat);
void tp_scan_categories(tp_app *a);
bool tp_set_color(tp_app *a, int index, int color);
/* 分类：写在 front matter 的 category: 一行；空字符串 = 未分类（删掉那一行） */
bool tp_set_category(tp_app *a, int index, const char *cat);
/* 列表置顶（排序）与便签窗口钉住（窗口置顶）是两个独立开关 */
bool tp_set_pinned(tp_app *a, int index, bool pinned);
/* 手动排序：seq[] 是便签的新显示顺序（items 下标，count = a->count），
 * 按 1..count 写回每条便签 front matter 的 order: */
bool tp_apply_order(tp_app *a, const int *seq, int count);
bool tp_set_ontop(tp_app *a, int index, bool ontop);
bool tp_set_sticker(tp_app *a, int index, bool on);
/* 窗口透明度：pct 1..100，100 或 0 = 不透明（front matter 里删掉 opacity 行） */
bool tp_set_opacity(tp_app *a, int index, int pct);
bool tp_toggle_box_line(char *buf, int line_no, int *caret);
bool tp_add_task_after(char *buf, size_t cap, int line_no, int *caret);
int  tp_title_line(const char *body);
bool tp_toggle_done_line(char *buf, int line_no);
/* 同上；刚完成且原来在计时时，把用时（如 "1h30m"）写进 took，用于底栏提示 */
bool tp_toggle_done_line_took(char *buf, int line_no, char *took, size_t cap);
/* 第 line_no 行已有的 @took(用时)，没有返回 false */
bool tp_line_took(const char *body, int line_no, char *out, size_t cap);
/* 秒数 → "45s" / "30m" / "1h30m" / "2d3h"（@est/@took 用的紧凑写法） */
void tp_format_duration(long long secs, char *out, size_t cap);
bool tp_toggle_cancelled_line(char *buf, int line_no);
bool tp_toggle_started_line(char *buf, int line_no);
int  tp_archive_done(char *buf, size_t cap);
bool tp_started_elapsed(const char *body, char *out, size_t cap);
/* 计时信息：当前 @started 任务的已用时间、@est 预计耗时、是否超时、预计完成时刻 */
typedef struct tp_timing {
    bool active;                      /* 有 @started */
    bool has_est;                     /* 同一任务行有 @est(...) */
    bool over;                        /* 已用 > 预计 */
    int  elapsed_sec;
    int  est_min;
    long long eta_sec;                /* 预计完成时刻（time_t 秒） */
} tp_timing;
bool tp_timing_get(const char *body, tp_timing *t);
/* 超时的任务行号（1 基，最多 cap 个），返回个数；用于正文标红 */
int  tp_over_lines(const char *body, int *out, int cap);
/* Markdown 编辑：选区两侧插入包裹标记 / 给选中行加（去）前缀，*caret 返回新光标偏移 */
bool tp_wrap_selection(char *buf, size_t cap, int cursor, int anchor, const char *open, const char *close,
                       int *caret);
bool tp_toggle_line_prefix(char *buf, size_t cap, int cursor, int anchor, const char *prefix, int *caret);
/* Alt+E：当前行的 @est 循环 15m → 30m → 1h → 2h → 删除 */
bool tp_cycle_est(char *buf, size_t cap, int line_no, int *caret);
/* 在 pos 处插入文本，*caret 返回插入后的光标偏移 */
bool tp_insert_text(char *buf, size_t cap, int pos, const char *text, int *caret);
/* 便签图片：生成 assets/ 下的唯一路径（rel 给 Markdown 用，abs 给文件用） */
bool tp_asset_path(tp_app *a, char *rel, size_t relcap, char *abs, size_t abscap);
/* 应用内的路径是系统代码页字节，CUI 的图片解码按 UTF-8 认路径：交给它之前转一次 */
void tp_path_utf8(const char *in, char *out, size_t cap);
/* 反过来：子进程的命令行（CreateProcessA + CRT）按系统代码页收参数 */
void tp_path_ansi(const char *in, char *out, size_t cap);
#ifdef _WIN32
bool tp_clipboard_has_image(void);
bool tp_clipboard_has_text(void);
#endif
/* 把剪贴板里的位图存成 PNG */
bool tp_save_clipboard_image(const char *path);
/* 把 RGBA 像素（自上而下）放进剪贴板，供粘贴分享 */
bool tp_clipboard_set_rgba(const unsigned char *rgba, int w, int h);

/* ---- update.c：查 GitHub release 并自替换（仅 Windows 真做事） ---- */
enum {
    TP_UPD_IDLE = 0,      /* 没在做事 */
    TP_UPD_CHECKING,      /* 正在问 releases/latest */
    TP_UPD_LATEST,        /* 已经是最新 */
    TP_UPD_AVAILABLE,     /* 有新版本，update_url 可用 */
    TP_UPD_DOWNLOADING,   /* 正在下载新程序 */
    TP_UPD_READY,         /* 下载完，下次启动前会替换 */
    TP_UPD_FAILED         /* 失败，原因在 update_msg */
};
/* 起线程检查最新 release；manual = 用户点出来的（结果一定看得见） */
void tp_update_check(tp_app *a, bool manual);
/* 启动时做一次后台检查：一天一次，静默，只有发现新版本才弹框 */
void tp_update_auto(tp_app *a);
/* 下载 update_url 到程序目录，完成后置 TP_UPD_READY */
void tp_update_download(tp_app *a);
/* 起一个替换脚本：等本进程退出→覆盖 app.exe→重新启动，然后关窗 */
void tp_update_apply(tp_app *a);
/* 每帧调用：状态变了就决定要不要把结果摆到用户面前 */
void tp_update_poll(tp_app *a);

/* ---- lan.c：局域网便签互传（同一个网络下，5 位码一次投递；只有 Windows 真做事） ---- */
enum {
    TP_LAN_IDLE = 0,      /* 没在做事 */
    TP_LAN_LISTEN,        /* 发送方：端口监听中，等对方输码 */
    TP_LAN_DELIVERED,     /* 对方已经取走 */
    TP_LAN_FETCH,         /* 接收方：正在找对方 / 正在拉取 */
    TP_LAN_RECEIVED,      /* 收到并已写进 notes\ */
    TP_LAN_FAILED         /* 失败，原因在 lan_msg */
};
/* 把第 index 条便签发出去：生成 5 位码、监听 120 秒；码写在 a->lan_code */
void tp_lan_send(tp_app *a, int index);
/* 取消正在等待的发送（端口立刻放开，可以重新发） */
void tp_lan_cancel(tp_app *a);
/* 用 a->lan_input 里的 5 位码去同一网络里找，找到就拉回来存进 notes\ */
void tp_lan_recv(tp_app *a);

const cui_color *tp_palette(void);
const char *tp_color_name(int c);
bool tp_note_matches(const tp_note *n, const char *q);
bool tp_note_has_tag(const tp_note *n, const char *tag);
void tp_format_date(long long mtime, char *out, size_t cap);

/* ---- window.c ---- */
/* ---- jumplist.c：任务栏跳转列表（最近最常用的便签） ---- */
/* 启动最早期调用：设 AppUserModelID（任务栏按它分组），给任务栏/开始菜单里指向本 exe
 * 的快捷方式补上同一个 ID，并初始化 COM。非 Windows 为空操作。 */
void tp_jumplist_init(void);
/* 按 tp_recent_list 重建跳转列表里的「最近常用」分类；失败不影响界面 */
void tp_jumplist_update(void);

/* 窗口位置/大小记忆：<root>/state/windows/<key>.ini，每个窗口一份，不进便签 md */
bool tp_window_placement_load(const char *root, const char *key, cui_window_placement *out);
bool tp_window_placement_save(const char *root, const char *key, const cui_window_placement *p);
/* 图片窗口的「钉住」（总在最上层）：<root>/state/image.ini，不进便签 */
bool tp_image_ontop_load(const char *root);
void tp_image_ontop_save(const char *root, bool on);

/* ---- ui.c ---- */
void tp_ui_list(cui_ctx *ui, tp_app *a);
void tp_ui_note(cui_ctx *ui, tp_app *a);
void tp_ui_image(cui_ctx *ui, tp_app *a);
void tp_open_note_window(tp_app *a, int index);
/* 另开一个进程窗口看这张图（rel 是 Markdown 里的相对路径） */
void tp_open_image_window(tp_app *a, const char *rel);
/* 顺时针（dir > 0）/ 逆时针转 90°：重排像素再换纹理 */
void tp_image_rotate(cui_ctx *ui, tp_app *a, int dir);
/* 真的退出：本程序所有窗口（含常驻托盘的列表）都关掉——更新要换 exe，不能只收进托盘 */
void tp_quit_all(void);
void tp_spawn_note_path(const char *path);
void tp_close_window(void);
void tp_set_topmost(bool on);
void tp_apply_sticker(bool on);      /* 贴纸窗口：半透明 + 总在最上 + 不抢焦点 + 啻边 */
void tp_apply_opacity(int pct);      /* 窗口透明度（贴纸默认 92，设了就听 pct） */
int  tp_get_opacity(void);           /* 当前窗口透明度百分比（0 = 不透明） */
void tp_focus_list_window(void);
void tp_ui_request_caret(int line, int col);

#endif
