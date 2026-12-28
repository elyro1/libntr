#ifndef LIBNTR_SIM_SHADER_PACKS_HPP
#define LIBNTR_SIM_SHADER_PACKS_HPP

#include <string>
#include <vector>

namespace SIM::ShaderPacks {
std::vector<std::string> Discover();
bool CreateExample(std::string &name);
const std::string &Error();
void RequestReload();

// Only the render thread swaps programs, between frames. Zero selects the built-in program.
struct Programs {
    unsigned int material = 0, world = 0, screen = 0;
};
const Programs &Update(const char *name, bool screen, bool live);
void DrawScreen();
void Destroy();
}
#endif
