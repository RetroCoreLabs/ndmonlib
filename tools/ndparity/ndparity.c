/*
 * ndparity - add or strip SINTRAN's even parity in bit 7 of text files on the PC, check a
 * file, or copy a file into or out of a SINTRAN user folder with the parity added or stripped.
 *
 *   ndparity [--root DIR] [--user NAME] ADD|STRIP|CHECK|FLAG|UNFLAG <file>...
 *   ndparity [--root DIR] [--user NAME] COPY-IN <pc-file> <(USER)NAME:TYPE>
 *   ndparity [--root DIR] [--user NAME] COPY-OUT <(USER)NAME:TYPE> <pc-file>
 *
 * The SINTRAN root is --root, else the environment variable SINTRAN_ROOT. --user is the user
 * taken when a SINTRAN name has no (USER). The work is done by ndmonlib (mon_parity.c), the
 * same code as the SHELL-PARITY command of the nd100x and nd500x shells.
 *
 * Exit: 0 every file went well, 1 a file did not, 2 a usage error.
 */
#include "ndmon/mon_config.h"
#include "ndmon/mon_parity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    int i = 1;
    const char *root = getenv("SINTRAN_ROOT");
    const char *user = NULL;
    while (i < argc && strncmp(argv[i], "--", 2) == 0) {
        if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            root = argv[i + 1];
            i += 2;
        } else if (strcmp(argv[i], "--user") == 0 && i + 1 < argc) {
            user = argv[i + 1];
            i += 2;
        } else {
            fprintf(stderr, "ndparity: unknown option %s\n", argv[i]);
            fprintf(stderr, "options: --root DIR (else SINTRAN_ROOT), --user NAME\n");
            mon_parity_usage(stderr, "ndparity");
            return 2;
        }
    }
    if (root && root[0]) mon_config_set_sintran_root(root);
    if (user) mon_config_set_current_user(user);
    MonParityAction action;
    if (i < argc && mon_parity_action_from_word(argv[i], &action) == 0 &&
        (action == MON_PARITY_COPY_IN || action == MON_PARITY_COPY_OUT) && !(root && root[0])) {
        fprintf(stderr, "ndparity: a copy needs the SINTRAN root: --root DIR or SINTRAN_ROOT\n");
        return 2;
    }
    int rc = mon_parity_command(stdout, "ndparity", argc - i, argv + i, 0);
    if (rc == 2) {
        fprintf(stderr, "options: --root DIR (else SINTRAN_ROOT), --user NAME\n");
    }
    return rc;
}
