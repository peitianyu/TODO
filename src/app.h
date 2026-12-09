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
    /* notes 的 UTF-8 版本：CUI 的图片加载（stb_image）只认 UTF-8 路径，而
     * Windows 上 notes 是系统 ANSI（GBK）字节，直接传给图片加载会找不到文件 */
    char notes_u8[TP_PATH_CAP];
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
    /* 快捷键面板：F1 或底栏 ? 打开；不落盘 */
    bool help_open;
    bool opacity_dirty;               /* 滑条还在拖：先只改窗口，松手再落盘 */
    /* 删除可撤销：只保留最近一次，5 秒内把文件从 trash 移回原位 */
    char undo_src[TP_PATH_CAP];       /* 原路径 */
    char undo_dst[TP_PATH_CAP];       /* 实际移到 trash 的路径（重名时带时间戳） */
    double undo_until;                /* 截止时刻（time(NULL) 的秒数） */
    int  force_hover;                 /* 截图/测试用：强制悬停某张卡片 */
    cui_rect card_rect[TP_MAX_NOTES]; /* 上一帧卡片矩形，用于悬停判定 */
} tp_app;

/* ---- store.c ---- */
bool tp_store_init(tp_app *a);
/* 逐级创建目录（支持多级路径）并确认最终目录存在 */
bool tp_ensure_dir(const char *path);
void tp_store_reload(tp_app *a);
bool tp_load_body(tp_app *a, int index);
bool tp_open_single(tp_app *a, const char *path);
/* 上次打开的窗口：读回上次的便签路径（文件已不在时返回 false）；note_path 传 NULL/"" 记成列表 */
bool tp_last_open_note(char *out, size_t cap);
bool tp_last_open_save(const char *note_path);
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
#ifdef _WIN32
bool tp_clipboard_has_image(void);
bool tp_clipboard_has_text(void);
#endif
/* 把剪贴板里的位图存成 PNG */
bool tp_save_clipboard_image(const char *path);
/* 把 RGBA 像素（自上而下）放进剪贴板，供粘贴分享 */
bool tp_clipboard_set_rgba(const unsigned char *rgba, int w, int h);

const cui_color *tp_palette(void);
const char *tp_color_name(int c);
bool tp_note_matches(const tp_note *n, const char *q);
bool tp_note_has_tag(const tp_note *n, const char *tag);
void tp_format_date(long long mtime, char *out, size_t cap);

/* ---- window.c ---- */
/* 窗口位置/大小记忆：<root>/state/windows/<key>.ini，每个窗口一份，不进便签 md */
bool tp_window_placement_load(const char *root, const char *key, cui_window_placement *out);
bool tp_window_placement_save(const char *root, const char *key, const cui_window_placement *p);

/* ---- ui.c ---- */
void tp_ui_list(cui_ctx *ui, tp_app *a);
void tp_ui_note(cui_ctx *ui, tp_app *a);
void tp_open_note_window(tp_app *a, int index);
void tp_spawn_note_path(const char *path);
void tp_close_window(void);
void tp_set_topmost(bool on);
void tp_apply_sticker(bool on);      /* 贴纸窗口：半透明 + 总在最上 + 不抢焦点 + 啻边 */
void tp_apply_opacity(int pct);      /* 窗口透明度（贴纸默认 92，设了就听 pct） */
int  tp_get_opacity(void);           /* 当前窗口透明度百分比（0 = 不透明） */
void tp_focus_list_window(void);
void tp_ui_request_caret(int line, int col);

#endif
