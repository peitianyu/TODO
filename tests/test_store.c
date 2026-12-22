/* 文件层的最小回归：新建、保存、重读、改色、删除。 */
#include "../src/app.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 读整个文件（只给测试用，够小） */
static const char *read_all_text(const char *path) {
    static char buf[8192];
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return buf;
}

/* 非致命断言：一次跑完所有用例，最后统一报失败数 */
static int g_failures = 0;
#define CHECK(cond) do { \
        if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); g_failures++; } \
    } while (0)

static int count_sub(const char *s, const char *sub) {
    int n = 0;
    size_t step = strlen(sub);
    if (!step) return 0;
    for (const char *p = s; (p = strstr(p, sub)) != NULL; p += step) n++;
    return n;
}

int main(void) {
#ifdef _WIN32
    int rc = system("rmdir /s /q tp-test-tmp >nul 2>nul");
    (void)rc;
    _putenv_s("TODOPLUS_DIR", "tp-test-tmp");
#else
    int rc = system("rm -rf /tmp/tp-test");
    (void)rc;
    setenv("TODOPLUS_DIR", "/tmp/tp-test", 1);
#endif
    (void)rc;

    tp_app a;
    assert(tp_store_init(&a));
    assert(a.count == 0);

    char created[TP_PATH_CAP];
    assert(tp_create_note(&a, created, sizeof created));
    assert(a.count == 1);
    assert(strlen(created) > 0);
    FILE *nf = fopen(created, "rb");   /* 文件确实建出来了 */
    assert(nf != NULL);
    if (nf) fclose(nf);
    assert(tp_load_body(&a, 0));

    snprintf(a.body, sizeof a.body, "测试便签 @started(2026-12-04T10:00:00)\n☐ 第一条任务\n☑ 已完成\n");
    a.dirty = true;
    assert(tp_save_body(&a));
    assert(!a.dirty);

    tp_store_reload(&a);
    assert(a.count == 1);
    assert(strcmp(a.items[0].title, "测试便签") == 0);
    assert(a.items[0].open_tasks == 1);
    assert(a.items[0].done_tasks == 1);

    assert(tp_load_body(&a, 0));
    assert(strstr(a.body, "☐ 第一条任务") != NULL);

    /* #标签：一行多个、重复去重；URL 片段与 `## 标题` 不算 */
    snprintf(a.body, sizeof a.body,
             "#工作 今天\n- [ ] #工作 #Home\n见 http://x#frag 与 #工作\n## 二级标题\n#123\n");
    a.dirty = true;
    assert(tp_save_body(&a));
    tp_store_reload(&a);
    assert(a.items[0].tag_count == 3);              /* 工作 / Home / 123 */
    assert(tp_note_has_tag(&a.items[0], "工作"));
    assert(tp_note_has_tag(&a.items[0], "home"));  /* 大小写不敏感 */
    assert(tp_note_has_tag(&a.items[0], "123"));
    assert(!tp_note_has_tag(&a.items[0], "frag"));
    assert(!tp_note_has_tag(&a.items[0], "二级标题"));
    assert(a.tag_count == 3);                       /* 列表顶部汇总去重排序 */
    assert(strcmp(a.tags[0], "123") == 0);
    assert(strcmp(a.tags[1], "Home") == 0);
    assert(strcmp(a.tags[2], "工作") == 0);

    /* @due：只对未完成任务行生效；完成行不提醒；标题/预览里剥掉 */
    char today[16];
    time_t nowt = time(NULL);
    struct tm tmv2;
#ifdef _WIN32
    localtime_s(&tmv2, &nowt);
#else
    localtime_r(&nowt, &tmv2);
#endif
    strftime(today, sizeof today, "%Y-%m-%d", &tmv2);
    snprintf(a.body, sizeof a.body,
             "due test\n\xE2\x98\x90 past @due(2000-01-01)\n"
             "\xE2\x98\x90 today @due(%s)\n\xE2\x98\x91 done @due(2000-01-01)\n",
             today);
    a.dirty = true;
    assert(tp_save_body(&a));
    tp_store_reload(&a);
    assert(a.items[0].overdue);
    assert(a.items[0].due_today);
    assert(!strstr(a.items[0].preview, "@due"));
    assert(a.overdue_count == 1 && a.due_today_count == 1);

    /* @est：预计耗时解析（1h30m = 90m）与超时判定 */
    snprintf(a.body, sizeof a.body,
             "est test\n\xE2\x98\x90 work @started(2000-01-01T00:00:00) @est(1h30m)\n");
    a.dirty = true;
    assert(tp_save_body(&a));
    tp_store_reload(&a);
    assert(a.items[0].est_over);
    tp_timing tm;
    assert(tp_timing_get(a.body, &tm));
    assert(tm.active && tm.has_est && tm.est_min == 90 && tm.over);

    snprintf(a.body, sizeof a.body,
             "est test\n\xE2\x98\x90 work @started(2000-01-01T00:00:00) @est(99999999m)\n");
    assert(tp_save_body(&a));
    tp_store_reload(&a);
    assert(!a.items[0].est_over);
    assert(tp_timing_get(a.body, &tm) && tm.est_min == 99999999 && !tm.over);

    /* 超时看「同一任务行」的 @started+@est，不受前面别的任务的 @started 影响 */
    snprintf(a.body, sizeof a.body,
             "two tasks\n\xE2\x98\x91 done @started(2000-01-01T00:00:00)\n"
             "\xE2\x98\x90 work @started(2000-01-01T00:00:00) @est(1m)\n");
    a.dirty = true;
    assert(tp_save_body(&a));
    tp_store_reload(&a);
    assert(a.items[0].est_over);

    /* 正文标红用的行号：只有第 3 行超时 */
    int over[8] = { 0 };
    assert(tp_over_lines(a.body, over, 8) == 1);
    assert(over[0] == 3);

    assert(tp_set_color(&a, 0, TP_BLUE));
    tp_store_reload(&a);
    assert(a.items[0].color == TP_BLUE);

    assert(tp_delete_note(&a, 0));
    assert(a.count == 0);

    /* 删除可撤销：文件从 trash 移回原位，颜色等随之回来，只保留最近一次 */
    assert(tp_undo_delete(&a));
    assert(a.count == 1);
    assert(a.items[0].color == TP_BLUE);
    assert(a.selected == 0);
    assert(!tp_undo_delete(&a));                    /* 已经用掉了 */
    assert(tp_delete_note(&a, 0));
    assert(a.count == 0);

    /* 回收站：删除后能在回收站视图看到；还原 / 彻底删除 / 清空 */
    assert(tp_create_note(&a, created, sizeof created));
    assert(a.count == 1);
    assert(tp_delete_note(&a, 0));
    assert(a.count == 0);
    a.view = TP_VIEW_TRASH;
    tp_store_reload(&a);
    assert(a.count == 2);                           /* 前面撤销后再次删除的那条也在这儿 */
    assert(tp_count_trash(&a) == 2);
    assert(tp_restore_note(&a, 0));
    assert(a.count == 1 && tp_count_trash(&a) == 1);
    a.view = TP_VIEW_NOTES;
    tp_store_reload(&a);
    assert(a.count == 1);                           /* 还原回 notes */
    a.view = TP_VIEW_TRASH;
    tp_store_reload(&a);
    assert(tp_purge_note(&a, 0));
    assert(tp_count_trash(&a) == 0);
    a.view = TP_VIEW_NOTES;
    tp_store_reload(&a);
    assert(a.count == 1);

    /* 清空回收站 */
    assert(tp_delete_note(&a, 0));
    assert(tp_create_note(&a, created, sizeof created));
    assert(tp_delete_note(&a, 0));
    a.view = TP_VIEW_TRASH;
    tp_store_reload(&a);
    assert(a.count == 2 && tp_count_trash(&a) == 2);
    assert(tp_empty_trash(&a) == 2);
    assert(tp_count_trash(&a) == 0);
    a.view = TP_VIEW_NOTES;
    tp_store_reload(&a);
    assert(a.count == 0);

    /* 置顶排序 / 归档 / 还原 */
    char n1[TP_PATH_CAP], n2[TP_PATH_CAP];
    assert(tp_create_note(&a, n1, sizeof n1));
    assert(tp_create_note(&a, n2, sizeof n2));
    assert(a.count == 2);
    int older = tp_find_note(&a, strrchr(n1, '\\') ? strrchr(n1, '\\') + 1 : strrchr(n1, '/') + 1);
    assert(older >= 0);
    assert(tp_set_pinned(&a, older, true));
    tp_store_reload(&a);
    assert(a.count == 2);
    assert(a.items[0].pinned);                      /* 置顶的排第一 */
    assert(!a.items[0].ontop);                      /* 置顶不影响窗口钉住 */

    /* 钉住（窗口总在最上层）是另一个开关，不改变排序 */
    const char *pinned_md = read_all_text(a.items[0].path);
    assert(pinned_md && strstr(pinned_md, "pinned: true"));
    assert(tp_set_ontop(&a, 0, true));
    assert(a.ontop);
    const char *ontop_md = read_all_text(a.items[0].path);
    assert(ontop_md && strstr(ontop_md, "ontop: true"));
    assert(ontop_md && strstr(ontop_md, "pinned: true"));   /* 两个标记共存 */
    tp_store_reload(&a);
    assert(a.count == 2);
    assert(a.items[0].ontop);
    assert(a.items[0].pinned);

    /* 桌面贴纸标记也只动 front matter，读完能恢复 */
    assert(tp_set_sticker(&a, 0, true));
    const char *st_md = read_all_text(a.items[0].path);
    assert(st_md && strstr(st_md, "sticker: true"));
    tp_store_reload(&a);
    assert(a.items[0].sticker);
    assert(tp_set_sticker(&a, 0, false));
    tp_store_reload(&a);
    assert(!a.items[0].sticker);

    /* 窗口透明度：写 opacity: N，回到 100 时把那一行删掉 */
    assert(tp_set_opacity(&a, 0, 70));
    const char *op_md = read_all_text(a.items[0].path);
    assert(op_md && strstr(op_md, "opacity: 70"));
    assert(op_md && strstr(op_md, "pinned: true"));   /* 别的行不受影响 */
    tp_store_reload(&a);
    assert(a.items[0].opacity == 70);
    assert(tp_set_opacity(&a, 0, 100));
    assert(a.items[0].opacity == 0);
    const char *op_md2 = read_all_text(a.items[0].path);
    assert(op_md2 && !strstr(op_md2, "opacity:"));
    tp_store_reload(&a);
    assert(a.items[0].opacity == 0);

    assert(tp_archive_note(&a, 0, "工作"));
    assert(a.count == 1);                           /* 主列表少一条 */
    assert(tp_count_archived(&a) == 1);
    assert(tp_count_category(&a, "工作") == 1);
    a.view = TP_VIEW_ARCHIVE;
    tp_store_reload(&a);
    assert(a.count == 1 && a.items[0].pinned);      /* 归档视图里能看到它 */
    assert(strcmp(a.items[0].cat, "工作") == 0);
    assert(a.cat_count == 1 && strcmp(a.cats[0], "工作") == 0);
    assert(tp_unarchive_note(&a, 0));
    a.view = TP_VIEW_NOTES;
    tp_store_reload(&a);
    assert(a.count == 2);
    assert(tp_count_archived(&a) == 0);

    /* 分类：归档目录名写回 front matter；列表视图汇总成 chips，可随时改 / 清空 */
    assert(a.note_cat_count == 1 && strcmp(a.note_cats[0], "工作") == 0);
    assert(a.note_none_count == 1);
    int cidx = -1, uidx = -1;
    for (int i = 0; i < a.count; i++) {
        if (a.items[i].cat[0]) cidx = i;
        else uidx = i;
    }
    assert(cidx >= 0 && uidx >= 0);
    char cname[96];
    snprintf(cname, sizeof cname, "%s", a.items[uidx].name);
    assert(tp_set_category(&a, uidx, "个人"));
    tp_store_reload(&a);
    assert(a.note_cat_count == 2);
    assert(strcmp(a.note_cats[0], "个人") == 0);
    assert(strcmp(a.note_cats[1], "工作") == 0);
    assert(a.note_none_count == 0);
    int c2 = tp_find_note(&a, cname);
    assert(c2 >= 0);
    const char *cat_md = read_all_text(a.items[c2].path);
    assert(cat_md && strstr(cat_md, "category: 个人"));
    assert(tp_set_category(&a, c2, ""));
    tp_store_reload(&a);
    assert(a.note_cat_count == 1);
    assert(a.note_none_count == 1);
    c2 = tp_find_note(&a, cname);
    assert(c2 >= 0 && a.items[c2].cat[0] == 0);
    const char *cat_md2 = read_all_text(a.items[c2].path);
    assert(cat_md2 && !strstr(cat_md2, "category:"));

    assert(tp_delete_note(&a, 0));
    assert(tp_delete_note(&a, 0));
    assert(a.count == 0);

    /* 行内方框切换 */
    char buf[256];
    snprintf(buf, sizeof buf, "第一行\n\xE2\x98\x90 任务\n- [ ] 另一条\n普通行");
    assert(tp_toggle_box_line(buf, 2, NULL));
    assert(strstr(buf, "\xE2\x98\x91 任务") != NULL);
    assert(tp_toggle_box_line(buf, 2, NULL));
    assert(strstr(buf, "\xE2\x98\x90 任务") != NULL);
    assert(tp_toggle_box_line(buf, 3, NULL));
    assert(strstr(buf, "- [x] 另一条") != NULL);
    assert(tp_toggle_box_line(buf, 4, NULL));
    assert(strstr(buf, "\xE2\x98\x90 普通行") != NULL);
    assert(!tp_toggle_box_line(buf, 99, NULL));

    /* 插入方框时丢掉行首空白，并返回“方框后一格”的光标位置 */
    char cb[128];
    int cpos = -1;
    snprintf(cb, sizeof cb, "  带空格的一行");
    assert(tp_toggle_box_line(cb, 1, &cpos));
    assert(strcmp(cb, "\xE2\x98\x90 带空格的一行") == 0);
    assert(cpos == 4);
    snprintf(cb, sizeof cb, "已完成");
    assert(tp_toggle_box_line(cb, 1, &cpos));
    assert(strcmp(cb, "\xE2\x98\x90 已完成") == 0);
    assert(cpos == 4);
    assert(tp_toggle_box_line(cb, 1, &cpos));   /* 已是方框：只切换，不改光标 */
    assert(cpos == -1);
    assert(strcmp(cb, "\xE2\x98\x91 已完成") == 0);

    /* 完成 / 取消 / 开始 */
    char tb[512];
    snprintf(tb, sizeof tb, "☐ 任务\n普通行\n- [ ] md\n");
    assert(tp_toggle_done_line(tb, 1));
    assert(strstr(tb, "☑ 任务") != NULL);
    assert(strstr(tb, "@done(") != NULL);
    assert(tp_toggle_done_line(tb, 1));
    assert(strstr(tb, "☐ 任务") != NULL);
    assert(strstr(tb, "@done(") == NULL);
    assert(tp_toggle_cancelled_line(tb, 1));
    assert(strstr(tb, "✘ 任务") != NULL);
    assert(strstr(tb, "@cancelled(") != NULL);
    assert(tp_toggle_cancelled_line(tb, 1));
    assert(strstr(tb, "☐ 任务") != NULL);
    assert(strstr(tb, "@cancelled(") == NULL);
    assert(tp_toggle_done_line(tb, 2));
    assert(strstr(tb, "☑ 普通行") != NULL);
    assert(tp_toggle_cancelled_line(tb, 3));
    assert(strstr(tb, "- [-] md") != NULL);
    assert(strstr(tb, "@cancelled(") != NULL);
    assert(!tp_toggle_done_line(tb, 99));

    char st[256];
    snprintf(st, sizeof st, "☐ 任务\n");
    assert(tp_toggle_started_line(st, 1));
    assert(strstr(st, "@started(") != NULL);
    char elapsed[40];
    assert(tp_started_elapsed(st, elapsed, sizeof elapsed));
    assert(tp_toggle_started_line(st, 1));
    assert(strstr(st, "@started(") == NULL);

    /* 归档：已完成的整行移到 ## Archive，再次归档不再变动 */
    char ab[1024];
    snprintf(ab, sizeof ab, "☐ 未完成\n☑ 已完成\n- [x] 也完成\n");
    assert(tp_archive_done(ab, sizeof ab) == 2);
    assert(strstr(ab, "## Archive") != NULL);
    assert(strstr(ab, "☐ 未完成") != NULL);
    assert(strstr(ab, "☑ 已完成") != NULL);
    assert(tp_archive_done(ab, sizeof ab) == 0);

    /* Markdown 包裹：有选区包住选区，无选区插中间 */
    char wb[128];
    int caret = 0;
    snprintf(wb, sizeof wb, "hello world");
    assert(tp_wrap_selection(wb, sizeof wb, 5, 0, "**", "**", &caret));
    assert(strcmp(wb, "**hello** world") == 0);
    assert(caret == 7);

    snprintf(wb, sizeof wb, "abc");
    assert(tp_wrap_selection(wb, sizeof wb, 1, 1, "*", "*", &caret));
    assert(strcmp(wb, "a**bc") == 0);
    assert(caret == 2);

    snprintf(wb, sizeof wb, "x");
    assert(tp_wrap_selection(wb, sizeof wb, 1, 1, "<u>", "</u>", &caret));
    assert(strcmp(wb, "x<u></u>") == 0);
    assert(caret == 4);

    /* 行前缀：多行一起加，再按一次去掉 */
    char lb[256];
    snprintf(lb, sizeof lb, "第一行\n第二行\n第三行");
    assert(tp_toggle_line_prefix(lb, sizeof lb, 1, 11, "- ", &caret));
    assert(strcmp(lb, "- 第一行\n- 第二行\n第三行") == 0);
    assert(tp_toggle_line_prefix(lb, sizeof lb, 1, 15, "- ", &caret));
    assert(strcmp(lb, "第一行\n第二行\n第三行") == 0);

    /* 有序列表 / 引用 / 光标行 */
    snprintf(lb, sizeof lb, "甲\n乙");
    assert(tp_toggle_line_prefix(lb, sizeof lb, 0, 0, "1. ", &caret));
    assert(strcmp(lb, "1. 甲\n乙") == 0);
    assert(caret == 6);   /* "1. " 之后、行末 */
    snprintf(lb, sizeof lb, "引用");
    assert(tp_toggle_line_prefix(lb, sizeof lb, 0, 0, "> ", &caret));
    assert(strcmp(lb, "> 引用") == 0);

    /* 空行也能加前缀 */
    snprintf(lb, sizeof lb, "");
    assert(tp_toggle_line_prefix(lb, sizeof lb, 0, 0, "- ", &caret));
    assert(strcmp(lb, "- ") == 0);

    /* Alt+E：@est 循环 15m → 30m → 1h → 2h → 删除；自定义值回到 15m */
    char eb[128];
    snprintf(eb, sizeof eb, "☐ 写报告");
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(15m)") != NULL);
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(30m)") != NULL);
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(1h)") != NULL);
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(2h)") != NULL);
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(") == NULL);

    snprintf(eb, sizeof eb, "☐ x @est(45m)");
    assert(tp_cycle_est(eb, sizeof eb, 1, NULL));
    assert(strstr(eb, "@est(15m)") != NULL);
    assert(strstr(eb, "45m") == NULL);

    /* ---- Alt+D / Alt+C / Alt+S / Alt+E 之间的状态一致性 ---- */
    {
        char x[512];

        /* 完成：清掉 @cancelled 与 @started（停止计时），保留 @est，只留一个 @done */
        snprintf(x, sizeof x, "☐ 写报告 @started(2026-01-01T09:00:00) @est(30m)");
        CHECK(tp_toggle_done_line(x, 1));
        CHECK(strstr(x, "☑ 写报告") != NULL);
        CHECK(count_sub(x, "@done(") == 1);
        CHECK(count_sub(x, "@started(") == 0);
        CHECK(count_sub(x, "@took(") == 1);         /* 完成时留下用时 */
        CHECK(count_sub(x, "@est(") == 1);
        CHECK(count_sub(x, "@cancelled(") == 0);

        /* 再按一次：回到未完成，@done 去掉，计时不会自己回来 */
        CHECK(tp_toggle_done_line(x, 1));
        CHECK(strstr(x, "☐ 写报告") != NULL);
        CHECK(count_sub(x, "@done(") == 0);
        CHECK(count_sub(x, "@started(") == 0);
        CHECK(count_sub(x, "@took(") == 1);         /* 用时记录保留 */

        /* 完成时把 @started 结算成 @took(用时)，写法与 @est 一致（90 分钟 = 1h30m） */
        {
            char stamp[40], took[32] = "";
            time_t ago = time(NULL) - 5400;
            struct tm tmv3;
#ifdef _WIN32
            localtime_s(&tmv3, &ago);
#else
            localtime_r(&ago, &tmv3);
#endif
            strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &tmv3);

            snprintf(x, sizeof x, "☐ 计时 @started(%s)", stamp);
            CHECK(tp_toggle_done_line_took(x, 1, took, sizeof took));
            CHECK(strcmp(took, "1h30m") == 0);
            CHECK(strstr(x, "@took(1h30m)") != NULL);
            CHECK(count_sub(x, "@took(") == 1);
            CHECK(count_sub(x, "@started(") == 0);
            char rd[32];
            CHECK(tp_line_took(x, 1, rd, sizeof rd) && strcmp(rd, "1h30m") == 0);

            /* 恢复未完成再重新完成：只留一个 @took，不会越积越多 */
            CHECK(tp_toggle_done_line(x, 1));
            CHECK(count_sub(x, "@took(") == 1);
            CHECK(tp_toggle_started_line(x, 1));
            CHECK(tp_toggle_done_line(x, 1));
            CHECK(count_sub(x, "@took(") == 1);
            CHECK(count_sub(x, "@started(") == 0);

            /* 从未计时就完成：不凭空记用时 */
            snprintf(x, sizeof x, "☐ 无计时");
            CHECK(tp_toggle_done_line(x, 1));
            CHECK(count_sub(x, "@took(") == 0);

            /* 取消只停表，不留用时（@took 只属于完成） */
            snprintf(x, sizeof x, "☐ 半途取消 @started(%s)", stamp);
            CHECK(tp_toggle_cancelled_line(x, 1));
            CHECK(strstr(x, "✘ 半途取消") != NULL);
            CHECK(count_sub(x, "@took(") == 0);
            CHECK(count_sub(x, "@started(") == 0);

            /* 用户场景：取消之后按 Alt+S 能重新打开并重新开始计时 */
            CHECK(tp_toggle_started_line(x, 1));
            CHECK(strstr(x, "☐ 半途取消") != NULL);
            CHECK(count_sub(x, "@started(") == 1);
            CHECK(count_sub(x, "@cancelled(") == 0);

            /* 用时格式：秒 / 分 / 小时 / 小时+分 / 天+小时 */
            char dur[32];
            tp_format_duration(45, dur, sizeof dur);                       CHECK(strcmp(dur, "45s") == 0);
            tp_format_duration(30 * 60, dur, sizeof dur);                  CHECK(strcmp(dur, "30m") == 0);
            tp_format_duration(2 * 3600, dur, sizeof dur);                 CHECK(strcmp(dur, "2h") == 0);
            tp_format_duration(90 * 60, dur, sizeof dur);                  CHECK(strcmp(dur, "1h30m") == 0);
            tp_format_duration(2 * 86400 + 3 * 3600, dur, sizeof dur);     CHECK(strcmp(dur, "2d3h") == 0);
        }

        /* 已完成 / 已取消的行按 Alt+S：重新打开并开始计时（清掉旧标记与用时） */
        snprintf(x, sizeof x, "☑ 已完成 @took(40m) @done(2026-01-01T10:00:00)");
        CHECK(tp_toggle_started_line(x, 1));
        CHECK(strstr(x, "☐ 已完成") != NULL);
        CHECK(count_sub(x, "@started(") == 1);
        CHECK(count_sub(x, "@done(") == 0);
        CHECK(count_sub(x, "@took(") == 0);
        snprintf(x, sizeof x, "✘ 已取消 @cancelled(2026-01-01T10:00:00)");
        CHECK(tp_toggle_started_line(x, 1));
        CHECK(strstr(x, "☐ 已取消") != NULL);
        CHECK(count_sub(x, "@started(") == 1);
        CHECK(count_sub(x, "@cancelled(") == 0);

        /* 完成 ⇄ 取消：标记与时间戳互斥，计时保持停止 */
        snprintf(x, sizeof x, "☐ 任务 @started(2026-01-01T09:00:00) @est(15m)");
        CHECK(tp_toggle_cancelled_line(x, 1));
        CHECK(strstr(x, "✘ 任务") != NULL);
        CHECK(count_sub(x, "@cancelled(") == 1);
        CHECK(count_sub(x, "@done(") == 0);
        CHECK(count_sub(x, "@started(") == 0);
        CHECK(count_sub(x, "@took(") == 0);          /* 取消不记用时 */

        CHECK(tp_toggle_done_line(x, 1));           /* 取消 → 完成 */
        CHECK(strstr(x, "☑ 任务") != NULL);
        CHECK(count_sub(x, "@done(") == 1);
        CHECK(count_sub(x, "@cancelled(") == 0);
        CHECK(count_sub(x, "@started(") == 0);

        CHECK(tp_toggle_cancelled_line(x, 1));      /* 完成 → 取消 */
        CHECK(strstr(x, "✘ 任务") != NULL);
        CHECK(count_sub(x, "@cancelled(") == 1);
        CHECK(count_sub(x, "@done(") == 0);

        CHECK(tp_toggle_cancelled_line(x, 1));      /* 取消 → 未完成 */
        CHECK(strstr(x, "☐ 任务") != NULL);
        CHECK(count_sub(x, "@cancelled(") == 0);
        CHECK(count_sub(x, "@done(") == 0);
        CHECK(count_sub(x, "@started(") == 0);

        /* Alt+S：普通行先变成 ☐ 任务；再按一下停止计时 */
        snprintf(x, sizeof x, "普通行");
        CHECK(tp_toggle_started_line(x, 1));
        CHECK(strstr(x, "☐ 普通行") != NULL);
        CHECK(count_sub(x, "@started(") == 1);
        CHECK(tp_toggle_started_line(x, 1));
        CHECK(count_sub(x, "@started(") == 0);

        /* 普通行 Alt+D / Alt+C：分别成为 ☑ / ✘ 并带时间戳 */
        snprintf(x, sizeof x, "甲");
        CHECK(tp_toggle_done_line(x, 1));
        CHECK(strstr(x, "☑ 甲") != NULL && count_sub(x, "@done(") == 1);
        snprintf(x, sizeof x, "乙");
        CHECK(tp_toggle_cancelled_line(x, 1));
        CHECK(strstr(x, "✘ 乙") != NULL && count_sub(x, "@cancelled(") == 1);

        /* Markdown 行保持 "- [ ] / - [x] / - [-]" 风格，字段同样互斥 */
        snprintf(x, sizeof x, "- [ ] md @started(2026-01-01T09:00:00)");
        CHECK(tp_toggle_done_line(x, 1));
        CHECK(strstr(x, "- [x] md") != NULL);
        CHECK(count_sub(x, "@started(") == 0);
        CHECK(count_sub(x, "@done(") == 1);
        CHECK(tp_toggle_cancelled_line(x, 1));
        CHECK(strstr(x, "- [-] md") != NULL);
        CHECK(count_sub(x, "@done(") == 0);
        CHECK(count_sub(x, "@cancelled(") == 1);
        CHECK(tp_toggle_cancelled_line(x, 1));
        CHECK(strstr(x, "- [ ] md") != NULL);
        CHECK(count_sub(x, "@cancelled(") == 0);

        /* Alt+E：普通行也先补任务框；轮换不重复追加、不弄丢 @started */
        snprintf(x, sizeof x, "看文档");
        CHECK(tp_cycle_est(x, sizeof x, 1, NULL));
        CHECK(strstr(x, "☐ 看文档 @est(15m)") != NULL);
        CHECK(tp_toggle_started_line(x, 1));
        CHECK(count_sub(x, "@started(") == 1);
        CHECK(tp_cycle_est(x, sizeof x, 1, NULL));
        CHECK(strstr(x, "@est(30m)") != NULL && count_sub(x, "@est(") == 1);
        CHECK(count_sub(x, "@started(") == 1);
        CHECK(tp_cycle_est(x, sizeof x, 1, NULL));
        CHECK(strstr(x, "@est(1h)") != NULL && count_sub(x, "@est(") == 1);
        CHECK(tp_cycle_est(x, sizeof x, 1, NULL));
        CHECK(strstr(x, "@est(2h)") != NULL && count_sub(x, "@est(") == 1);
        CHECK(tp_cycle_est(x, sizeof x, 1, NULL));
        CHECK(count_sub(x, "@est(") == 0);
        CHECK(count_sub(x, "@started(") == 1);      /* 删掉 est 不影响计时 */

        /* 只改目标行：前面行的同名时间戳不动 */
        snprintf(x, sizeof x, "☐ 一 @started(2026-01-01T09:00:00)\n☐ 二");
        CHECK(tp_toggle_done_line(x, 2));
        CHECK(strstr(x, "☐ 一 @started(2026-01-01T09:00:00)") != NULL);
        CHECK(strstr(x, "☑ 二 @done(") != NULL);

        /* 越界行号：全是 false，不改内容 */
        snprintf(x, sizeof x, "☐ 一");
        CHECK(!tp_toggle_done_line(x, 9));
        CHECK(!tp_toggle_cancelled_line(x, 9));
        CHECK(!tp_toggle_started_line(x, 9));
        CHECK(!tp_cycle_est(x, sizeof x, 9, NULL));
        CHECK(strcmp(x, "☐ 一") == 0);
    }

    /* 手动排序（拖拽重排）：顺序写进 front matter 的 order:，重扫后按它排；
     * 置顶永远在最前；排序生效后新便签排到所在分组的最前 */
    {
        char pn[3][TP_PATH_CAP];
        for (int i = 0; i < 3; i++) assert(tp_create_note(&a, pn[i], sizeof pn[i]));
        assert(a.count == 3);
        for (int i = 0; i < a.count; i++) {
            assert(tp_load_body(&a, i));
            snprintf(a.body, sizeof a.body, "便签 %s\n", a.items[i].name);
            a.dirty = true;
            assert(tp_save_body(&a));
        }
        tp_store_reload(&a);
        assert(a.count == 3);
        assert(!a.items[0].has_order);              /* 还没排过：没有 order */

        char names[3][96];
        for (int i = 0; i < 3; i++) snprintf(names[i], sizeof names[i], "%s", a.items[i].name);

        /* 倒过来 */
        int seq[3] = { 2, 1, 0 };
        assert(tp_apply_order(&a, seq, 3));
        tp_store_reload(&a);
        assert(a.count == 3);
        for (int i = 0; i < 3; i++) CHECK(strcmp(a.items[i].name, names[2 - i]) == 0);
        const char *ord_md = read_all_text(a.items[0].path);
        CHECK(ord_md && strstr(ord_md, "order: 1"));

        /* 置顶仍然排在最前，不受 order 影响 */
        int last = tp_find_note(&a, names[0]);
        assert(last == 2);
        assert(tp_set_pinned(&a, last, true));
        tp_store_reload(&a);
        CHECK(strcmp(a.items[0].name, names[0]) == 0);
        CHECK(a.items[0].pinned);

        /* 排序生效后新建的便签排在最前（order 比现有的都小），但仍在置顶之后 */
        char p4[TP_PATH_CAP];
        assert(tp_create_note(&a, p4, sizeof p4));
        tp_store_reload(&a);
        assert(a.count == 4);
        const char *base = strrchr(p4, '\\') ? strrchr(p4, '\\') + 1 : strrchr(p4, '/') + 1;
        CHECK(a.items[0].name && strcmp(a.items[0].name, names[0]) == 0);
        CHECK(strcmp(a.items[1].name, base) == 0);
        CHECK(a.items[1].has_order && a.items[1].order < 1);

        for (int i = 0; i < 4; i++) assert(tp_delete_note(&a, 0));
        assert(a.count == 0);
    }

    /* 最近最常用（任务栏跳转列表）：打开次数越多分越高，只取仍存在的前 6 条 */
    {
        char rp[8][TP_PATH_CAP];
        for (int i = 0; i < 8; i++) assert(tp_create_note(&a, rp[i], sizeof rp[i]));
        for (int i = 0; i < 8; i++) {
            int idx = -1;
            for (int j = 0; j < a.count; j++)
                if (strcmp(a.items[j].path, rp[i]) == 0) idx = j;
            assert(idx >= 0);
            assert(tp_load_body(&a, idx));
            snprintf(a.body, sizeof a.body, "标题 %d\n", i);
            a.dirty = true;
            assert(tp_save_body(&a));
        }
        for (int i = 0; i < 8; i++)
            for (int k = 0; k < i + 1; k++) tp_recent_touch(rp[i]);

        char paths[TP_JUMP_LIMIT][TP_PATH_CAP];
        char titles[TP_JUMP_LIMIT][TP_TITLE_CAP];
        int n = tp_recent_list(TP_JUMP_LIMIT, paths, titles);
        assert(n == 6);
        for (int i = 0; i < 6; i++) {
            char want_title[32], want_path[TP_PATH_CAP];
            snprintf(want_title, sizeof want_title, "标题 %d", 7 - i);
            snprintf(want_path, sizeof want_path, "%s", rp[7 - i]);
            CHECK(strcmp(titles[i], want_title) == 0);
            CHECK(strcmp(paths[i], want_path) == 0);
        }

        /* 删掉最高分的一条：不再出现在列表里，第 7 名补上来 */
        int top = -1;
        for (int j = 0; j < a.count; j++)
            if (strcmp(a.items[j].path, rp[7]) == 0) top = j;
        assert(top >= 0);
        assert(tp_delete_note(&a, top));
        n = tp_recent_list(TP_JUMP_LIMIT, paths, titles);
        assert(n == 6);
        CHECK(strcmp(titles[0], "标题 6") == 0);
        CHECK(strcmp(titles[5], "标题 1") == 0);
    }

    /* 多级、尚不存在的目录也要能自己建 */
#ifdef _WIN32
    _putenv_s("TODOPLUS_DIR", "tp-test-tmp\\deep\\nested");
#else
    setenv("TODOPLUS_DIR", "/tmp/tp-test/deep/nested", 1);
#endif
    static tp_app b;   /* tp_app 很大（body 512KB + 卡片数组），放栈上会爆 */
    assert(tp_store_init(&b));
    char nb[TP_PATH_CAP];
    assert(tp_create_note(&b, nb, sizeof nb));
    FILE *bf = fopen(nb, "rb");
    assert(bf != NULL);
    if (bf) fclose(bf);

    /* 运行中目录被删：下次扫描时自愈 */
#ifdef _WIN32
    int rc2 = system("rmdir /s /q tp-test-tmp\\deep\\nested\\notes");
#else
    int rc2 = system("rm -rf /tmp/tp-test/deep/nested/notes");
#endif
    (void)rc2;
    tp_store_reload(&b);
    assert(tp_create_note(&b, nb, sizeof nb));
    bf = fopen(nb, "rb");
    assert(bf != NULL);
    if (bf) fclose(bf);

    if (g_failures) {
        fprintf(stderr, "test_store: %d failure(s)\n", g_failures);
        return 1;
    }
    puts("test_store: ok");
    return 0;
}
