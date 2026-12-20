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

| `object_indexes` | user | The object index of each file of the user that a monitor call has asked about: `"NAME:TYPE": number`, name and type in capitals, a whole number 0 to 65535. Written by ndmonlib (see below); may be left out. |

Every other key, at the top or in a user, is not read, and is kept when ndmonlib writes the
file. `comment` is the usual place to say where the numbers come from. More of the user
entry (friends, default file access) goes into the user's object under its own key when a
monitor call needs it and its values have been measured.

## Page counts (221B CreateFile, CREATE-FILE)

| Key | Where | What |
|-----|-------|------|
| `ndfs.pages_reserved` | user | Bytes 28-31 of the user entry: the user's page quota. A whole number 0 to 2147483647. |
| `ndfs.object_blocks` | user | The user's object blocks, 1 to 16: each holds the entries of 256 files. Absent: 1, as CREATE-USER gives on a real pack. A new file past blocks * 256 is refused (CREATE-FILE: ATTEMPT TO CREATE TOO MANY FILES); 215B gives 305B for an index in a block not given. GIVE-OBJECT-BLOCKS raises it. Measured on lane 2: nd-lang docs/measurements/user-file-limit-2026-12-18.md. |
| `ndfs.pages_used` | user | Bytes 32-35: the pages the user's files hold. The same range. Written by ndmonlib. |

The key names are RetroIO's for the same fields (`NdfsPropertyBagKeys.PagesReserved`,
`PagesUsed`); `ndtool -u` prints the two values of a pack as `Reserved:` and `Used:`.

A contiguous file (221B or CREATE-FILE with a page count above 0) is charged to the user whose
folder it lies in, as SINTRAN III's CUSED does: used + count over reserved is refused with 075B
and nothing is written; else `ndfs.pages_used` grows by the count. The file's side file
`NAME.TYPE.xat` gets `"ndfs.pages_in_file": count`, and deleting the file (54B, DELETE-FILE)
takes that off `ndfs.pages_used` again. A user without both keys, or with a bad value, stops a
create with a page count by name; a create with 0 pages (an indexed file) does not read them.
Measured on lane 2 and read from the carved code: ndmonlib `docs/BUGS.md` M23.

A tool that only shows the two counts reads them with `mon_config_get_user_pages(user, &reserved,
&used)`: it never writes the file, and a user without both keys, or with a bad value, gives
`MON_USER_PAGES_NOT_KNOWN` and nothing in the two counts - the tool shows them as not known, never
as 0. `mon_config_change_pages_used` writes the file and is for the file calls only.

## Passwords

| Key | Where | What |
|-----|-------|------|
| `ndfs.password` | user | Bytes 18-19 of the user entry: SINTRAN III's password word. A whole number 0 to 65535. The key name is RetroIO's. |
| `password` | user | `pbkdf2-sha256:<count>:<salt, 32 hex digits>:<hash, 64 hex digits>`, count 1 to 10000000 (600000 in a new one). |

No `password`, and no word or word 0: the user has no password, and only the empty text is right.
Both values are of the typed text with bit 7 off and 141B to 175B taken as 101B to 135B, as LOGIN
does on lane 2 (nd-lang `docs/measurements/log-in-out-2026-12-02.md` section 2). The word is: from 0,
for each character, rotate left 3 in 16 bits and add the character. `password` decides when it is
there; with the word alone any text of the same word is right. A key of the wrong form is an error
that names the key. ndmonlib writes both keys or takes both out, in one write, and only when they are
still what the caller read. The functions are in `include/ndmon/mon_password.h`, tests in
`test/unit/test_password.c`.

