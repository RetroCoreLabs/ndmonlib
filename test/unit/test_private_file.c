/*
 * test_private_file.c - a file made for one user alone (mon_file_create_private, the dump files)
 *
 * Builds and runs on Linux and on Windows.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <aclapi.h>
#define make_dir(p) _mkdir(p)
#else
#include <unistd.h>
#define make_dir(p) mkdir(p, 0755)
#endif

#include "ndmon/mon.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_table.h"

static int failures;
static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

/* Nobody but the user of this process may use the file. */
static int own_only(const char *path)
{
#ifdef _WIN32
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PSECURITY_DESCRIPTOR sd = NULL;
    PACL acl = NULL;
    HANDLE token;
    DWORD n = 0, revision = 0;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    ACCESS_ALLOWED_ACE *ace = NULL;
    if (GetNamedSecurityInfoA((char *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &acl, NULL, &sd) !=
            ERROR_SUCCESS ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return 0;
    const int ok = GetTokenInformation(token, TokenUser, user, sizeof user, &n) && acl && acl->AceCount == 1 &&
                   GetAce(acl, 0, (void **)&ace) && ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                   EqualSid((PSID)&ace->SidStart, ((TOKEN_USER *)user)->User.Sid) &&
                   GetSecurityDescriptorControl(sd, &control, &revision) && (control & SE_DACL_PROTECTED) != 0;
    CloseHandle(token);
    LocalFree(sd);
    return ok;
#else
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & 0777) == 0600;
#endif
}

int main(void)
{
    char root[300], dir[400], path[600], why[300] = "";
#ifdef _WIN32
    char temp[200];
    (void)GetTempPathA(sizeof temp, temp);
    (void)snprintf(root, sizeof root, "%sndmon-private-%lu", temp, (unsigned long)GetCurrentProcessId());
#else
    (void)snprintf(root, sizeof root, "/tmp/ndmon-private-%ld", (long)getpid());
#endif
    (void)snprintf(dir, sizeof dir, "%s/RONNY", root);
    if (make_dir(root) != 0 || make_dir(dir) != 0)
    {
        perror(root);
        return 1;
    }
    (void)snprintf(path, sizeof path, "%s/USERS.JSON", root);
    FILE *f = fopen(path, "wb");
    if (f)
    {
        fputs("{\"users\": [{\"name\": \"RONNY\", \"directory_index\": 0, \"user_index\": 1}, {\"name\": \"NEWBIE\", \"directory_index\": 0, \"user_index\": 2}]}", f);
        fclose(f);
    }
    mon_init();
    mon_config_set_sintran_root(root);
    const int r = mon_file_create_private("RONNY", "SECRET-001", "DUMP", path, sizeof path, why, sizeof why);
    check(r == 0, "the file is made");
    if (r != 0) printf("  %d %s\n", r, why);
    check(own_only(path), "only the user of this process may use it");
    check(mon_file_create_private("RONNY", "SECRET-001", "DUMP", path, sizeof path, why, sizeof why) ==
              MON_FILE_CREATE_EXISTS,
          "a second one of the name is not made");
    {
        /* a user with no folder yet: the folder is made with the file (BUGS.md M206) */
        char p2[600];
        check(mon_file_create_private("NEWBIE", "SECRET-002", "DUMP", p2, sizeof p2, why, sizeof why) == 0,
              "a user with no folder yet: the file and its folder are made");
    }
    f = fopen(path, "r+b");
    char got[4] = "";
    check(f && fwrite("abc", 1, 3, f) == 3 && fseek(f, 0, SEEK_SET) == 0 && fread(got, 1, 3, f) == 3 &&
              strcmp(got, "abc") == 0,
          "its user writes and reads it");
    if (f) fclose(f);
    char cmd[500];
#ifdef _WIN32
    (void)snprintf(cmd, sizeof cmd, "rmdir /s /q \"%s\"", root);
#else
    (void)snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
#endif
    check(system(cmd) == 0, "the folder is removed");
    return failures ? 1 : 0;
}
