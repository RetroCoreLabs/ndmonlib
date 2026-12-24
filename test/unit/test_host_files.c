/*
 * test_host_files.c - the file layer asks the host for its paths (include/ndmon/mon_host_files.h,
 * docs/plan-host-services.md section 3). A fake host answers for a SINTRAN root that is not on the
 * disc at all: the lookup, the folder making, the listing and the removing must all reach it.
 */
#include <stdint.h>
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

/* ---- mon_hf_open_read_stream: a file read whole through the host's own file entry (sintranx BUGS S113:
 * a program on an entered disc image is served only through mon_hf_open / mon_hf_pread) ---- */
static const char k_stream_path[] = "/no-such-host-folder/DISC/USER/PROG.PROG";
static unsigned char s_stream[3000];
static int s_stream_opens;
static int s_stream_closed;
static int s_stream_handle;
static int stream_open(void* ctx, const char* path, const char* mode, MonHostFile** out)
{
    (void)ctx;
    s_stream_opens++;
    if (strcmp(path, k_stream_path) != 0 || strcmp(mode, "rb") != 0) return -1;
    *out = (MonHostFile*)&s_stream_handle;
    return 0;
}
static long stream_pread(void* ctx, MonHostFile* f, uint64_t pos, void* buf, size_t n)
{
    (void)ctx;
    (void)f;
    if (pos >= sizeof s_stream) return 0;
    if (n > sizeof s_stream - pos) n = (size_t)(sizeof s_stream - pos);
    if (n > 700u) n = 700u; /* a host may give fewer bytes than asked */
    memcpy(buf, s_stream + pos, n);
    return (long)n;
}
static int stream_size(void* ctx, MonHostFile* f, uint64_t* out)
{
    (void)ctx;
    (void)f;
    *out = sizeof s_stream;
    return 0;
}
static int stream_close(void* ctx, MonHostFile* f)
{
    (void)ctx;
    (void)f;
    s_stream_closed++;
    return 0;
}

static void read_stream(void)
{
    MonDirectoryHost host;
    MonHostServices h = {0};
    const char* why = NULL;
    memset(&host, 0, sizeof host);
    host.open = stream_open;
    host.pread = stream_pread;
    host.size = stream_size;
    host.close = stream_close;
    for (size_t i = 0; i < sizeof s_stream; i++) s_stream[i] = (unsigned char)(i * 7u + 3u);
    h.directories = &host;
    mon_host_services_set(&h);
    FILE* f = mon_hf_open_read_stream(k_stream_path, &why);
    check(f != NULL && s_stream_opens == 1, "a file only the host's entry has: opened through its open");
    if (f)
    {
        unsigned char got[sizeof s_stream + 1];
        const size_t n = fread(got, 1, sizeof got, f);
        check(n == sizeof s_stream && memcmp(got, s_stream, sizeof s_stream) == 0,
              "every byte as the host gave it (the last one too), then the end");
        check(fseek(f, 100, SEEK_SET) == 0 && fgetc(f) == s_stream[100], "read again from a place");
        fclose(f);
    }
    check(s_stream_closed == 1, "the host's file closed");
    why = NULL;
    f = mon_hf_open_read_stream("/no-such-host-folder/DISC/USER/OTHER.PROG", &why);
    check(f == NULL && why != NULL && why[0] != '\0', "a name the host does not have: NULL with a reason");
    mon_host_services_set(NULL);
    why = NULL;
    f = mon_hf_open_read_stream("/no-such-host-folder/X.PROG", &why);
    check(f == NULL && why != NULL && strstr(why, "No such file") != NULL,
          "the built-in: a plain open, its error text");
}

/* ---- the same host file, for a file only the host's entry has (BUGS.md M213): a file inside an entered disc
 * image (sintranx: ndfs:<n>/USER/NAME.TYPE) has no local device and inode; it is known by its path ---- */
static int image_stat(void* ctx, const char* path, MonHostStat* out)
{
    (void)ctx;
    memset(out, 0, sizeof *out);
    if (strcmp(path, "ndfs:0/FLOPPY-USER/IN-DS-ID-EN-A00.INIT") == 0 || strcmp(path, "ndfs:0/FLOPPY-USER/OTHER.DATA") == 0) {
        out->exists = true;
        out->is_plain = true;
        out->size = 512u;
    }
    return 0;
}

static void same_image_file(void)
{
    static const MonDirectoryHost host = {NULL, image_stat};
    MonHostServices h = {0};
    h.directories = &host;
    mon_host_services_set(&h);
    check(mon_file_same_host_file("ndfs:0/FLOPPY-USER/IN-DS-ID-EN-A00.INIT", "ndfs:0/FLOPPY-USER/IN-DS-ID-EN-A00.INIT") == 1,
          "a file in a disc image: two opens of the same path are the same file");
    check(mon_file_same_host_file("ndfs:0/FLOPPY-USER/IN-DS-ID-EN-A00.INIT", "ndfs:0/FLOPPY-USER/OTHER.DATA") == 0,
          "two files of the same image: not the same file");
    check(mon_file_same_host_file("ndfs:0/FLOPPY-USER/NOT-THERE.DATA", "ndfs:0/FLOPPY-USER/NOT-THERE.DATA") == -1,
          "a path neither the local system nor the host has: cannot tell");
    mon_host_services_set(NULL);
}

int main(void)
{
    static const MonDirectoryHost fake = {NULL,          fake_stat,   fake_list,  fake_make_dir,
                                          fake_remove_dir, fake_remove, fake_rename};
    MonHostServices h = {0};
    char path[256];

    check(mon_host_files() == mon_host_files_builtin(), "no table: the built-in host folders");
    same_image_file();

    mon_config_set_sintran_root(ROOT);
    mon_config_set_current_user("GUEST");
    h.directories = &fake;
    mon_host_services_set(&h);
    check(mon_host_files() == &fake, "the table's entry is used");

    /* Not in GUEST, found by the host under SYSTEM: the GFILI fallback asked the host. */
    check(mon_translate_path_lookup("PROG", "DATA", path, sizeof path) == 0, "lookup works");
    check(same_path(path, ROOT "/SYSTEM/PROG.DATA"), "the SYSTEM file the host has is found");
    check(s_stats >= 2, "own and SYSTEM asked of the host");
    /* A look-up makes no folder (BUGS.md M206; up to 2026-12-24 it made the user's folder). A folder is still
     * made through the host's entry, when a file is renamed (or made) into it. */
    check(!made(ROOT "/GUEST"), "a look-up makes no folder");
    (void)mon_hf_rename(ROOT "/SYSTEM/PROG.DATA", ROOT "/NEWUSER/PROG.DATA"); /* the fake refuses the rename itself */
    check(made(ROOT "/NEWUSER"), "a rename into a folder not there: the folder is made by the host");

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

    read_stream();

    printf("host_files: %d of %d checks passed\n", s_checks - s_failed, s_checks);
    return s_failed ? 1 : 0;
}
