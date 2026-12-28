#pragma once

#include <nitro/types.h>

#ifdef __cplusplus
#include <string>
#include <vector>
namespace SIM::Slot2 {
std::vector<std::string> Discover();
void Init(const char *name);
}
extern "C" {
#endif

BOOL SIM_CTRDG_IsInserted(void);
BOOL SIM_CTRDG_Copy(const void *src, void *dst, u32 size);
BOOL SIM_CTRDG_LoadFlash(void);
BOOL SIM_CTRDG_ReadFlash(u16 sector, u32 offset, void *dst, u32 size);
BOOL SIM_CTRDG_WriteSector(u16 sector, const void *src);
BOOL SIM_CTRDG_VerifyFlash(u16 sector, const void *src, u32 size);

// Group sector writes with the game's card save. Redirect CARD_PortSavePath
// to the returned staging path until EndSave. NULL means neither file is ready.
const char *SIM_CTRDG_BeginSave(const char *cardPath);
BOOL SIM_CTRDG_EndSave(BOOL commit);

#ifdef __cplusplus
}
#endif
