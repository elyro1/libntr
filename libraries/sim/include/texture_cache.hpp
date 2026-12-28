#ifndef LIBNTR_TEXTURE_CACHE_HPP
#define LIBNTR_TEXTURE_CACHE_HPP

#include <nitro/types.h>
#include <vector>

namespace SIM::G3 {
struct TextureInfo {
    u64 serial, lastUse, key;
    unsigned id, width, height, format, sourceBytes, paletteBytes;
};

// GL names are borrowed until the next cache mutation on the render thread.
void InspectTextures(std::vector<TextureInfo> &entries);
}

#endif
