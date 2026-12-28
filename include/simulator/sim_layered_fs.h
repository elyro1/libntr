#ifndef SIM_LAYERED_FS_H
#define SIM_LAYERED_FS_H

#include <stdio.h>

#ifdef __cplusplus
#include <filesystem>
#include <string>
#include <vector>

namespace SIM::LayeredFS {
struct Mod {
    std::string name;
    std::filesystem::path folder;
    bool enabled;
};

std::vector<Mod> Discover();
bool Save(const std::vector<Mod> &mods);
void Init(bool enabled);
size_t FileCount();
}

extern "C" {
#endif
FILE *SIM_LayeredFS_Open(const char *path);
#ifdef __cplusplus
}
#endif

#endif