The word is as good as the password, so `USERS.JSON` and `USERS.JSON.TMP` are made with mode 0600
(on Windows: the folder's access list) whenever ndmonlib writes the file, and no SINTRAN file name
reaches them (BUGS.md M54). A file made by hand keeps its mode until that first write.

There is no project-password key. A project password is not a user's: SINTRAN III keeps background
projects and their passwords in `PROJNAM:DATA`, made by the accounting system (System Supervisor
ND-30.003.7 chapter 9). With no background accounting, 241B NewUser does not check it (measured on lane 2,
nd-lang `docs/measurements/moncall-241b-project-password-2026-12-09.md`), and ndmonlib has no background
accounting (BUGS.md M105).

## Object indexes (217B GetAllFileIndexes)

SINTRAN III gives each file the slot of its object entry in the user's object file
(measured on lane 2: a new file of LANE2 got 14B, the next 15B; nd-lang
`docs/measurements/moncall-217b-2026-11-30.md`). The host file tree has no object file, so
ndmonlib hands the numbers out itself:

- A file gets its number when it is made (CREATE-FILE, 221B CreateFile, a quoted name opened
  by 50B, a new COPY-FILE destination, `mon_file_create_private`): the lowest number from 0
  that no other file of that user holds, a number a delete freed included. Lane 2 does the
  same with its FILE numbers (sintranx `src/docs/measurements-command-class-and-case.md`
  section 4: B, C, D made after A got 1, 2, 3; E made after C was deleted got 2; K made after
  A was deleted got 0). A file the host put in the folder without a number gets one the first
  time a monitor call or LIST-FILES asks for it, and before a new file is numbered; such files
  are numbered in name order. The number is stored under the user:

  ```json
  { "name": "LANE2", "directory_index": 0, "user_index": 9,
    "object_indexes": { "G217-A:DATA": 0, "G217-B:DATA": 1 } }
  ```

- After that the file keeps its number, also in the next run, and no other file is
  renumbered when one is deleted (lane 2 did not renumber). LIST-FILES lists in number order.
- A file deleted through ndmonlib (54B DeleteFile, DELETE-FILE through 70B) is taken out,
  so its number is free for the next new file (measured on lane 2, above). A file deleted on the host by hand keeps its
  entry until it is taken out by hand.
- The numbers do not match the slots a real disk would give. This is an emulator choice the
  owner accepted (2026-11-30); it is written in the 217B YAML `emulation:` block too.
- The file is written in one step: the new text goes to `USERS.JSON.TMP`, which then takes
  the place of `USERS.JSON`. cJSON writes the whole tree again, so every key stays, but the
  spacing is cJSON's (tabs).
- A missing or broken `USERS.JSON`, a user it does not name, or an `object_indexes` that is
  not an object of whole numbers 0 to 65535 gives no number and nothing is written: 217B
  then stops the program by name.

Functions: `mon_config_get_object_index(user, "NAME:TYPE", &dir, &usr, &obj)` and
`mon_config_forget_object_index(user, "NAME:TYPE")` in `src/support/mon_config.c`. The file
layer calls them (`mon_file_indexes` and `mon_file_delete` in `src/support/mon_file_table.c`);
the user is the folder the file lies in.

## The user entry (44B GetUserEntry) and the enter count

MON 44B gives the whole 64-byte user entry (nd-lang `docs/measurements/user-entry-enter-count-2026-12-07.md`).
`mon_config_user_entry` builds it from these keys of the user; a key that is not there, or out of its
range, stops 44B by name:

| Bytes | Key | What |
|-------|-----|------|
| 0 | - | 201B: a used user entry |
| 1 | `ndfs.enter_count` | Log-ins of the user that have not logged out, 0 to 255. Written by ndmonlib. |
| 2-17 | `name` | In capitals, then 047B, then 0 |
| 18-19 | `ndfs.password` | The password word; not there: 0 |
| 20-23 | `ndfs.user_date_created` | ND date word (`mon_nd_date_of`); CREATE-USER writes it |
| 24-27 | `ndfs.last_entered` | ND date word of the last log-in. Written by ndmonlib. |
| 28-35 | `ndfs.pages_reserved`, `ndfs.pages_used` | As above |
| 36, 37 | `directory_index`, `user_index` | As above |
| 38-39, 46-47 | - | 0 (every entry read on lane 2) |
| 40-41 | `ndfs.default_file_access` | The access word of a new file |
| 42-45 | - | The user index, twice |
| 48-63 | `ndfs.friends` | Eight words from `NAME=LETTERS` in slot order, an empty item a free slot (`,UTILITY=R`: slot 0 free): bit 15 in use, bits 12-8 D C A W R, bits 7-0 the friend's user index; not there: no friends |

A log-in (`mon_session_set_user`: the ENTER dialogue, a TAD log-in, a host that logs a terminal in)
adds 1 to `ndfs.enter_count` and writes the clock's time into `ndfs.last_entered`; the LOGOUT takes
the 1 off. SINTRAN III keeps the count in the entry on the pack, so a count left by a log-in that never
logged out stays: the lane-2 pack holds 1 for SYSTEM and RT with nobody logged in. A user with no
`ndfs.enter_count` key is not counted.

What the lane-2 pack (nd100x `ND5000.IMG`) holds, read byte for byte on 2026-12-09: byte 1 is 1 for
SYSTEM and RT and 0 for the other seven (RONNY included). A test root that gives SYSTEM another count
did not take it from this pack.

CREATE-USER writes every key of the entry: the new user's entry on lane 2 (CREATE-USER M55NEW, nd-lang
`docs/measurements/create-user-entry-and-escape-function-2026-12-09.md`) held enter count 0, the clock's
time as date created, last entered 0, 0 pages reserved and used, access 001777B, and the slot in bytes 37,
42-43 and 44-45.

