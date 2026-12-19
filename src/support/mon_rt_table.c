/*
 * mon_rt_table - lookups in SINTRAN III's RT description table (mon_rt_table.h). The table itself is
 * generated: mon_rt_table_gen.c.
 */
#include "mon_rt_table.h"

#include <string.h>

uint16_t mon_rt_table_address(size_t number) {
    if (number >= MON_RT_TABLE_PLACES) return 0u;
    return (uint16_t)(MON_RT_TABLE_RTSTA + number * MON_RT_TABLE_WORDS);
}

int mon_rt_table_number(uint32_t address) {
    if (address < MON_RT_TABLE_RTSTA || address >= MON_RT_TABLE_RTEND) return -1;
    if ((address - MON_RT_TABLE_RTSTA) % MON_RT_TABLE_WORDS != 0u) return -1;
    return (int)((address - MON_RT_TABLE_RTSTA) / MON_RT_TABLE_WORDS);
}

const MonRtTablePlace* mon_rt_table_find(const char* name) {
    if (name == NULL || name[0] == '\0') return NULL;
    for (size_t n = 0; n < MON_RT_TABLE_PLACES; n++) {
        if (mon_rt_table[n].name != NULL && strcmp(mon_rt_table[n].name, name) == 0) return &mon_rt_table[n];
    }
    return NULL;
}
