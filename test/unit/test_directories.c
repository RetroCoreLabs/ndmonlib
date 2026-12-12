/*
 * test_directories.c - the list of directories from the host (include/ndmon/mon_host_files.h,
 * docs/plan-host-services.md section 3.2): a name as typed, whole or short, to its directory, with
 * the answers of GDIRI (L07 006-S3FS @047402): exact wins at once, no match 026B DIRECTORY NOT
 * ENTERED, more than one short match 027B AMBIGUOUS DIRECTORY NAME. A fake host of two directories.
 */
#include <stdio.h>
#include <string.h>

#include "mon_host_files.h"
#include "mon_host_services.h"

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

    /* A host entry without the directory list: refused by name, never a made-up directory. */
    fake.dir_count = NULL;
    check(mon_hf_dir_count() == -1, "no dir_count: -1");
    check(mon_directory_find("PACK-ONE", &d) == -1, "no dir_count: find -1");

    mon_host_services_set(NULL);
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
