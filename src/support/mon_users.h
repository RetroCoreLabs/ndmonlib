/*
 * mon_users.h - USERS.JSON as a tree, for the parts of ndmonlib that keep values in it. Inside
 * the library only; the thread that owns the SINTRAN state.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef MON_USERS_H
#define MON_USERS_H

struct cJSON;

/** @brief USERS.JSON parsed. @param missing Receives 1 when there is no file, else 0.
 *  @return The tree, the caller's to delete; NULL when not there or not valid JSON. */
struct cJSON *mon_users_load(int *missing);

/** @brief The first entry with the name. @param root The tree. @param user The name, case
 *  does not count. @return The entry, or NULL. */
struct cJSON *mon_users_find(struct cJSON *root, const char *user);

/** @brief Writes the tree in one step, mode 0600. @param root The tree. @return 1 when written. */
int mon_users_save(const struct cJSON *root);

#endif /* MON_USERS_H */
