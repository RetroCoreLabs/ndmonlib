/*
 * test_directories.c - the list of directories from the host (include/ndmon/mon_host_files.h,
 * docs/plan-host-services.md section 3.2): a name as typed, whole or short, to its directory, with
 * the answers of GDIRI (L07 006-S3FS @047402): exact wins at once, no match 026B DIRECTORY NOT
 * ENTERED, more than one short match 027B AMBIGUOUS DIRECTORY NAME. A fake host of two directories.
 */
#include <stdio.h>
#include <string.h>

#include "mon_config.h"
#include "mon_host_files.h"
#include "mon_host_services.h"
#include "mon_path.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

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

static const char* const s_names[2] = {"PACK-ONE", "PACK-ONE-TWO"};

static int fake_dir_count(void* ctx)
{
    (void)ctx;
    return 2;
}

static int fake_dir_entry(void* ctx, int i, MonDirectoryInfo* out)
{
    (void)ctx;
    if (i < 0 || i > 1) return -1;
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, "%s", s_names[i]);
    out->index = i;
    out->is_main = (i == 0);
    out->is_default = (i == 0);
    out->read_only = (i == 1);
    /* The second directory is on a mounted image: its users are in a folder of their own
     * (docs entered-directories-2026-12-18.md in nd-lang, section 4 (a)). */
    if (i == 1) snprintf(out->host_root, sizeof out->host_root, "%s", "tdir-mount");
    return 0;
}