**A USERS.JSON written by hand** (name and indexes only) stops 44B by name. Fill it from the user
entries of a pack, by user name, with `tools/users_json_from_pack.py PACK.IMG USERS.JSON --ndfs-py
<norskdata-ndfs>/ndfs-py/src` (prints what it would fill) and then the same with `--write`. It copies
the six keys above from the pack's entry, never changes a key that is there, and names a user the pack
does not have. Run it with the SINTRAN root not in use. `ndfs.pages_used` then holds the pack's count
until ndmonlib writes it again.
Key names are RetroIO's (`NdfsPropertyBagKeys.EnterCount`, `UserDateCreated`, `LastDateEntered`).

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
indexes), the 143B case and `test_guioi_217B` (object indexes: a new file's number, the same again,
a new run, two users, a deleted file, a broken file) in `test/integration/test_mon_handlers.c`;
`test_file_numbers` and `test_file_numbers_seventh` in `test/unit/test_command_files.c` (the
lane-2 numbering run and seventh.corpus).

## Friends (CREATE-FRIEND, DELETE-FRIEND, SET-FRIEND-ACCESS, LIST-FRIENDS, SET-INITIAL-FRIEND-ACCESS)

| Key | Where | What |
|-----|-------|------|
| `ndfs.friends` | user | The eight friend slots in order, `NAME=LETTERS` for a slot in use, an empty item for a free one. SINTRAN III leaves a deleted friend's slot free, the next CREATE-FRIEND takes the first free slot, and LIST-FRIENDS prints the slot number, so the free slots are kept. Free slots after the last used one are not written; no friend at all removes the key. RetroIO and the file rights pass empty items over. |
| - | - | The access a new friend gets (SET-INITIAL-FRIEND-ACCESS) is **not** in this file. SINTRAN III keeps it in memory: set to RWACD, then a new start of the lane-2 pack, and the next CREATE-FRIEND gave READ again. ndmonlib keeps it in the system record (`MonSystem.initial_friend_access`), READ at every start. A key `ndfs.initial_friend_access` left in an older file is not read. |

Measured on lane 2: nd-lang `docs/measurements/friends-2026-12-09.md`.

### A file in another user's directory (CREATE-FILE (USER)NAME)

The friend entries and the default access above decide whether a user may make a file in another user's
directory, for example `CREATE-FILE (SYSTEM)NAME:TYPE,0`, typed at `@` or given by a program through 70B:

- The caller needs the DIRECTORY right (D) at the access level that applies to it in that directory: the
  friend level if the caller is one of the owner's friends, otherwise the public level.
- COMMON (C) does not matter: friend RWAD made the file, and friend RWAC did not.
- Without D, SINTRAN prints `NOT DIRECTORY ACCESS` and makes no file. 70B never skips.
- The new file belongs to the directory's owner, and it gets the owner's default file access, not the
  caller's.

Measured on lane 2: nd-lang `docs/measurements/create-file-friend-access-lane2-2026-12-20.md` (cases 0 to 5)
and `docs/measurements/create-file-user-prefix-70b-lane2-2026-12-20.md`.

## What lasts past a new start

Measured on lane 2 by setting each value, stopping the machine after LOGOUT and booting the same pack again
(nd-lang `docs/measurements/per-user-settings-2026-12-09.md`). What SINTRAN III keeps on the pack is kept in this
file or in the file's `.xat` side file; what it keeps in memory is kept in memory here too.

| Set by | Lasts on lane 2 | Kept by ndmonlib in |
|--------|-----------------|---------------------|
| CREATE-FRIEND, DELETE-FRIEND, SET-FRIEND-ACCESS | yes | `ndfs.friends` |
| SET-INITIAL-FRIEND-ACCESS | no (READ again) | memory only |
| SET-FILE-ACCESS | yes | the file's `.xat` (`rights`) |
| SET-DEFAULT-FILE-ACCESS | yes | `ndfs.default_file_access` (read by every new file; the command itself is not built) |
| GIVE-USER-SPACE, TAKE-USER-SPACE | yes | `ndfs.pages_reserved` |
| GIVE-OBJECT-BLOCKS | yes | `ndfs.object_blocks` |
| SET-TERMINAL-TYPE of another terminal | no (0 again) | memory only |
