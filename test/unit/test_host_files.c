/*
 * test_host_files.c - the file layer asks the host for its paths (include/ndmon/mon_host_files.h,
 * docs/plan-host-services.md section 3). A fake host answers for a SINTRAN root that is not on the
 * disc at all: the lookup, the folder making, the listing and the removing must all reach it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "mon_config.h"
#include "mon_file_table.h"
#include "mon_host_files.h"
#include "mon_host_services.h"
#include "mon_path.h"

static int s_failed;
static int s_checks;

static void check(int ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

#define ROOT "/NOWHERE-NDMON-ROOT"

/* The file layer writes its own separator (mon_path.c PATH_SEP: a backslash on Windows), so a path
 * is compared with / and \ taken as equal. */
static int same_path(const char* a, const char* b)
{
    for (;; a++, b++) {
        const char ca = (*a == 0x5C) ? (char)0x2F : *a;
        const char cb = (*b == 0x5C) ? (char)0x2F : *b;
        if (ca != cb) return 0;
        if (ca == 0) return 1;
    }
}

static char s_made[8][128];
static int  s_made_n;
static char s_removed_dir[128];
static int  s_stats;

static int fake_stat(void* ctx, const char* path, MonHostStat* out)
{
    (void)ctx;
    s_stats++;
    memset(out, 0, sizeof *out);
    if (same_path(path, ROOT "/SYSTEM/PROG.DATA")) {
        out->exists = true;
        out->is_plain = true;
        out->size = 2048u;
    }
    return 0;
}

static int fake_list(void* ctx, const char* dir, MonHostListFn fn, void* user)
{
    (void)ctx;
    if (same_path(dir, ROOT "/DUMPS")) {
        if (fn(user, "README.TXT") == 0 && fn(user, "CRASH-1.DUMP") == 0) (void)fn(user, "CRASH-2.DUMP");
        return 0;
    }
    if (!same_path(dir, ROOT "/GUEST")) return 1;
    (void)fn(user, "LETTER.SYMB");
    return 0;
}

static int fake_make_dir(void* ctx, const char* path)
{
    (void)ctx;
    if (s_made_n < 8) snprintf(s_made[s_made_n++], sizeof s_made[0], "%s", path);
    return 0;
}

static int fake_remove_dir(void* ctx, const char* path)
{
    (void)ctx;
    snprintf(s_removed_dir, sizeof s_removed_dir, "%s", path);
    return 0;
}

static int fake_remove(void* ctx, const char* path)
{
    (void)ctx;
    (void)path;
    return -1;
}

static int fake_rename(void* ctx, const char* from, const char* to)
{
    (void)ctx;
    (void)from;
    (void)to;
    return -1;
}

static int made(const char* path)
{
    for (int i = 0; i < s_made_n; i++)
        if (same_path(s_made[i], path)) return 1;
    return 0;
}

int main(void)
{
    static const MonDirectoryHost fake = {NULL,          fake_stat,   fake_list,  fake_make_dir,
                                          fake_remove_dir, fake_remove, fake_rename};
    MonHostServices h = {0};
    char path[256];

    check(mon_host_files() == mon_host_files_builtin(), "no table: the built-in host folders");

    mon_config_set_sintran_root(ROOT);
    mon_config_set_current_user("GUEST");
    h.directories = &fake;
    mon_host_services_set(&h);
    check(mon_host_files() == &fake, "the table's entry is used");

    /* Not in GUEST, found by the host under SYSTEM: the GFILI fallback asked the host. */
    check(mon_translate_path_lookup("PROG", "DATA", path, sizeof path) == 0, "lookup works");
    check(same_path(path, ROOT "/SYSTEM/PROG.DATA"), "the SYSTEM file the host has is found");
    check(s_stats >= 2, "own and SYSTEM asked of the host");
    check(made(ROOT "/GUEST"), "the user's folder is made by the host");

    check(mon_directory_has_entries(ROOT "/GUEST") == 1, "a folder with a file: from the host's list");
    check(mon_directory_has_entries(ROOT "/NOBODY") == 0, "no such folder: no entries");
    check(mon_remove_empty_directory(ROOT "/GUEST") == 0 && same_path(s_removed_dir, ROOT "/GUEST"),
          "the folder is removed by the host");
    check(!mon_host_not_plain(ROOT "/SYSTEM/PROG.DATA"), "a plain file by the host's stat");

    {
        char dumps[4][20];
        size_t n = 0;
        check(mon_dump_host_list(ROOT "/DUMPS", dumps, 4, &n) == 0 && n == 2 &&
                  strcmp(dumps[0], "CRASH-1") == 0 && strcmp(dumps[1], "CRASH-2") == 0,
              "a folder listing of the file layer (the dumps) comes from the host");
        check(mon_dump_host_list(ROOT "/NOBODY", dumps, 4, &n) == 0 && n == 0, "no folder: no dumps");
    }

    mon_host_services_set(NULL);
    check(mon_host_files() == mon_host_files_builtin(), "table taken away: the built-in again");

    /* The built-in host makes every folder of an absolute path. On Windows the path starts with a
     * drive (C:/...); _mkdir("C:") and stat("C:") both fail there, so the walk must start after the
     * drive, or no user folder can be made under a root such as C:/SINTRAN. */
    {
        const char* t = getenv("TEMP");
        char deep[512];
        struct stat st;
        if (!t) t = getenv("TMPDIR");
        if (!t) t = "/tmp";
        (void)snprintf(deep, sizeof deep, "%s/ndmon-ensure-dir-test/A/B", t);
        check(mon_ensure_directory(deep) == 0, "every folder of an absolute path made (a drive is not made)");
        check(stat(deep, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR, "the deepest folder is there");
        (void)mon_remove_empty_directory(deep);
        (void)snprintf(deep, sizeof deep, "%s/ndmon-ensure-dir-test/A", t);
        (void)mon_remove_empty_directory(deep);
        (void)snprintf(deep, sizeof deep, "%s/ndmon-ensure-dir-test", t);
        (void)mon_remove_empty_directory(deep);
    }

    printf("host_files: %d of %d checks passed\n", s_checks - s_failed, s_checks);
    return s_failed ? 1 : 0;
}