int main(void)
{
    MonDirectoryInfo d;

    /* The built-in (shell mode): one directory, PACK-ONE, index 0, main and default. */
    check(mon_hf_dir_count() == 1, "built-in: one directory");
    check(mon_directory_find("PACK-ONE", &d) == 0 && d.index == 0 && d.is_main && d.is_default,
          "built-in: PACK-ONE by its whole name");
    check(mon_directory_find("P", &d) == 0 && d.index == 0, "built-in: PACK-ONE by a short name");
    check(mon_directory_find("OTHER", &d) == 026, "built-in: another name is 026B");

    static MonDirectoryHost fake;
    memset(&fake, 0, sizeof fake);
    fake.dir_count = fake_dir_count;
    fake.dir_entry = fake_dir_entry;
    MonHostServices h = {0};
    h.directories = &fake;
    mon_host_services_set(&h);

    check(mon_hf_dir_count() == 2, "fake: two directories");
    check(mon_directory_find("PACK-ONE", &d) == 0 && d.index == 0,
          "the whole name wins over the longer one it is short for");
    check(mon_directory_find("PACK-ONE-TWO", &d) == 0 && d.index == 1 && d.read_only, "whole name");
    check(mon_directory_find("P-O-T", &d) == 0 && d.index == 1, "short name, part by part");
    check(mon_directory_find("PACK", &d) == 027, "short for both: 027B AMBIGUOUS DIRECTORY NAME");
    check(mon_directory_find("PACK-TWO", &d) == 026, "no directory: 026B DIRECTORY NOT ENTERED");
    check(mon_directory_find("X", &d) == 026, "no directory: 026B");

    /* The bytes of a file through the host entry (the built-in: a host folder's file): write at any byte,
     * read back, the size, cut, close. */
    {
        MonHostFile* f = NULL;
        unsigned char buf[16];
        uint64_t size = 0;
        const char* const tf = "tdir-bytes.tmp";
        mon_host_services_set(NULL); /* the built-in; the fake below has no bytes */
        check(mon_hf_open(tf, "w+b", &f) == 0 && f != NULL, "built-in: open w+b");
        check(f && mon_hf_pwrite(f, 0, "ABCDEF", 6) == 6, "built-in: pwrite at 0");
        check(f && mon_hf_pwrite(f, 100, "XY", 2) == 2, "built-in: pwrite at 100");
        check(f && mon_hf_size(f, &size) == 0 && size == 102, "built-in: size 102");
        check(f && mon_hf_pread(f, 2, buf, 3) == 3 && memcmp(buf, "CDE", 3) == 0, "built-in: pread at 2");
        check(f && mon_hf_pread(f, 50, buf, 2) == 2 && buf[0] == 0 && buf[1] == 0, "built-in: the gap reads 0");
        check(f && mon_hf_pread(f, 101, buf, 8) == 1 && buf[0] == 'Y', "built-in: pread cut at the end");
        check(f && mon_hf_pread(f, 500, buf, 8) == 0, "built-in: pread past the end: 0");
        check(f && mon_hf_truncate(f, 4) == 0 && mon_hf_size(f, &size) == 0 && size == 4, "built-in: truncate 4");
        check(f && mon_hf_flush(f) == 0, "built-in: flush");
        check(f && mon_hf_close(f) == 0, "built-in: close");
        f = NULL;
        check(mon_hf_open("tdir-none.tmp", "rb", &f) == -1 && f == NULL, "built-in: open rb of no file: -1");
        mon_hf_remove(tf);
        mon_host_services_set(&h);
    }

    /* (DIR:USER) in a file name: the directory is found in the entered list, whole or short, and the
     * file is in that directory's folder; the main directory's folder is the root. A directory not
     * entered, or a short name for two, gives no host path. */
    char path[512];
    mon_config_set_sintran_root("tdir-root");
    check(mon_translate_path("(PACK-ONE:LANE2)F:DATA", NULL, path, sizeof path) == 0 &&
              strcmp(path, "tdir-root" SEP "LANE2" SEP "F.DATA") == 0, "(PACK-ONE:LANE2): the root");
    check(mon_translate_path("(PACK-ONE-TWO:LANE2)F:DATA", NULL, path, sizeof path) == 0 &&
              strcmp(path, "tdir-mount" SEP "LANE2" SEP "F.DATA") == 0, "(PACK-ONE-TWO:LANE2): its folder");
    check(mon_translate_path("(P-O-T:LANE2)F:DATA", NULL, path, sizeof path) == 0 &&
              strcmp(path, "tdir-mount" SEP "LANE2" SEP "F.DATA") == 0, "(P-O-T:LANE2): short name, its folder");
    check(mon_translate_path("(:LANE2)F:DATA", NULL, path, sizeof path) == 0 &&
              strcmp(path, "tdir-root" SEP "LANE2" SEP "F.DATA") == 0, "(:LANE2): the root");
    check(mon_translate_path("(NODIR:LANE2)F:DATA", NULL, path, sizeof path) == -1, "(NODIR:LANE2): not entered, -1");
    check(mon_translate_path("(PACK:LANE2)F:DATA", NULL, path, sizeof path) == -1, "(PACK:LANE2): ambiguous, -1");
    /* Making the host path makes nothing (BUGS.md M206): a look-up of a short user once left a folder of the short
     * name on an entered floppy, which then fitted that short name exactly. The folder is made when a file is made
     * in it (mon_hf_open with w or a, mon_hf_rename to it). */
    {
        mon_host_services_set(NULL); /* the built-in host: it makes real folders, the fake has no make_dir */
        check(mon_translate_path("(PACK-ONE:LANE2)F:DATA", NULL, path, sizeof path) == 0 &&
                  !mon_hf_exists("tdir-root" SEP "LANE2"),
              "mon_translate_path made no user folder");
        MonHostFile* nf = NULL;
        check(mon_hf_open("tdir-mount" SEP "LANE2" SEP "F.DATA", "rb", &nf) != 0 && nf == NULL &&
                  !mon_hf_exists("tdir-mount" SEP "LANE2"),
              "open rb of a file in no folder: refused, no folder made");
        check(mon_hf_open("tdir-mount" SEP "LANE2" SEP "F.DATA", "wb", &nf) == 0 && nf != NULL,
              "open wb of a file in no folder: the folder is made with the file");
        if (nf) (void)mon_hf_close(nf);
        nf = NULL;
        check(mon_hf_exists("tdir-mount" SEP "LANE2" SEP "F.DATA"), "the new file is there");
        check(mon_hf_rename("tdir-mount" SEP "LANE2" SEP "F.DATA", "tdir-root" SEP "LANE2" SEP "G.DATA") == 0 &&
                  mon_hf_exists("tdir-root" SEP "LANE2" SEP "G.DATA"),
              "rename to a folder not there: the folder is made");
        mon_hf_remove("tdir-root" SEP "LANE2" SEP "G.DATA");
        mon_hf_remove_dir("tdir-mount" SEP "LANE2");
        mon_hf_remove_dir("tdir-mount");
        mon_hf_remove_dir("tdir-root" SEP "LANE2");
        mon_hf_remove_dir("tdir-root");
        mon_host_services_set(&h);
    }
    mon_hf_remove_dir("tdir-mount" SEP "LANE2");
    mon_hf_remove_dir("tdir-mount");
    mon_hf_remove_dir("tdir-root" SEP "LANE2");
    mon_hf_remove_dir("tdir-root");

    /* A host entry without the directory list: refused by name, never a made-up directory. */
    fake.dir_count = NULL;
    check(mon_hf_dir_count() == -1, "no dir_count: -1");
    check(mon_directory_find("PACK-ONE", &d) == -1, "no dir_count: find -1");
    {
        MonHostFile* f = (MonHostFile*)&fake;
        check(mon_hf_open("x", "rb", &f) == -1 && f == NULL, "no open: -1, never a made-up file");
    }

    mon_host_services_set(NULL);
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
