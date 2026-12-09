#!/usr/bin/env python3
"""Fill the user-entry keys of a SINTRAN root's USERS.JSON from the user entries of a named pack.

    users_json_from_pack.py PACK.IMG USERS.JSON [--write] [--ndfs-py DIR]

MON 44B GetUserEntry builds the 64-byte user entry from keys of USERS.JSON (docs/users-json.md,
"The user entry") and stops by name when one is not there. A USERS.JSON written by hand often has
only name and indexes. This tool copies the missing keys, for each user found BY NAME on the pack,
from that user's entry on the pack, byte for byte as the pack holds them:

    byte 1       ndfs.enter_count
    bytes 20-23  ndfs.user_date_created
    bytes 24-27  ndfs.last_entered
    bytes 28-31  ndfs.pages_reserved
    bytes 32-35  ndfs.pages_used
    bytes 40-41  ndfs.default_file_access

A key that is already there is never changed. A user that is not on the pack is named and left
as it is. The pack is only read. Without --write, it prints what it would fill and writes nothing.
The pack is read with the norskdata-ndfs Python library (ndfs-py/src); give its folder with
--ndfs-py, or put it on PYTHONPATH.
"""
import argparse
import json
import os
import sys

FIELDS = (
    ("ndfs.enter_count", 1, 1),
    ("ndfs.user_date_created", 20, 4),
    ("ndfs.last_entered", 24, 4),
    ("ndfs.pages_reserved", 28, 4),
    ("ndfs.pages_used", 32, 4),
    ("ndfs.default_file_access", 40, 2),
)


def pack_entries(pack_path):
    from ndfs.filesystem import NdfsFileSystem  # pylint: disable=import-outside-toplevel
    with open(pack_path, "rb") as f:
        fs = NdfsFileSystem(f.read(), read_only=True)
    entries = {}
    for user in fs.get_users():
        raw = bytes(user.raw) if getattr(user, "raw", None) is not None else bytes(user.to_bytes())
        name = raw[2:18].split(b"'")[0].decode("ascii").upper()
        entries[name] = raw
    return entries


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("pack")
    ap.add_argument("users_json")
    ap.add_argument("--write", action="store_true", help="write USERS.JSON (default: only print)")
    ap.add_argument("--ndfs-py", help="the folder ndfs-py/src of norskdata-ndfs")
    args = ap.parse_args()
    if args.ndfs_py:
        sys.path.insert(0, os.path.abspath(args.ndfs_py))
    entries = pack_entries(args.pack)
    with open(args.users_json, "r", encoding="utf-8") as f:
        root = json.load(f)
    changed = 0
    for user in root.get("users", []):
        name = str(user.get("name", "")).upper()
        raw = entries.get(name)
        if raw is None:
            print(f"{name}: not on the pack, left as it is")
            continue
        for key, at, size in FIELDS:
            if key in user:
                continue
            user[key] = int.from_bytes(raw[at:at + size], "big")
            print(f"{name}: {key} = {user[key]} (pack bytes {at}-{at + size - 1})")
            changed += 1
    if args.write and changed:
        with open(args.users_json, "w", encoding="utf-8") as f:
            json.dump(root, f, indent="\t")
            f.write("\n")
        print(f"{changed} keys written to {args.users_json}")
    elif changed:
        print(f"{changed} keys would be written (give --write)")
    else:
        print("nothing to fill")
    return 0


if __name__ == "__main__":
    sys.exit(main())
