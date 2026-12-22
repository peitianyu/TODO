/* 界面：便签列表 + 点开弹窗。 */
#include "app.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#define INK        ((cui_color){ 58, 51, 37, 255 })
#define INK_MUTED  ((cui_color){ 107, 98, 80, 255 })

static int g_caret_line, g_caret_col;
void tp_ui_request_caret(int line, int col) { g_caret_line = line; g_caret_col = col; }


/* 当前行没有方框时插入一个，有则切换 ☐/☑ 与 [ ]/[x] 的行为在 store.c。 */

/* 带余量的命中判定：卡片悬停会抬升 2px，不留余量会在边缘来回抖（颜色黄/白闪） */
static bool point_in_pad(cui_rect r, cui_vec2 p, float pad) {
    if (r.w <= 0 || r.h <= 0) return false;
    return p.x >= r.x - pad && p.x <= r.x + r.w + pad && p.y >= r.y - pad && p.y <= r.y + r.h + pad;
}

/* 便签配色块：点击选中该颜色。 */
static bool color_swatch(cui_ctx *ui, int c, bool active) {    const cui_color *pal = tp_palette();
    cui_card_opts co = { .hoverable = true, .pad = 1, .width = CUI_PX(22), .height = CUI_PX(22) };
    bool clicked = cui_card_begin(ui, &co);
    {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .radius = 10, .bg = pal[c],
                .border = active ? 2 : 1,
                .border_color = active ? INK : CUI_COLOR_BORDER_SUBTLE) {
        }
    }
    cui_card_end(ui);
    return clicked;
}

static bool draw_card(cui_ctx *ui, tp_app *a, int i, bool hovered, bool selected, bool dragging,
                      bool *delete_hit) {
    tp_note *n = &a->items[i];
    const cui_color *pal = tp_palette();

    cui_card_opts co = { .id = "note-card", .hoverable = true, .pad = 0.01f, .width = CUI_FILL };
    bool clicked = cui_card_begin(ui, &co);
    /* 记的是卡片自己的矩形（cui_card_begin 刚把 last_id 设成卡片节点），
     * 不是最后一个子控件的矩形——那会造成悬停判定在“图标按钮 / 占位方框”之间跳。 */
    a->card_rect[i] = cui_last_rect(ui);
    {
        /* 拖动中的那张卡片：抬高 + 强调色描边，和普通卡片区分开 */
        cui_box(ui, .bg = hovered || dragging ? pal[n->color] : CUI_COLOR_SURFACE,
                .radius = 14, .pad = 12, .gap = 6, .width = CUI_FILL, .height = CUI_FILL,
                .border = (selected || dragging) ? 2 : 1,
                .border_color = dragging ? CUI_COLOR_ACCENT
                                          : selected ? INK : CUI_COLOR_BORDER_SUBTLE,
                .elevation = dragging ? CUI_ELEVATION_FLOATING : CUI_ELEVATION_NONE) {
            char date[32];
            tp_format_date(n->mtime, date, sizeof date);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .height = CUI_PX(24)) {
                cui_box(ui, .width = CUI_PX(8), .height = CUI_PX(8), .radius = 4, .bg = pal[n->color]) {
                }
                cui_text(ui, date, .size = 11, .color = INK_MUTED, .nowrap = true);
                if (n->pinned) cui_icon(ui, CUI_ICON_MAP_PIN, 12, INK_MUTED);
                if (n->overdue)
                    cui_text(ui, "逾期", .size = 11, .color = CUI_COLOR_DANGER, .nowrap = true);
                if (n->due_today)
                    cui_text(ui, "今日", .size = 11, .color = CUI_COLOR_WARNING, .nowrap = true);
                if (a->view == TP_VIEW_ARCHIVE) {
                    cui_icon(ui, CUI_ICON_FOLDER, 12, INK_MUTED);
                    cui_text(ui, n->cat[0] ? n->cat : "未分类", .size = 11, .color = INK_MUTED, .nowrap = true);
                } else if (n->cat[0]) {   /* 便签视图：分类存在 front matter 里 */
                    cui_icon(ui, CUI_ICON_FOLDER, 11, INK_MUTED);
                    cui_text(ui, n->cat, .size = 11, .color = INK_MUTED, .nowrap = true);
                }
                cui_spacer(ui);
                if (n->open_tasks || n->done_tasks) {
                    char cnt[48];
                    snprintf(cnt, sizeof cnt, "%d 项待办", n->open_tasks);
                    cui_text(ui, cnt, .size = 11, .color = INK_MUTED, .nowrap = true);
                }
                if (hovered) {
                    if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM,
                                        .variant = CUI_BUTTON_GHOST, .tooltip = "删除"))
                        *delete_hit = true;
                } else {
                    cui_box(ui, .width = CUI_PX(24), .height = CUI_PX(24)) {
                    }
                }
            }
            cui_text(ui, n->title[0] ? n->title : "无标题",
                     .size = 15, .color = INK, .nowrap = true, .width = CUI_FILL);
            if (n->preview[0])
                cui_text(ui, n->preview, .size = 12, .color = INK_MUTED, .nowrap = true, .width = CUI_FILL);
        }
    }
    cui_card_end(ui);
    return clicked;
}

/* 拖拽重排：鼠标越过卡片中线就把它挪到新位置（实时换位，松手才落盘）。
 * 置顶组与普通组不互相跨越——置顶永远在最前，和右键「置顶」的语义一致。 */
static void drag_track(tp_app *a, int vn, cui_vec2 mp) {
    if (a->drag_pos < 0 || a->drag_pos >= vn) return;
    /* 可见项里置顶的那一撮是前缀（排序规则保证），拖动只能在自己的组里换位 */
    int pinned_n = 0;
    while (pinned_n < vn && a->items[a->drag_vis[pinned_n]].pinned) pinned_n++;
    int lo = 0, hi = vn - 1;
    if (a->items[a->drag_vis[a->drag_pos]].pinned) hi = pinned_n - 1;
    else lo = pinned_n;

    int from = a->drag_pos;
    float h = a->card_rect[a->drag_vis[from]].h;
    float mid = mp.y - a->drag_grab + h * 0.5f;
    int to = from;
    for (int k = from + 1; k <= hi; k++) {
        cui_rect r = a->card_rect[a->drag_vis[k]];
        if (r.h > 0 && mid > r.y + r.h * 0.5f) to = k;
    }
    for (int k = from - 1; k >= lo; k--) {
        cui_rect r = a->card_rect[a->drag_vis[k]];
        if (r.h > 0 && mid < r.y + r.h * 0.5f) to = k;
    }
    if (to == from) return;

    int item = a->drag_vis[from];
    if (to > from)
        memmove(&a->drag_vis[from], &a->drag_vis[from + 1], sizeof(int) * (size_t)(to - from));
    else
        memmove(&a->drag_vis[to + 1], &a->drag_vis[to], sizeof(int) * (size_t)(from - to));
    a->drag_vis[to] = item;
    a->drag_pos = to;
}

/* 松手：可见便签按拖动后的顺序占回它们原来的槽位（被搜索/筛选藏起来的保持原位），
 * 再把 1..count 的位置写进每条便签的 order:，最后重扫一次让列表按新顺序排。 */
static void drag_commit(tp_app *a, int vn) {
    if (a->count <= 0 || vn <= 0) return;
    static int seq[TP_MAX_NOTES];
    static bool shown[TP_MAX_NOTES];
    memset(shown, 0, sizeof(bool) * (size_t)a->count);
    for (int k = 0; k < vn; k++) {
        int i = a->drag_vis[k];
        if (i >= 0 && i < a->count) shown[i] = true;
    }
    int vi = 0;
    for (int i = 0; i < a->count; i++)
        seq[i] = shown[i] ? a->drag_vis[vi++] : i;
    tp_apply_order(a, seq, a->count);
    tp_store_reload(a);
}

