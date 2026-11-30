# USERS.JSON - the user file of the SINTRAN root

SINTRAN III keeps every user of a directory in the directory's *user file*: one 64-byte
user entry a user (NDInsight `SINTRAN/Filesystem/on-disk-format/user-entry.md`). Some
monitor calls give values from that entry. The host file tree that ndmonlib works on has
no user file, so the SINTRAN root holds the values in a JSON file, `USERS.JSON`.

ndmonlib reads it with cJSON, the same JSON reader nd100x uses (the git submodule
`external/cJSON`, the same upstream and commit as nd100x's). The reader is
`mon_config_get_user_index` in `src/support/mon_config.c`; the file name is
`MON_CONFIG_USER_FILE` in `include/ndmon/mon_config.h`.

## The name

`USERS.JSON`: it is the user file of SINTRAN III, so it is named after it; capitals like the
other names the library keeps in the root (`SCRATCH`, `SYSTEM`); `.JSON` says what reads it.

## The format

```json
{
  "comment": "Slots of the user file on the lane-2 pack (ndtool -u, 2026-11-30).",
  "users": [
    { "name": "SYSTEM", "directory_index": 0, "user_index": 0 },
    { "name": "TEST",   "directory_index": 0, "user_index": 8 },
    { "name": "GUEST",  "directory_index": 0, "user_index": 9 }
  ]
}
```

| Key | Where | What |
|-----|-------|------|
| `users` | top | A list, one object a user. |
| `name` | user | The user name. Matched without regard to case; the first entry with the name counts. |
| `directory_index` | user | Byte 36 of the user entry: the index of the directory. A whole number 0 to 255. |
| `user_index` | user | Byte 37 of the user entry: the slot of the entry in the user file. A whole number 0 to 255. |

JSON numbers are decimal: slot 11B is written 9. The field names are the ones the user
entry page uses for bytes 36 and 37.

Every other key, at the top or in a user, is not read. `comment` is the usual place to say
where the numbers come from. More of the user entry (the file object indexes 217B needs,
friends, default file access) goes into the user's object under its own key when a monitor
call needs it and its values have been measured; none is defined yet.

## What a caller gets

`mon_config_get_user_index(user, &dir, &usr)` returns 1 and both indexes when the file names
the user. It returns 0, and writes nothing, when:

- there is no `USERS.JSON` in the root;
- the file is not valid JSON, or has no `users` list;
- no entry has the name;
- the first entry with the name has no whole number from 0 to 255 for either index.

A caller that gets 0 must not make up an index: 143B ExecutionInfo stops the program by name.

The file is read on every call; it is small, and it may change between runs.

## Where the numbers come from

SINTRAN III gives the slot of the user entry as the user index: under SINTRAN III VSX/500 L,
143B ExecutionInfo gave 0 for SYSTEM in slot 0 (nd-lang probe MC25), 9 for LANE2 in slot 11B
(MC29) and 11 for M8C in slot 13B (MC31), directory index 0 each time (BUGS.md M8). Read the
slots of a pack with `ndtool -u`.

Tests: `test/unit/test_user_file.c` (good file, missing file, bad JSON, unknown user, bad
indexes) and the 143B case in `test/integration/test_mon_handlers.c`.
