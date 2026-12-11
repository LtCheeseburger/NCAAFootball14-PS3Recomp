#ifndef PS3RECOMP_CELL_SEARCH_H
#define PS3RECOMP_CELL_SEARCH_H
#include "ps3emu/ps3types.h"
#ifdef __cplusplus
extern "C" {
#endif
s32 cellSearchInitialize(u32 mode, u32 container, u32 callback, u32 userdata); /* NID 0xC81CCF8A */
s32 cellSearchFinalize(void); /* NID 0xBFAB7616 */
s32 cellSearchStartContentSearch(u32 type, u32 sortKey, u32 sortOrder, u32 outSearchId); /* NID 0x0591826F */
s32 cellSearchEnd(u32 searchId); /* NID 0x774033D6 */
void ps3_search_tick(void);
#ifdef __cplusplus
}
#endif
#endif