#ifndef _WIN32
static void note_dialog(cui_ctx *ui, tp_app *a, double now) {
    if (a->editor_index < 0 || a->editor_index >= a->count) {
        a->editor_open = false;
        return;
    }
    cui_dialog(ui, "", &a->editor_open, .width = 380, .draggable = true, .resizable = true) {
        cui_code_editor_result r = cui_code_editor(ui, "body", a->body, sizeof a->body,
                                                   .lang = "text", .height = 330,
                                                   .no_line_numbers = true, .size = 14,
                                                   .autofocus = a->body[0] == 0);
        if (g_caret_line > 0) {
            cui_code_editor_goto(ui, "body", g_caret_line, g_caret_col);
            g_caret_line = 0;
        }
        if (r.changed) {
            a->dirty = true;
            a->dirty_at = now;
        }
        if (r.focused && (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_ENTER) ||
                          cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_ENTER))) {
            int box_caret = -1;
            if (tp_toggle_box_line(a->body, r.line, &box_caret)) {
                a->dirty = true;
                a->dirty_at = now;
                if (box_caret >= 0) cui_code_editor_select(ui, "body", box_caret, box_caret);
            }
        }

        bool todo_changed = false;
        if (r.focused) {
            if (cui_shortcut(ui, CUI_MOD_ALT | CUI_MOD_SHIFT, CUI_KEY_A)) {
                todo_changed = tp_archive_done(a->body, sizeof a->body) > 0;
            } else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_D)) {
                todo_changed = tp_toggle_done_line(a->body, r.line);
            } else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_C)) {
                todo_changed = tp_toggle_cancelled_line(a->body, r.line);
            } else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_S)) {
                todo_changed = tp_toggle_started_line(a->body, r.line);
            } else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_E)) {
                todo_changed = tp_cycle_est(a->body, sizeof a->body, r.line, NULL);
            }
        }
        if (todo_changed) {
            a->dirty = true;
            a->dirty_at = now;
        }

        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            const char *status = a->save_failed ? "保存失败" : (a->dirty ? "编辑中…" : "已保存");
            cui_text(ui, status, .size = 11,
                     .color = a->save_failed ? CUI_COLOR_DANGER : CUI_COLOR_TEXT_MUTED,
                     .nowrap = true, .width = CUI_FILL);
            cui_text(ui, "Ctrl+Enter \xC2\xB7 Alt+D/C/S/E", .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
        }
    }
}
#endif   /* !_WIN32 */

/* ---- 快捷键面板：F1 或底栏 ? 打开，只列当前场景用得上的键 ---- */
typedef struct tp_key_hint { const char *keys; const char *label; } tp_key_hint;
typedef struct tp_hint_group { const char *title; const tp_key_hint *items; int count; } tp_hint_group;

#define TP_HINT_N(arr) ((int)(sizeof (arr) / sizeof (arr)[0]))

static const tp_key_hint HINTS_TASK[] = {
    { "Ctrl Enter",  "切换 / 新建任务框" },
    { "Alt D",       "完成 \xE2\x87\x84 未完成（用时记 @took）" },
    { "Alt C",       "取消 \xE2\x87\x84 恢复" },
    { "Alt S",       "开始 / 停止计时（完成/取消可重开）" },
    { "Alt E",       "预计耗时 15m→2h→删除" },
    { "Alt Shift A", "归档已完成" },
};
static const tp_key_hint HINTS_FORMAT[] = {
    { "Ctrl B",       "粗体" },
    { "Ctrl I",       "斜体" },
    { "Ctrl U",       "下划线" },
    { "Alt Shift X",  "删除线" },
    { "Ctrl `",       "行内代码" },
    { "Ctrl K",       "链接" },
    { "Ctrl Shift L", "无序列表" },
    { "Ctrl Shift O", "有序列表" },
    { "Ctrl Shift Q", "引用" },
    { "Tab",          "列表缩进一级（4 格）" },
    { "Shift Tab",    "列表退回一级" },
};
static const tp_key_hint HINTS_WINDOW[] = {
    { "Alt O",     "透明 ⇄ 不透明（按滑条设的值）" },
    { "Ctrl V",     "粘贴图片" },
    { "Ctrl Alt N", "唤起便签列表" },
    { "Esc",        "关闭本面板" },
};
static const tp_key_hint HINTS_LIST[] = {
    { "Ctrl N", "新建便签" },
    { "Ctrl F", "搜索" },
    { "\xE2\x86\x91 \xE2\x86\x93", "选择便签" },
    { "Enter", "打开" },
    { "Del",   "删除" },
    { "Esc",   "清空搜索 / 筛选" },
};

static const tp_hint_group NOTE_GROUPS[] = {
    { "任务", HINTS_TASK,   TP_HINT_N(HINTS_TASK) },
    { "格式", HINTS_FORMAT, TP_HINT_N(HINTS_FORMAT) },
    { "窗口", HINTS_WINDOW, TP_HINT_N(HINTS_WINDOW) },
};
static const tp_hint_group LIST_GROUPS[] = {
    { "列表", HINTS_LIST, TP_HINT_N(HINTS_LIST) },
};

static void help_row(cui_ctx *ui, const tp_key_hint *h) {
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_PX(88)) {
            cui_kbd(ui, h->keys);
        }
        cui_text(ui, h->label, .size = 10, .color = CUI_COLOR_TEXT_SECONDARY, .nowrap = true);
    }
}

static void help_dialog(cui_ctx *ui, tp_app *a, bool for_note) {
    if (!a->help_open || a->export_mode) return;
    const tp_hint_group *groups = for_note ? NOTE_GROUPS : LIST_GROUPS;
    int gn = for_note ? TP_HINT_N(NOTE_GROUPS) : TP_HINT_N(LIST_GROUPS);
    /* 内容高：组标题 20 + 行 24 + 组间 10；窗口不够高时滚动，够高就一屏给完 */
    float need = 0;
    for (int g = 0; g < gn; g++) need += 20 + groups[g].count * 24 + (g ? 10 : 0);
    cui_vec2 vp = cui_viewport_size(ui);
    float maxh = vp.y - 150;
    if (maxh < 160) maxh = 160;
    float vh = need < maxh ? need : maxh;
    cui_size vh_sz = { CUI_SIZE_FIXED, vh };
    float w = vp.x - 80;
    if (w > 320) w = 320;
    if (w < 260) w = 260;
    cui_dialog(ui, "快捷键", &a->help_open, .width = w) {
        cui_scroll(ui, .id = "help-list", .height = vh_sz, .pad = 0, .gap = 0) {
            cui_column(ui, .width = CUI_FILL, .gap = 10) {
                for (int g = 0; g < gn; g++) {
                    cui_column(ui, .width = CUI_FILL, .gap = 4) {
                        cui_text(ui, groups[g].title, .size = 11,
                                 .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                        for (int i = 0; i < groups[g].count; i++) help_row(ui, &groups[g].items[i]);
                    }
                }
            }
        }
    }
}

/* 图片窗口（独立进程）：标题栏放旋转与关闭，正文是查看器（滚轮缩放、拖动、双击适应） */
void tp_ui_image(cui_ctx *ui, tp_app *a) {
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        tp_close_window();
        return;
    }
    if (cui_shortcut(ui, CUI_MOD_SHIFT, CUI_KEY_R)) tp_image_rotate(ui, a, -1);
    else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_R)) tp_image_rotate(ui, a, 1);

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        cui_title_bar(ui, "image-title", .icon = CUI_ICON_IMAGE,
                      .title = a->image_name[0] ? a->image_name : "图片",
                      .no_border = true, .no_window_buttons = true) {
            cui_spacer(ui);
            /* 一对镜像的转向箭头：图标集里只有 ROTATE_CCW 一个真·旋转图标，
             * 用它配 REFRESH_CW（双箭头环）形状对不上，所以两个方向都用弧箭头 */
            if (cui_icon_button(ui, CUI_ICON_UNDO_2, .size = CUI_SIZE_SM,
                                .tooltip = "向左转 90°（Shift+R）"))
                tp_image_rotate(ui, a, -1);
            if (cui_icon_button(ui, CUI_ICON_REDO_2, .size = CUI_SIZE_SM,
                                .tooltip = "向右转 90°（R）"))
                tp_image_rotate(ui, a, 1);
            /* 钉住 = 窗口总在最上层（和图上的便签一样，设置跟着窗口记下来） */
            if (cui_icon_button(ui, CUI_ICON_MAP_PIN, .size = CUI_SIZE_SM,
                                .variant = a->image_ontop ? CUI_BUTTON_SECONDARY : CUI_BUTTON_GHOST,
                                .tooltip = a->image_ontop ? "取消钉住" : "钉住（窗口总在最上层）")) {
                bool on = !a->image_ontop;
                a->image_ontop = on;
                tp_set_topmost(on);
                tp_image_ontop_save(a->root, on);
            }
            if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "关闭"))
                tp_close_window();
        }
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 8) {
            if (a->img_tex) {
                int w = a->img_rot ? a->img_rot_w : a->img_w;
                int h = a->img_rot ? a->img_rot_h : a->img_h;
                cui_image_viewer(ui, "image-view", a->img_tex, w, h, &a->img_view,
                                 .width = CUI_FILL, .height = CUI_FILL, .checkerboard = true);
            } else {
                cui_text(ui, "图片打不开", .size = 12, .color = CUI_COLOR_DANGER);
            }
        }
    }
}

