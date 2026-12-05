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

    puts("test_store: ok");
    return 0;
}
