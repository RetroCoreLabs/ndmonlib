/*
 * The standard domains of the system, kept in SINTRANX/STANDARD-DOMAINS.json (mon_standard_domains.h).
 */

#include "mon_standard_domains.h"

#include "mon_config.h"
#include "mon_session.h"
#include "mon_path.h"
#include "mon_xat.h"

#include "cJSON.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int no(char *why, size_t whyn, const char *text)
{
    snprintf(why, whyn, "SINTRANX/" MON_STANDARD_DOMAINS_FILE ": %s", text);
    return -1;
}

/* The name in any case: SINTRAN III compares names without regard to case (the ND-500 monitor's "ND ada" was not
 * measured, so only the upper case is known to match; the lookup folds as the user file is looked up). */
static int same_name(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b))
            return 0;
    return *a == *b;
}

static int number(const cJSON *e, const char *key, uint32_t *v)
{
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(e, key);
    if (!cJSON_IsNumber(n) || n->valuedouble < 0.0 || n->valuedouble > 4294967295.0)
        return 0;
    *v = (uint32_t)n->valuedouble;
    return 1;
}

/* One walk of the table for both look-ups: by name (name not NULL) or the index-th entry in the file's order. */
static int walk(const char *name, size_t index, MonStandardDomain *out, char *why, size_t whyn)
{
    size_t at = 0;
    char path[MON_ROOT_PATH_MAX + 64];
    int missing = 0;
    snprintf(path, sizeof path, "%s/SINTRANX/" MON_STANDARD_DOMAINS_FILE,
             mon_config_get_sintran_root());
    cJSON *root = mon_json_load_file(path, &missing);
    if (root == NULL)
        return missing ? 0 : no(why, whyn, "not valid JSON");
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "domains");
    int rc = 0;
    if (!cJSON_IsArray(list))
    {
        rc = no(why, whyn, "no \"domains\" list");
        goto done;
    }
    const cJSON *e;
    cJSON_ArrayForEach(e, list)
    {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(e, "name");
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(e, "file");
        MonStandardDomain d;
        memset(&d, 0, sizeof d);
        if (!cJSON_IsString(n) || !cJSON_IsString(f) || strlen(n->valuestring) >= sizeof d.name ||
            strlen(f->valuestring) >= sizeof d.file || !number(e, "p", &d.p) ||
            !number(e, "tha", &d.tha))
        {
            rc = no(why, whyn, "an entry without a name, file, p and tha that fit");
            goto done;
        }
        const cJSON *dm = cJSON_GetObjectItemCaseSensitive(e, "dom");
        if (dm != NULL && !cJSON_IsBool(dm))
        {
            rc = no(why, whyn, "an entry whose \"dom\" is not true or false");
            goto done;
        }
        d.dom = cJSON_IsTrue(dm);
        if (name != NULL ? !same_name(n->valuestring, name) : at++ != index)
            continue;
        snprintf(d.name, sizeof d.name, "%s", n->valuestring);
        snprintf(d.file, sizeof d.file, "%s", f->valuestring);
        *out = d;
        rc = 1;
        goto done;
    }
done:
    cJSON_Delete(root);
    return rc;
}

int mon_standard_domain_find(const char *name, MonStandardDomain *out, char *why, size_t whyn)
{
    return walk(name, 0, out, why, whyn);
}

int mon_standard_domain_at(size_t index, MonStandardDomain *out, char *why, size_t whyn)
{
    return walk(NULL, index, out, why, whyn);
}

int mon_standard_domain_define(const MonStandardDomain *d, char *why, size_t whyn)
{
    char path[MON_ROOT_PATH_MAX + 64], tmp[MON_ROOT_PATH_MAX + 80];
    MonStandardDomain had;
    const int found = mon_standard_domain_find(d->name, &had, why, whyn);
    if (found != 0)
        return found < 0 ? -1 : 0;
    snprintf(path, sizeof path, "%s/SINTRANX", mon_config_get_sintran_root());
    if (mon_ensure_directory(path) != 0)
        return no(why, whyn, "the folder SINTRANX could not be made");
    snprintf(path, sizeof path, "%s/SINTRANX/" MON_STANDARD_DOMAINS_FILE,
             mon_config_get_sintran_root());
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    int missing = 0;
    cJSON *root = mon_json_load_file(path, &missing);
    if (root == NULL)
        root = cJSON_CreateObject();
    cJSON *list = root ? cJSON_GetObjectItemCaseSensitive(root, "domains") : NULL;
    if (root != NULL && list == NULL)
        list = cJSON_AddArrayToObject(root, "domains");
    cJSON *e = cJSON_CreateObject();
    if (root == NULL || !cJSON_IsArray(list) || e == NULL ||
        !cJSON_AddStringToObject(e, "name", d->name) ||
        !cJSON_AddStringToObject(e, "file", d->file) ||
        !cJSON_AddNumberToObject(e, "p", (double)d->p) ||
        !cJSON_AddNumberToObject(e, "tha", (double)d->tha) ||
        (d->dom && !cJSON_AddTrueToObject(e, "dom")) || !cJSON_AddItemToArray(list, e))
    {
        cJSON_Delete(e);
        cJSON_Delete(root);
        return no(why, whyn, "no memory");
    }
    const int ok = mon_json_save_file(path, tmp, root);
    cJSON_Delete(root);
    return ok ? 1 : no(why, whyn, "could not be written");
}