/* 检查更新：问 GitHub 最新的 release，有新版本就下载并换掉自己 */
static void update_dialog(cui_ctx *ui, tp_app *a) {
    if (!a->update_dlg) return;
    int st = a->update_state;
    char desc[256];
    const char *title = "检查更新";
    switch (st) {
    case TP_UPD_AVAILABLE:
        title = "发现新版本";
        snprintf(desc, sizeof desc, "当前 v%s，GitHub 上是 v%s。下载完重启就换成新版。",
                 TP_APP_VERSION, a->update_ver);
        break;
    case TP_UPD_LATEST:
        title = "已经是最新版本";
        snprintf(desc, sizeof desc, "当前 v%s，和 GitHub 上最新的 release 一致。", TP_APP_VERSION);
        break;
    case TP_UPD_FAILED:
        title = "检查更新失败";
        snprintf(desc, sizeof desc, "%s", a->update_msg[0] ? a->update_msg : "未知原因");
        break;
    case TP_UPD_READY:
        title = "新版本已就绪";
        snprintf(desc, sizeof desc, "v%s 已经下载好。立即更新会关掉窗口、替换程序并重新打开。",
                 a->update_ver);
        break;
    case TP_UPD_DOWNLOADING:
        title = "正在下载新版本";
        snprintf(desc, sizeof desc, "v%s 下载中，完成后会提示重启。", a->update_ver);
        break;
    default:
        snprintf(desc, sizeof desc, "正在问 GitHub 要最新的 release…");
        break;
    }

    cui_dialog(ui, title, &a->update_dlg, .width = 340, .description = desc) {
        if (st == TP_UPD_CHECKING || st == TP_UPD_DOWNLOADING) {
            bool dl = st == TP_UPD_DOWNLOADING;
            int pct = a->update_progress;
            cui_column(ui, .width = CUI_FILL, .gap = 10, .pad_y = 4) {
                cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_spinner(ui, 20, .style = dl ? CUI_SPINNER_DOWNLOAD : CUI_SPINNER_ARC);
                    cui_text(ui, dl ? "正在下载新程序" : "正在检查版本", .size = 12);
                }
                if (dl)
                    cui_progress(ui, pct < 0 ? 0 : (float)pct / 100.0f, .indeterminate = pct < 0,
                                 .show_value = pct >= 0, .label = TP_UPDATE_ASSET);
            }
        }
        cui_dialog_footer(ui) {
            if (st == TP_UPD_AVAILABLE) {
                if (cui_button(ui, "稍后")) a->update_dlg = false;
                if (cui_button(ui, "下载并更新", .variant = CUI_BUTTON_PRIMARY)) tp_update_download(a);
            } else if (st == TP_UPD_READY) {
                if (cui_button(ui, "稍后")) a->update_dlg = false;
                if (cui_button(ui, "立即更新", .variant = CUI_BUTTON_PRIMARY)) tp_update_apply(a);
            } else if (st == TP_UPD_FAILED) {
                if (cui_button(ui, "关闭")) a->update_dlg = false;
                if (cui_button(ui, "重试", .variant = CUI_BUTTON_PRIMARY)) tp_update_check(a, true);
            } else if (st == TP_UPD_LATEST) {
                if (cui_button(ui, "知道了", .variant = CUI_BUTTON_PRIMARY)) a->update_dlg = false;
            } else if (cui_button(ui, "取消")) {
                a->update_dlg = false;
            }
        }
    }
}

/* 局域网互传：发送方看码，接收方输码。
 * 网络动作都在 lan.c 的线程里，这里只画状态和按钮。 */
static void lan_dialog(cui_ctx *ui, tp_app *a) {
    if (a->lan_send_dlg) {
        int st = a->lan_state;
        cui_dialog(ui, "发送到局域网", &a->lan_send_dlg, .width = 320,
                   .description = a->lan_got[0] ? a->lan_got : "这条便签") {
            cui_column(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
                if (st == TP_LAN_LISTEN) {
                    int left = (int)(a->lan_until - (double)time(NULL));
                    char info[80];
                    cui_text(ui, a->lan_code, .size = 34, .color = CUI_COLOR_ACCENT);
                    snprintf(info, sizeof info, "让对方输入这个码 · 还剩 %d 秒",
                             left < 0 ? 0 : left);
                    cui_text(ui, info, .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                } else if (st == TP_LAN_DELIVERED) {
                    cui_text(ui, "对方已经收下", .size = 16, .color = CUI_COLOR_SUCCESS);
                    cui_text(ui, a->lan_msg, .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                } else {
                    cui_text(ui, a->lan_msg[0] ? a->lan_msg : "这次发送没有成功",
                             .size = 12, .color = CUI_COLOR_DANGER);
                }
            }
            cui_dialog_footer(ui) {
                bool listening = st == TP_LAN_LISTEN;
                if (cui_button(ui, listening ? "取消" : "完成",
                               .variant = listening ? CUI_BUTTON_SECONDARY : CUI_BUTTON_PRIMARY)) {
                    if (listening) tp_lan_cancel(a);
                    a->lan_state = TP_LAN_IDLE;
                    a->lan_send_dlg = false;
                }
            }
        }
        /* 点 X / Esc 关掉也算取消，端口要立刻放开 */
        if (!a->lan_send_dlg && a->lan_state == TP_LAN_LISTEN) {
            tp_lan_cancel(a);
            a->lan_state = TP_LAN_IDLE;
        }
        return;
    }

    if (a->lan_recv_dlg) {
        int st = a->lan_state;
        cui_dialog(ui, "接收局域网便签", &a->lan_recv_dlg, .width = 320,
                   .description = "让对方点「发送到局域网」，把窗口上的 5 位数字告诉你。") {
            int r = cui_input(ui, "lan-code", a->lan_input, sizeof a->lan_input,
                              .label = "5 位验证码", .placeholder = "00000", .autofocus = true);
            if (r & CUI_CHANGED) {
                /* 只留数字，最多 5 位 */
                char clean[8];
                int k = 0;
                for (const char *p = a->lan_input; *p && k < 5; p++)
                    if (*p >= '0' && *p <= '9') clean[k++] = *p;
                clean[k] = 0;
                if (strcmp(clean, a->lan_input) != 0)
                    snprintf(a->lan_input, sizeof a->lan_input, "%s", clean);
            }
            if (st == TP_LAN_FETCH) {
                cui_text(ui, a->lan_msg, .size = 12, .color = CUI_COLOR_TEXT_MUTED);
            } else if (st == TP_LAN_RECEIVED) {
                cui_text(ui, "已经收到", .size = 14, .color = CUI_COLOR_SUCCESS);
                if (a->lan_got[0])
                    cui_text(ui, a->lan_got, .size = 12, .color = CUI_COLOR_TEXT_MUTED);
            } else if (st == TP_LAN_FAILED) {
                cui_text(ui, a->lan_msg, .size = 12, .color = CUI_COLOR_DANGER);
            }
            cui_dialog_footer(ui) {
                if (cui_button(ui, "关闭")) {
                    a->lan_recv_dlg = false;
                    a->lan_state = TP_LAN_IDLE;
                }
                if (cui_button(ui, "接收", .variant = CUI_BUTTON_PRIMARY,
                               .disabled = strlen(a->lan_input) != 5 || st == TP_LAN_FETCH,
                               .loading = st == TP_LAN_FETCH))
                    tp_lan_recv(a);
            }
        }
        return;
    }
}

static void confirm_dialog(cui_ctx *ui, tp_app *a) {
    /* 回收站里删 = 永久删除，措辞与行为都不同 */
    if (a->pending_purge) {
        cui_dialog(ui, "彻底删除这条便签？", &a->confirm_delete, .width = 320,
                   .description = "文件会从 trash 里删除，不能恢复。") {
            cui_dialog_footer(ui) {
                if (cui_button(ui, "取消")) {
                    a->confirm_delete = false;
                    a->pending_purge = false;
                }
                if (cui_button(ui, "彻底删除", .variant = CUI_BUTTON_DANGER)) {
                    a->dirty = false;
                    tp_purge_note(a, a->pending_delete);
                    tp_jumplist_update();
                    a->confirm_delete = false;
                    a->pending_purge = false;
                }
            }
        }
        return;
    }

    cui_dialog(ui, "删除这条便签？", &a->confirm_delete, .width = 320,
               .description = "文件会移到 trash 目录，可以手动找回。") {
        cui_dialog_footer(ui) {
            if (cui_button(ui, "取消")) a->confirm_delete = false;
            if (cui_button(ui, "删除", .variant = CUI_BUTTON_DANGER)) {
                int idx = a->pending_delete;
                if (idx == a->editor_index) a->editor_open = false;
                tp_delete_note(a, idx);
                tp_jumplist_update();   /* 进了回收站就不再出现在跳转列表里 */
                a->confirm_delete = false;
            }
        }
    }
}

static void empty_trash_dialog(cui_ctx *ui, tp_app *a) {
    char desc[96];
    snprintf(desc, sizeof desc, "trash 里的 %d 条便签会被永久删除。", tp_count_trash(a));
    cui_dialog(ui, "清空回收站？", &a->confirm_empty, .width = 320, .description = desc) {
        cui_dialog_footer(ui) {
            if (cui_button(ui, "取消")) a->confirm_empty = false;
            if (cui_button(ui, "清空", .variant = CUI_BUTTON_DANGER)) {
                tp_empty_trash(a);
                tp_jumplist_update();
                a->confirm_empty = false;
            }
        }
    }
}

/* 切换视图：过滤、选中、撤销都归零，然后立刻换数据，下一帧直接画对 */
static void switch_view(tp_app *a, int view) {
    a->view = view;
    a->cat_filter = TP_CAT_ALL;
    a->tag_filter[0] = 0;
    a->due_filter = 0;
    a->ctx_index = -1;
    a->selected = -1;
    a->drag_from = -1;
    a->drag_active = false;
    a->need_reload = false;
    a->undo_src[0] = 0;
    a->undo_dst[0] = 0;
    a->undo_until = 0;
    tp_store_reload(a);
}

/* 新建一条便签，并把它开成独立的便签窗口（不在这两个窗口里内嵌编辑）。 */
static void new_note_window(tp_app *a) {
    char path[TP_PATH_CAP];
    if (tp_create_note(a, path, sizeof path)) tp_spawn_note_path(path);
}

/* 新建归档分类：输入名字后把刚才右键的那条便签归档进去 */
static void new_category_dialog(cui_ctx *ui, tp_app *a) {
    int sent = 0;
    cui_dialog(ui, "新建归档分类", &a->arc_new_open, .width = 320,
               .description = "分类就是 notes\\archive\\ 下的一个文件夹。") {
        sent = cui_input(ui, "arc-new", a->arc_new, sizeof a->arc_new,
                         .placeholder = "例如：工作", .autofocus = true);
        cui_dialog_footer(ui) {
            if (cui_button(ui, "取消")) a->arc_new_open = false;
            if (cui_button(ui, "归档", .variant = CUI_BUTTON_PRIMARY) || (sent & CUI_SUBMITTED)) {
                int idx = a->arc_target_name[0] ? tp_find_note(a, a->arc_target_name) : -1;
                if (a->arc_new[0] && idx >= 0) {
                    tp_archive_note(a, idx, a->arc_new);
                    tp_jumplist_update();   /* 归档到子目录后不是 notes\ 下的便签了 */
                }
                a->arc_target_name[0] = 0;
                a->arc_new_open = false;
            }
        }
    }
}

/* 设置便签分类：留空 = 未分类；已有分类做成 chips，点一下填进输入框 */
static void category_dialog(cui_ctx *ui, tp_app *a) {
    int sent = 0;
    cui_dialog(ui, "设置分类", &a->cat_dlg_open, .width = 320,
               .description = "分类存在便签的 front matter 里（category:）；留空 = 未分类。") {
        sent = cui_input(ui, "cat-name", a->cat_dlg_name, sizeof a->cat_dlg_name,
                         .placeholder = "例如：工作", .autofocus = true);
        /* 已有分类点一下填入；「未分类」清空输入框 */
        cui_scroll(ui, .id = "cat-pick", .width = CUI_FILL, .height = CUI_PX(36),
                   .horizontal = true, .pad = 0, .gap = 0) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                bool none = a->cat_dlg_name[0] == 0;
                if (cui_chip(ui, "未分类", &none) && none) a->cat_dlg_name[0] = 0;
                for (int c = 0; c < a->note_cat_count; c++) {
                    bool on = strcmp(a->cat_dlg_name, a->note_cats[c]) == 0;
                    if (cui_chip(ui, a->note_cats[c], &on, .icon = CUI_ICON_FOLDER) && on)
                        snprintf(a->cat_dlg_name, sizeof a->cat_dlg_name, "%s",
                                 a->note_cats[c]);
                }
            }
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "取消")) a->cat_dlg_open = false;
            if (cui_button(ui, "保存", .variant = CUI_BUTTON_PRIMARY) ||
                (sent & CUI_SUBMITTED)) {
                if (a->cat_dlg_index >= 0 && a->cat_dlg_index < a->count)
                    tp_set_category(a, a->cat_dlg_index, a->cat_dlg_name);
                a->cat_dlg_index = -1;
                a->cat_dlg_open = false;
                tp_store_reload(a);          /* 新分类立刻出现在 chips 里 */
            }
        }
    }
}

/* 当前视图里可见（匹配搜索 / 标签 / 日期 / 分类）的便签下标，数组顺序即绘制与上下键顺序。
 * 拖拽重排提交后 items 顺序会变，需要再算一次，所以抽成函数。 */
static int visible_notes(tp_app *a, int *vis) {
    int vn = 0;
    for (int i = 0; i < a->count; i++) {
        if (!tp_note_matches(&a->items[i], a->query)) continue;
        if (a->tag_filter[0] && !tp_note_has_tag(&a->items[i], a->tag_filter)) continue;
        if (a->due_filter == 1 && !a->items[i].due_today) continue;
        if (a->due_filter == 2 && !a->items[i].overdue) continue;
        if (a->view == TP_VIEW_NOTES && a->cat_filter != TP_CAT_ALL) {
            if (a->cat_filter == TP_CAT_NONE) {
                if (a->items[i].cat[0]) continue;
            } else if (a->cat_filter >= 0) {
                if (a->cat_filter >= a->note_cat_count ||
                    strcmp(a->items[i].cat, a->note_cats[a->cat_filter]) != 0) continue;
            }
        }
        vis[vn++] = i;
    }
    return vn;
}

void tp_ui_list(cui_ctx *ui, tp_app *a) {
    double now = cui_time(ui);
    if (cui_key_pressed(ui, CUI_KEY_F1)) a->help_open = !a->help_open;

    static double last_scan;
    /* 拖动重排时不重扫目录：items 下标被拖拽状态引用着，中间重排会让它对不上 */
    if (!a->editor_open && !a->confirm_delete && !a->cat_dlg_open && a->drag_from < 0 &&
        now - last_scan > 1.0) {
        last_scan = now;
        tp_store_reload(a);
        a->need_reload = false;
    }
    /* 帧首先把上一帧挂起的重载做掉，卡片和页脚才不会看到两种数据 */
    if (a->need_reload) {
        a->need_reload = false;
        tp_store_reload(a);
    }
    /* 删除的撤销窗口过期：底栏恢复统计文字，文件就留在 trash 里 */
    if (a->undo_dst[0] && (double)time(NULL) > a->undo_until) {
        a->undo_src[0] = 0;
        a->undo_dst[0] = 0;
        a->undo_until = 0;
    }

    /* 可见（匹配搜索）的便签下标：键盘导航和绘制共用一份，数组顺序即上下键顺序 */
    int vis[TP_MAX_NOTES];
    int vn = visible_notes(a, vis);

    /* Enter / Del 只认按下的那一帧，按住不放不会连开窗口 */
    static bool enter_down, del_down;
    bool enter_edge = cui_key_down(ui, CUI_KEY_ENTER) && !enter_down;
    bool del_edge = cui_key_down(ui, CUI_KEY_DELETE) && !del_down;
    enter_down = cui_key_down(ui, CUI_KEY_ENTER);
    del_down = cui_key_down(ui, CUI_KEY_DELETE);

    int open_index = -1;
    bool nav = false;

    if (!a->confirm_delete && !a->arc_new_open && !a->cat_dlg_open) {
        /* Esc 最先处理：搜索框聚焦时也能用；先清搜索，再清标签，再清日期筛选 */
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE) &&
            (a->query[0] || a->tag_filter[0] || a->due_filter ||
             a->cat_filter != TP_CAT_ALL || a->selected >= 0)) {
            bool had_query = a->query[0] != 0;
            if (had_query) a->query[0] = 0;
            else if (a->tag_filter[0]) a->tag_filter[0] = 0;
            else if (a->due_filter) a->due_filter = 0;
            else if (a->cat_filter != TP_CAT_ALL) {
                a->cat_filter = TP_CAT_ALL;
                if (a->view == TP_VIEW_ARCHIVE) a->need_reload = true;
            }
            a->selected = -1;
            nav = true;
            if (had_query) cui_focus_id(ui, 0);
        } else if (!cui_wants_keyboard(ui)) {
            if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_N)) {
                new_note_window(a);
            } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_F)) {
                cui_focus_id(ui, cui_make_id(ui, "search"));
            } else {
                int pos = -1;
                for (int k = 0; k < vn; k++)
                    if (vis[k] == a->selected) { pos = k; break; }
                if (cui_key_pressed(ui, CUI_KEY_DOWN)) {
                    if (vn) {
                        pos = pos < 0 ? 0 : (pos + 1 < vn ? pos + 1 : pos);
                        a->selected = vis[pos];
                        nav = true;
                    }
                } else if (cui_key_pressed(ui, CUI_KEY_UP)) {
                    if (vn) {
                        pos = pos < 0 ? vn - 1 : (pos > 0 ? pos - 1 : 0);
                        a->selected = vis[pos];
                        nav = true;
                    }
                } else if (enter_edge && pos >= 0 && a->view != TP_VIEW_TRASH) {
                    open_index = vis[pos];
                } else if (del_edge && pos >= 0) {
                    a->pending_delete = vis[pos];
                    a->pending_purge = a->view == TP_VIEW_TRASH;
                    a->confirm_delete = true;
                }
            }
        }
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        cui_title_bar(ui, "list-title", .icon = CUI_ICON_NOTEBOOK_PEN, .title = "便签",
                      .no_border = true, .no_window_buttons = true) {
            cui_spacer(ui);
            if (cui_icon_button(ui, CUI_ICON_PLUS, .size = CUI_SIZE_SM, .tooltip = "新建便签"))
                new_note_window(a);
            if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "关闭"))
                tp_close_window();
        }

        cui_box(ui, .width = CUI_FILL, .pad_x = 14, .pad_top = 6, .pad_bottom = 10) {
            cui_search(ui, "search", a->query, sizeof a->query,
                       .placeholder = "搜索便签…", .size = CUI_SIZE_SM);
        }

        /* 便签视图：按分类筛选（分类写在 front matter 的 category:，归档时目录名也会写回它） */
        if (a->view == TP_VIEW_NOTES && (a->note_cat_count || a->note_none_count)) {
            cui_box(ui, .width = CUI_FILL, .pad_x = 14, .pad_bottom = 10) {
                cui_scroll(ui, .id = "note-cat-strip", .width = CUI_FILL, .height = CUI_PX(36),
                           .horizontal = true, .pad = 0, .gap = 0) {
                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    bool all = a->cat_filter == TP_CAT_ALL;
                    if (cui_chip(ui, "全部分类", &all) && all) {
                        a->cat_filter = TP_CAT_ALL;
                        a->selected = -1;
                    }
                    for (int c = 0; c < a->note_cat_count; c++) {
                        bool on = a->cat_filter == c;
                        if (cui_chip(ui, a->note_cats[c], &on, .icon = CUI_ICON_FOLDER) && on) {
                            a->cat_filter = c;
                            a->selected = -1;
                        }
                    }
                    /* 未分类始终占一格：没分类的便签归到这里 */
                    bool none = a->cat_filter == TP_CAT_NONE;
                    if (cui_chip(ui, "未分类", &none) && none) {
                        a->cat_filter = TP_CAT_NONE;
                        a->selected = -1;
                    }
                }
                }
            }
        }

        /* 主视图筛选行：逾期 / 今日 / #标签，可与搜索叠加；归档 = 收起来，标签 = 找出来 */
        if (a->view == TP_VIEW_NOTES &&
            (a->tag_count || a->due_today_count || a->overdue_count)) {
            cui_box(ui, .width = CUI_FILL, .pad_x = 14, .pad_bottom = 10) {
                /* chips 多时横向滚（普通滚轮即可），不再换行铺出去 */
                cui_scroll(ui, .id = "tag-strip", .width = CUI_FILL, .height = CUI_PX(36),
                           .horizontal = true, .pad = 0, .gap = 0) {
                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    bool all = a->tag_filter[0] == 0 && a->due_filter == 0;
                    if (cui_chip(ui, "全部", &all) && all) {
                        a->tag_filter[0] = 0;
                        a->due_filter = 0;
                        a->selected = -1;
                    }
                    if (a->overdue_count) {
                        char lbl[32];
                        snprintf(lbl, sizeof lbl, "逾期 %d", a->overdue_count);
                        bool on = a->due_filter == 2;
                        if (cui_chip(ui, lbl, &on)) {
                            a->due_filter = on ? 2 : 0;
                            a->selected = -1;
                        }
                    }
                    if (a->due_today_count) {
                        char lbl[32];
                        snprintf(lbl, sizeof lbl, "今日 %d", a->due_today_count);
                        bool on = a->due_filter == 1;
                        if (cui_chip(ui, lbl, &on)) {
                            a->due_filter = on ? 1 : 0;
                            a->selected = -1;
                        }
                    }
                    for (int t = 0; t < a->tag_count; t++) {
                        bool on = strcmp(a->tag_filter, a->tags[t]) == 0;
                        char label[TP_TAG_LEN + 2];
                        snprintf(label, sizeof label, "#%s", a->tags[t]);
                        if (cui_chip(ui, label, &on)) {
                            snprintf(a->tag_filter, sizeof a->tag_filter, "%s", on ? a->tags[t] : "");
                            a->selected = -1;
                        }
                    }
                }
                }
            }
        }

        /* 归档视图：按分类筛选（分类 = notes\archive\ 下的子目录） */
        if (a->view == TP_VIEW_ARCHIVE && a->cat_count) {
            cui_box(ui, .width = CUI_FILL, .pad_x = 14, .pad_bottom = 10) {
                cui_scroll(ui, .id = "cat-strip", .width = CUI_FILL, .height = CUI_PX(36),
                           .horizontal = true, .pad = 0, .gap = 0) {
                cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                    bool all = a->cat_filter == TP_CAT_ALL;
                    if (cui_chip(ui, "全部", &all) && all) {
                        a->cat_filter = TP_CAT_ALL;
                        a->need_reload = true;
                    }
                    for (int c = 0; c < a->cat_count; c++) {
                        bool on = a->cat_filter == c;
                        if (cui_chip(ui, a->cats[c], &on) && on) {
                            a->cat_filter = c;
                            a->need_reload = true;
                        }
                    }
                    if (tp_count_category(a, "") > 0) {
                        bool none = a->cat_filter == TP_CAT_NONE;
                        if (cui_chip(ui, "未分类", &none) && none) {
                            a->cat_filter = TP_CAT_NONE;
                            a->need_reload = true;
                        }
                    }
                }
                }
            }
        }

        int shown = 0;
        cui_id sel_row = 0;
        cui_vec2 mp = cui_mouse_pos(ui);

        /* ---- 拖拽重排：按下卡片后移动超过 4px 才算拖动，松手才写盘 ---- */
        static bool prev_down;
        bool mouse_down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
        bool mouse_pressed = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && !prev_down;
        bool modal = a->confirm_delete || a->confirm_empty || a->arc_new_open ||
                     a->cat_dlg_open || a->help_open || a->update_dlg || a->editor_open;
        prev_down = mouse_down;
        /* 这一帧之前就在拖（含刚松手的那一帧）：卡片被重排/重扫过，不能把它当点击打开 */
        bool dragging_now = a->drag_active;

        if (a->drag_from < 0 && mouse_pressed && !modal && a->view != TP_VIEW_TRASH) {
            /* 用上一帧的卡片矩形找按下的那一张（含 3px 余量，和悬停判定一致） */
            for (int k = 0; k < vn; k++) {
                int i = vis[k];
                if (!point_in_pad(a->card_rect[i], mp, 3)) continue;
                a->drag_from = i;
                a->drag_pos = k;
                a->drag_press_y = mp.y;
                a->drag_grab = mp.y - a->card_rect[i].y;
                a->drag_active = false;
                memcpy(a->drag_vis, vis, sizeof(int) * (size_t)vn);
                break;
            }
        }
        if (a->drag_from >= 0 && !modal) {
            float dy = mp.y - a->drag_press_y;
            if (!mouse_down) {              /* 松手：真的拖过才写盘，否则只是一次点击 */
                if (a->drag_active) {
                    drag_commit(a, vn);
                    /* 重排 + 重扫后 items 下标全变了（卡片 id 就是 items 下标），
                     * 这一帧必须按新顺序重算一遍，否则会画错卡片 */
                    vn = visible_notes(a, vis);
                }
                a->drag_from = -1;
                a->drag_active = false;
            } else {
                if (!a->drag_active && (dy > 4 || dy < -4)) a->drag_active = true;
                if (a->drag_active) {
                    drag_track(a, vn, mp);
                    dragging_now = true;    /* 拖动中的卡片不算点击 */
                }
            }
        }
        /* 拖动中按临时顺序画（卡片实时让位），平时就是 vis[] */
        const int *ord = a->drag_active ? a->drag_vis : vis;

        cui_scroll(ui, .id = "notes", .height = CUI_FILL, .pad = 14, .gap = 10) {
            for (int k = 0; k < vn; k++) {
                int i = ord[k];
                shown++;

                bool hovered = a->force_hover == i || point_in_pad(a->card_rect[i], mp, 3);
                bool selected = i == a->selected;
                bool dragging = dragging_now && i == a->drag_from;
                bool del = false;
                cui_push_id_int(ui, i);
                if (selected) sel_row = cui_make_id(ui, "note-card");
                if (dragging) cui_set_cursor(ui, CUI_CURSOR_MOVE);
                if (draw_card(ui, a, i, hovered, selected, dragging, &del)) {
                    /* 回收站里的卡片只用于看/还原，不打开便签窗口；拖动后松手不算点击 */
                    if (!dragging_now && a->view != TP_VIEW_TRASH) {
                        open_index = i;
                        a->selected = i;
                    }
                }
                /* 右键落在哪张卡片上，就只为那一张弹菜单（不会两下拉同时出现） */
                bool rdown = cui_mouse_down(ui, CUI_MOUSE_RIGHT);
                if ((hovered || cui_last_hovered(ui)) && rdown) a->ctx_index = i;
                if (i == a->ctx_index) {
                    if (rdown && hovered && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT))
                        cui_popover_open(ui, "card-menu");
                    cui_popover(ui, "card-menu", .placement = CUI_PLACE_BOTTOM_START,
                                .width = 220, .gap = 0, .pad = 6) {
                        /* 说明：列表里的“置顶”是排序（排到最前），
                         * 便签窗口里的 📍 “钉住”是窗口总在最上层，两者互不相干。 */
                        if (a->view != TP_VIEW_TRASH) {
                            const char *pin_label = a->items[i].pinned ? "取消置顶" : "置顶";
                            if (cui_menu_item(ui, pin_label, .icon = CUI_ICON_MAP_PIN,
                                              .checked = a->items[i].pinned)) {
                                a->act_kind = TP_ACT_PIN;
                                a->act_index = i;
                            }
                            if (a->view == TP_VIEW_NOTES) {
                                char cat_lbl[TP_CAT_LEN + 16];
                                snprintf(cat_lbl, sizeof cat_lbl, "分类：%s",
                                         a->items[i].cat[0] ? a->items[i].cat : "未分类");
                                if (cui_menu_item(ui, cat_lbl, .icon = CUI_ICON_FOLDER)) {
                                    a->cat_dlg_index = i;
                                    snprintf(a->cat_dlg_name, sizeof a->cat_dlg_name, "%s",
                                             a->items[i].cat);
                                    a->cat_dlg_open = true;
                                }
                                /* 已有分类：一键归档到该分类，不用再从“归档到”里找 */
                                if (a->items[i].cat[0]) {
                                    char arch_lbl[TP_CAT_LEN + 24];
                                    snprintf(arch_lbl, sizeof arch_lbl, "归档到「%s」",
                                             a->items[i].cat);
                                    if (cui_menu_item(ui, arch_lbl, .icon = CUI_ICON_ARCHIVE)) {
                                        a->act_kind = TP_ACT_ARCHIVE;
                                        a->act_index = i;
                                        snprintf(a->act_cat, sizeof a->act_cat, "%s",
                                                 a->items[i].cat);
                                    }
                                }
                            }
                            cui_menu_separator(ui);
                        }
                        if (a->view == TP_VIEW_ARCHIVE) {
                            if (cui_menu_item(ui, "还原", .icon = CUI_ICON_ROTATE_CCW)) {
                                a->act_kind = TP_ACT_UNARCHIVE;
                                a->act_index = i;
                            }
                        } else if (a->view == TP_VIEW_TRASH) {
                            if (cui_menu_item(ui, "还原", .icon = CUI_ICON_ROTATE_CCW)) {
                                a->act_kind = TP_ACT_RESTORE;
                                a->act_index = i;
                            }
                        } else {
                            cui_menu_label(ui, "归档到");
                            /* 目标分类 = 便签分类 ∪ 归档目录（去重），归档跟分类用的是同一套名字 */
                            const char *arc_names[TP_CAT_MAX];
                            int arc_n = 0;
                            for (int c = 0; c < a->note_cat_count && arc_n < TP_CAT_MAX; c++)
                                arc_names[arc_n++] = a->note_cats[c];
                            for (int c = 0; c < a->cat_count && arc_n < TP_CAT_MAX; c++) {
                                bool dup = false;
                                for (int k = 0; k < arc_n; k++)
                                    if (strcmp(arc_names[k], a->cats[c]) == 0) { dup = true; break; }
                                if (!dup) arc_names[arc_n++] = a->cats[c];
                            }
                            /* 分类多时菜单会撑出窗口：给归档项一个限高、可滚动（滚轮）的区域 */
                            int items = arc_n + 2;        /* + 未分类 + 新建分类… */
                            float mh = (float)items * 32.0f;
                            if (mh > 232.0f) mh = 232.0f;
                            if (mh < 32.0f) mh = 32.0f;
                            cui_scroll(ui, .id = "arc-menu", .width = CUI_FILL, .height = CUI_PX(mh),
                                       .pad = 0, .gap = 0) {
                            for (int c = 0; c < arc_n; c++) {
                                if (cui_menu_item(ui, arc_names[c], .icon = CUI_ICON_FOLDER,
                                                  .checked = strcmp(a->items[i].cat, arc_names[c]) == 0)) {
                                    a->act_kind = TP_ACT_ARCHIVE;
                                    a->act_index = i;
                                    snprintf(a->act_cat, sizeof a->act_cat, "%s", arc_names[c]);
                                }
                            }
                            if (cui_menu_item(ui, "未分类", .icon = CUI_ICON_ARCHIVE)) {
                                a->act_kind = TP_ACT_ARCHIVE;
                                a->act_index = i;
                                a->act_cat[0] = 0;
                            }
                            if (cui_menu_item(ui, "新建分类…", .icon = CUI_ICON_PLUS)) {
                                snprintf(a->arc_target_name, sizeof a->arc_target_name, "%s",
                                         a->items[i].name);
                                a->arc_new[0] = 0;
                                a->arc_new_open = true;
                            }
                            }
                        }
                        cui_menu_separator(ui);
                        if (a->view == TP_VIEW_TRASH) {
                            if (cui_menu_item(ui, "彻底删除", .icon = CUI_ICON_TRASH_2, .danger = true)) {
                                a->pending_delete = i;
                                a->pending_purge = true;
                                a->confirm_delete = true;
                            }
                        } else if (cui_menu_item(ui, "删除", .icon = CUI_ICON_TRASH_2, .danger = true)) {
                            a->pending_delete = i;
                            a->pending_purge = false;
                            a->confirm_delete = true;
                        }
                    }
                }
                cui_pop_id(ui);
                if (del && !dragging_now) {
                    open_index = -1;
                    a->pending_delete = i;
                    a->pending_purge = a->view == TP_VIEW_TRASH;
                    a->confirm_delete = true;
                }
            }

            if (!shown) {
                const char *title, *desc;
                const char *icon = a->view == TP_VIEW_TRASH ? CUI_ICON_TRASH_2
                                   : (a->count ? CUI_ICON_SEARCH : CUI_ICON_NOTEBOOK_PEN);
                if (a->view == TP_VIEW_TRASH) {
                    title = a->count ? "没有匹配的便签" : "回收站是空的";
                    desc = a->count ? "换个关键词试试。" : "删除的便签会先放在这里，可以还原。";
                } else if (a->view == TP_VIEW_ARCHIVE) {
                    title = "归档是空的";
                    desc = "右键便签→归档到某个分类，就能在这里找到。";
                } else if (a->cat_filter != TP_CAT_ALL && !a->query[0] && !a->tag_filter[0] &&
                           !a->due_filter) {
                    /* 只点了分类 chip：说清楚是分类里没有便签，而不是搜索没命中 */
                    icon = CUI_ICON_FOLDER;
                    title = a->cat_filter == TP_CAT_NONE ? "没有未分类的便签" : "这个分类是空的";
                    desc = a->cat_filter == TP_CAT_NONE ? "所有便签都已经分了类。"
                                                        : "右键便签 →「分类：…」就能把它放进来。";
                } else {
                    title = a->count ? "没有匹配的便签" : "还没有便签";
                    desc = a->count ? "换个关键词试试。" : "点右上角 + 新建一条。";
                }
                cui_empty_state(ui, title, .icon = icon, .description = desc);
            }
        }
        /* 键盘移动后把选中卡片滚进视野（按上一帧布局只滚最小距离） */
        if (nav && sel_row) cui_scroll_reveal(ui, "notes", sel_row);

        /* 菜单里选的动作留到循环走完再做：重新排序 / 搬文件都不会发生在遍历中途 */
        if (a->act_kind != TP_ACT_NONE) {
            int ai = a->act_index;
            bool moved = false;
            if (ai >= 0 && ai < a->count) {
                if (a->act_kind == TP_ACT_PIN) {
                    tp_set_pinned(a, ai, !a->items[ai].pinned);
                    tp_store_reload(a);
                } else if (a->act_kind == TP_ACT_ARCHIVE) {
                    tp_archive_note(a, ai, a->act_cat);
                    moved = true;
                } else if (a->act_kind == TP_ACT_UNARCHIVE) {
                    tp_unarchive_note(a, ai);
                    moved = true;
                } else if (a->act_kind == TP_ACT_RESTORE) {
                    tp_restore_note(a, ai);
                    moved = true;
                }
            }
            if (moved) tp_jumplist_update();   /* 位置变了：跳转列表跟着换 */
            a->act_kind = TP_ACT_NONE;
            a->act_cat[0] = 0;
        }
        if (a->ctx_index >= a->count) a->ctx_index = -1;

        cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 10, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char info[96];
            int arc = tp_count_archived(a);
            int tr = tp_count_trash(a);
            if (a->undo_dst[0] && a->view != TP_VIEW_TRASH) {
                /* 删除后的 5 秒撤销窗口：左侧统计文字临时让位 */
                cui_text(ui, "已移到回收站", .size = 11, .color = CUI_COLOR_TEXT_MUTED,
                         .nowrap = true, .width = CUI_FILL);
                if (cui_button(ui, "撤销", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM)) {
                    tp_undo_delete(a);
                    tp_jumplist_update();
                }
            } else {
                const char *suffix = a->view == TP_VIEW_TRASH ? "回收站便签"
                                     : a->view == TP_VIEW_ARCHIVE ? "归档便签" : "便签";
                snprintf(info, sizeof info, "%d 条%s", a->count, suffix);
                cui_text(ui, info, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true,
                         .width = CUI_FILL);
            }
            if (a->view == TP_VIEW_NOTES) {
                char arc_label[32], tr_label[32];
                snprintf(arc_label, sizeof arc_label, "归档 %d", arc);
                if (cui_button(ui, arc_label, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
                    switch_view(a, TP_VIEW_ARCHIVE);
                if (tr > 0) {
                    snprintf(tr_label, sizeof tr_label, "回收站 %d", tr);
                    if (cui_button(ui, tr_label, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
                        switch_view(a, TP_VIEW_TRASH);
                }
            } else {
                if (cui_button(ui, "返回便签", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
                    switch_view(a, TP_VIEW_NOTES);
                if (a->view == TP_VIEW_TRASH && tr > 0) {
                    if (cui_button(ui, "清空", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
                        a->confirm_empty = true;
                }
            }
            if (cui_icon_button(ui, CUI_ICON_WIFI, .size = CUI_SIZE_SM,
                                .tooltip = "接收局域网便签（对方给 5 位码）"))
                a->lan_recv_dlg = true;
            if (cui_icon_button(ui, CUI_ICON_DOWNLOAD, .size = CUI_SIZE_SM,
                                .tooltip = "检查更新（当前 v" TP_APP_VERSION "）"))
                tp_update_check(a, true);
            if (cui_icon_button(ui, CUI_ICON_CIRCLE_HELP, .size = CUI_SIZE_SM,
                                .tooltip = "快捷键", .shortcut = "F1"))
                a->help_open = true;
        }
    }

    if (open_index >= 0) tp_open_note_window(a, open_index);

#ifndef _WIN32
    if (a->editor_open) note_dialog(ui, a, now);   /* 非 Windows 的回退：窗口内编辑 */
#endif
    if (a->confirm_delete) confirm_dialog(ui, a);
    if (a->confirm_empty) empty_trash_dialog(ui, a);
    if (a->arc_new_open) new_category_dialog(ui, a);
    if (a->cat_dlg_open) category_dialog(ui, a);
    help_dialog(ui, a, false);
    update_dialog(ui, a);
    lan_dialog(ui, a);

    if (a->editor_open && a->dirty && now - a->dirty_at > 0.5) tp_save_body(a);
    if (a->editor_was_open && !a->editor_open && a->dirty) tp_save_body(a);
    a->editor_was_open = a->editor_open;
}

void tp_ui_note(cui_ctx *ui, tp_app *a) {    double now = cui_time(ui);
    const cui_color *pal = tp_palette();
    int color = a->count ? a->items[0].color : TP_YELLOW;
    bool sticker = a->count > 0 && a->items[0].sticker;
    bool export_mode = a->export_mode;   /* 导出一帧：不画标题栏与底栏 */
    bool help_was = a->help_open;
    if (cui_key_pressed(ui, CUI_KEY_F1)) a->help_open = !a->help_open;
    /* Alt+O：透明 ⇄ 不透明（记住滑条设的值，按一下切过去，再按一下回来；不动 front matter） */
    if (!export_mode && a->count && cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_O)) {
        int now = tp_get_opacity();
        int set = a->items[0].opacity;
        if (set < 20) set = 80;             /* 还没设过：默认切到 80% */
        tp_apply_opacity(now <= 0 || now >= 100 ? set : 100);
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = pal[color]) {
        if (!export_mode && sticker) {
            /* 贴纸形态：没有标题栏，只留一条窄带；左侧状态，右侧退出/关闭 */
            cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 4, .gap = 4,
                    .align = CUI_ALIGN_CENTER) {
                if (a->items[0].overdue)
                    cui_text(ui, "逾期", .size = 11, .color = CUI_COLOR_DANGER, .nowrap = true);
                cui_spacer(ui);
                if (cui_icon_button(ui, CUI_ICON_MINIMIZE_2, .size = CUI_SIZE_SM,
                                    .variant = CUI_BUTTON_GHOST,
                                    .tooltip = "退出贴纸（恢复编辑）")) {
                    tp_set_sticker(a, 0, false);
                    tp_apply_sticker(false);
                    tp_set_topmost(a->ontop);
                }
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM,
                                    .variant = CUI_BUTTON_GHOST, .tooltip = "关闭"))
                    tp_close_window();
            }
        } else if (!export_mode) {
            cui_title_bar(ui, "note-title", .no_border = true, .no_window_buttons = true) {
                if (cui_icon_button(ui, CUI_ICON_PLUS, .size = CUI_SIZE_SM, .tooltip = "新建便签"))
                    new_note_window(a);
                cui_spacer(ui);
                /* 逾期直接标在标题栏，不看列表也能看到 */
                if (a->items[0].overdue)
                    cui_text(ui, "逾期", .size = 11, .color = CUI_COLOR_DANGER, .nowrap = true);
                bool menu_open = cui_menu_begin(ui, "更多",
                                                &(cui_menu_opts){ .icon = CUI_ICON_ELLIPSIS,
                                                                  .icon_only = true,
                                                                  .placement = CUI_PLACE_BOTTOM_END });
                if (menu_open) {
                    cui_row(ui, .gap = 2) {
                        for (int c = 0; c < TP_COLOR_COUNT; c++)
                            if (color_swatch(ui, c, color == c)) tp_set_color(a, 0, c);
                    }
                    cui_menu_separator(ui);
                    {
                        /* 滑条：可直接拖到任意百分比；拖动时只改窗口，松手才写 front matter */
                        float opv = (float)(a->items[0].opacity > 0 ? a->items[0].opacity : 100);
                        if (cui_slider(ui, "透明度", &opv, 20, 100, .step = 5, .show_value = true,
                                       .format = "%.0f%%", .width = CUI_PX(146))) {
                            int v = (int)(opv + 0.5f);
                            a->items[0].opacity = v >= 100 ? 0 : v;
                            tp_apply_opacity(v);
                            a->opacity_dirty = true;
                        }
                    }
                    if (cui_menu_item(ui, "桌面贴纸", .icon = CUI_ICON_LAYERS,
                                      .checked = a->items[0].sticker)) {
                        tp_set_sticker(a, 0, true);
                        tp_apply_sticker(true);
                    }
                    if (cui_menu_item(ui, "复制为图片", .icon = CUI_ICON_IMAGE))
                        a->export_request = true;
                    if (cui_menu_item(ui, "发送到局域网", .icon = CUI_ICON_SEND)) {
                        tp_lan_send(a, 0);
                        a->lan_send_dlg = true;
                    }
                    if (cui_menu_item(ui, "检查更新", .icon = CUI_ICON_DOWNLOAD))
                        tp_update_check(a, true);
                    if (cui_menu_item(ui, "便签列表", .icon = CUI_ICON_MENU)) {
                        tp_last_open_save(NULL);   /* 切到列表：下次启动也开列表 */
                        tp_focus_list_window();
                    }
                    if (cui_menu_item(ui, "删除笔记", .icon = CUI_ICON_TRASH_2, .danger = true)) {
                        a->dirty = false;
                        tp_delete_note(a, 0);
                        tp_jumplist_update();
                        tp_close_window();
                    }
                    cui_menu_separator(ui);
                    cui_menu_label(ui, "Todo+ v" TP_APP_VERSION);
                }
                cui_menu_end(ui);
                /* 钉住 = 窗口总在最上层（与列表里的“置顶”排序无关），存 front matter 的 ontop */
                if (cui_icon_button(ui, CUI_ICON_MAP_PIN, .size = CUI_SIZE_SM,
                                    .variant = a->ontop ? CUI_BUTTON_SECONDARY : CUI_BUTTON_GHOST,
                                    .tooltip = a->ontop ? "取消钉住" : "钉住（窗口总在最上层）")) {
                    bool on = !a->ontop;
                    tp_set_topmost(on);
                    tp_set_ontop(a, 0, on);
                }
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = "关闭"))
                    tp_close_window();
            }
        }

        {
            if (a->focus_editor) {
                a->focus_editor = false;
                /* 编辑器内部的焦点 id 是 make_id("body") ^ 0xED1B0D1u（见 cui_editor.c） */
                cui_focus_id(ui, cui_make_id(ui, "body") ^ 0xED1B0D1u);
            }
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = pal[color]) {
            /* 超时的任务行交给编辑器整行标红 */
            int over_lines[64];
            int over_n = tp_over_lines(a->body, over_lines, (int)(sizeof over_lines / sizeof over_lines[0]));
            cui_code_editor_result r = cui_code_editor(ui, "body", a->body, sizeof a->body,
                                                       .lang = "text", .height = -1,
                                                       .no_line_numbers = true, .size = 14,
                                                       .autofocus = !sticker && !export_mode && !a->help_open, .bg = pal[color],
                                                       .read_only = sticker,
                                                       .danger_lines = over_lines,
                                                       .danger_line_count = over_n > 64 ? 64 : over_n,
                                                       .no_chrome = true, .rich = true,
                                                       .placeholder = "未定义标题",
                                                       .image_base = a->notes8);
            if (r.changed && !sticker) {
                a->dirty = true;
                a->dirty_at = now;
            }
            /* 点内联图片：不移动光标，另开一个窗口看大图 */
            if (r.clicked_image && r.clicked_image[0] && !sticker && !export_mode)
                tp_open_image_window(a, r.clicked_image);
            /* Ctrl+V：剪贴板里是图片（且无文本）就存成 assets/xxx.png 并插入引用 */
            if (r.focused && !sticker && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_V) &&
                !tp_clipboard_has_text() && tp_clipboard_has_image()) {
                char rel[TP_PATH_CAP], abs[TP_PATH_CAP];
                if (tp_asset_path(a, rel, sizeof rel, abs, sizeof abs) && tp_save_clipboard_image(abs)) {
                    char md[TP_PATH_CAP + 8];
                    snprintf(md, sizeof md, "![](%s)", rel);
                    int caret = r.cursor;
                    if (tp_insert_text(a->body, sizeof a->body, r.cursor, md, &caret)) {
                        a->dirty = true;
                        a->dirty_at = now;
                        cui_code_editor_select(ui, "body", caret, caret);
                        tp_save_body(a);          /* 粘图不在继续敲键，立即落盘 */
                    }
                }
            }
            if (r.focused && !sticker && (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_ENTER) ||
                                          cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_ENTER))) {
                int box_caret = -1;
                bool ok;
                if (r.line == tp_title_line(a->body))
                    ok = tp_add_task_after(a->body, sizeof a->body, r.line, &box_caret);   /* 标题行不占用 */
                else
                    ok = tp_toggle_box_line(a->body, r.line, &box_caret);
                if (ok) {
                    a->dirty = true;
                    a->dirty_at = now;
                    /* 新插入的方框：光标落到方框后那格 */
                    if (box_caret >= 0) cui_code_editor_select(ui, "body", box_caret, box_caret);
                }
            }

            bool changed = false;
            if (r.focused && !sticker) {
                int caret = -1;
                if (cui_shortcut(ui, CUI_MOD_ALT | CUI_MOD_SHIFT, CUI_KEY_A))
                    changed = tp_archive_done(a->body, sizeof a->body) > 0;
                else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_D)) {
                    char took[32];
                    changed = tp_toggle_done_line_took(a->body, r.line, took, sizeof took);
                    if (changed && took[0]) {   /* 刚完成：底栏报一句用时 */
                        snprintf(a->stat_text, sizeof a->stat_text, "已完成 · 用时 %s", took);
                        a->stat_at = now;
                    }
                }
                else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_C))
                    changed = tp_toggle_cancelled_line(a->body, r.line);
                else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_S))
                    changed = tp_toggle_started_line(a->body, r.line);
                else if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_E))
                    changed = tp_cycle_est(a->body, sizeof a->body, r.line, &caret);
                /* Markdown 样式：有选区包住选区，没选区插入标记并把光标放中间 */
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_B))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "**", "**", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_I))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "*", "*", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_U))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "<u>", "</u>", &caret);
                else if (cui_shortcut(ui, CUI_MOD_ALT | CUI_MOD_SHIFT, CUI_KEY_X))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "~~", "~~", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_GRAVE))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "`", "`", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K))
                    changed = tp_wrap_selection(a->body, sizeof a->body, r.cursor, r.anchor, "[", "](url)", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_L))
                    changed = tp_toggle_line_prefix(a->body, sizeof a->body, r.cursor, r.anchor, "\xE2\x80\xA2 ", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_O))
                    changed = tp_toggle_line_prefix(a->body, sizeof a->body, r.cursor, r.anchor, "1. ", &caret);
                else if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_Q))
                    changed = tp_toggle_line_prefix(a->body, sizeof a->body, r.cursor, r.anchor, "> ", &caret);
                if (changed && caret >= 0) cui_code_editor_select(ui, "body", caret, caret);
            }
            if (changed) {
                a->dirty = true;
                a->dirty_at = now;
            }
            }
        }

        /* 底部状态条：保存状态 / 复制结果（导出帧不画） */
        if (!export_mode) {
            const char *status;
            cui_color color = CUI_COLOR_TEXT_MUTED;
            if (a->copy_ok_at > 0 && now - a->copy_ok_at < 2.0) {
                status = a->copy_failed ? "复制失败" : "已复制为图片";
                color = a->copy_failed ? CUI_COLOR_DANGER : CUI_COLOR_SUCCESS;
            } else if (a->stat_at > 0 && now - a->stat_at < 3.0) {
                status = a->stat_text;          /* 刚完成的用时提示 */
                color = CUI_COLOR_SUCCESS;
            } else {
                status = a->save_failed ? "保存失败" : (a->dirty ? "编辑中…" : "已保存");
                if (a->save_failed) color = CUI_COLOR_DANGER;
            }
            cui_row(ui, .width = CUI_FILL, .pad_x = 12, .pad_y = 5, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, status, .size = 11, .color = color, .nowrap = true, .width = CUI_FILL);
                if (cui_icon_button(ui, CUI_ICON_CIRCLE_HELP, .size = CUI_SIZE_SM,
                                    .tooltip = "快捷键", .shortcut = "F1"))
                    a->help_open = true;
            }
        }
    }

    help_dialog(ui, a, true);
    update_dialog(ui, a);
    if (!export_mode) lan_dialog(ui, a);
    /* 面板关掉后把焦点还给正文，接着能继续打 */
    if (help_was && !a->help_open) a->focus_editor = true;
    /* 透明度滑条松手（或菜单已关）才落盘，拖动时不会每帧写文件 */
    if (a->opacity_dirty && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        a->opacity_dirty = false;
        tp_set_opacity(a, 0, a->items[0].opacity > 0 ? a->items[0].opacity : 100);
    }
    if (a->dirty && now - a->dirty_at > 0.5) tp_save_body(a);
}
