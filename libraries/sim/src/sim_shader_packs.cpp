#include <simulator/config/sim_config.h>
#include <simulator/glad/glad.h>
#include <simulator/sim_shader_packs.hpp>
#include <simulator/sim_shaders.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <utility>

namespace SIM::ShaderPacks {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static constexpr char Root[] = "shaderpacks";
static constexpr char ScreenFragment[] =
#include "shaders/pack_screen_fragment.glsl"
;
static constexpr char ExamplePost[] =
#include "shaders/example_post.glsl"
;
static constexpr char ExampleMaterial[] =
#include "shaders/example_material.glsl"
;

struct Sources {
    std::string material, post, error;
    bool operator==(const Sources &) const = default;
};

static Programs active;
static GLuint screenTexture;
static int screenWidth, screenHeight;
static std::string selected, error;
static Sources last;
static bool fullScreen, reload;
static Clock::time_point nextPoll;

std::vector<std::string> Discover()
{
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(Root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code status;
        if (!fs::is_directory(it->symlink_status(status))) continue;
        auto bytes = it->path().filename().generic_u8string();
        std::string name(bytes.begin(), bytes.end());
        if (SIM_Config_ValidShaderPack(name.c_str())) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool CreateExample(std::string &name)
{
    std::error_code ec;
    fs::create_directory(Root, ec);
    if (ec) return false;
    // Never replace a pack that the user has edited.
    for (int i = 1; i <= 100; ++i) {
        name = "Sunprint";
        if (i > 1) name += " " + std::to_string(i);
        fs::path folder = fs::path(Root) / name;
        if (fs::create_directory(folder, ec)) {
            std::ofstream post(folder / "post.glsl"), material(folder / "material.glsl");
            post << ExamplePost;
            material << ExampleMaterial;
            post.close();
            material.close();
            return post && material;
        }
        if (ec) return false;
    }
    return false;
}

static bool Read(const fs::path &path, std::string &source)
{
    std::error_code ec;
    auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found) return true;
    if (!fs::is_regular_file(status)) return false;
    auto size = fs::file_size(path, ec);
    if (ec || size == 0 || size > 65536) return false;
    std::ifstream file(path, std::ios::binary);
    source.resize(size);
    if (!file.read(source.data(), size) || file.peek() != EOF || source.find('\0') != std::string::npos) return false;
    if (source.starts_with("\xEF\xBB\xBF")) source.erase(0, 3);
    return !source.empty();
}

static Sources Load(const std::string &name)
{
    Sources files;
    std::error_code ec;
    if (!SIM_Config_ValidShaderPack(name.c_str())) {
        files.error = "Invalid pack folder name.";
        return files;
    }
    fs::path folder;
    try {
        folder = fs::path(Root) / std::u8string(name.begin(), name.end());
    } catch (const fs::filesystem_error &) {
        files.error = "Invalid pack folder name.";
        return files;
    }
    if (!fs::is_directory(fs::symlink_status(folder, ec))) {
        files.error = "Pack folder missing or inaccessible.";
    } else if (!Read(folder / "post.glsl", files.post)) {
        files.error = "Cannot read post.glsl. Use a regular text file of 1 to 65536 bytes.";
    } else if (!Read(folder / "material.glsl", files.material)) {
        files.error = "Cannot read material.glsl. Use a regular text file of 1 to 65536 bytes.";
    } else if (files.post.empty() && files.material.empty()) {
        files.error = "Expected post.glsl or material.glsl in the pack folder.";
    }
    return files;
}

static GLuint Build(const char *vertex, const char *fragment, const char *defines,
                    const std::string &hook, const char *label)
{
    // Keep the built-in main and all its outputs. Report hook lines relative to the file.
    std::string source(fragment);
    source.insert(source.find('\n', source.find("#version")) + 1, defines);
    source += "\n#line 1 1\n" + hook + "\n";
    GLuint result = BuildProgram(vertex, source.c_str(), error);
    if (!result) error = std::string(label) + " - " + error;
    return result;
}

static void Release(Programs &programs)
{
    for (GLuint id : { programs.material, programs.world, programs.screen }) {
        if (id) glDeleteProgram(id);
    }
    programs = {};
}

static void Apply(const Sources &files)
{
    Programs next;
    error = files.error;
    // Keep an unchanged stage when editing its partner. Compiling the large
    // 3D shader for each post edit is particularly slow on software drivers.
    if (error.empty() && !files.material.empty()) {
        if (!reload && active.material && files.material == last.material) {
            next.material = std::exchange(active.material, 0);
        } else {
            next.material = Build(G3VertexShader, G3FragmentShader, "#define SIM_PACK_MATERIAL\n",
                                  files.material, "material.glsl");
        }
    }
    if (error.empty() && !files.post.empty()) {
        if (!reload && files.post == last.post && (fullScreen ? active.screen : active.world)) {
            next.world = std::exchange(active.world, 0);
            next.screen = std::exchange(active.screen, 0);
        } else if (!fullScreen) {
            next.world = Build(G2VertexShader, G2FragmentShader, "#define SIM_PACK_WORLD\n", files.post, "post.glsl");
        } else {
            next.screen = Build(BloomVertexShader, ScreenFragment, "", files.post, "post.glsl");
        }
    }
    // A material and its post pass must either both work or both fall back.
    if (!error.empty()) {
        Release(next);
        std::fprintf(stderr, "[shaders] %s: %s Using built-in shaders.\n", selected.c_str(), error.c_str());
    } else if (!selected.empty()) {
        const char *target = next.screen ? "screen" : next.world ? "world" : "off";
        std::fprintf(stderr, "[shaders] Loaded %s (material=%s, post=%s)\n", selected.c_str(),
                     next.material ? "on" : "off", target);
    }
    Release(active);
    active = next;
    if (!active.screen && screenTexture) {
        glDeleteTextures(1, &screenTexture);
        screenTexture = 0;
        screenWidth = screenHeight = 0;
    }
}

const std::string &Error() { return error; }
void RequestReload() { reload = true; }

const Programs &Update(const char *name, bool screen, bool live)
{
    const bool changed = reload || selected != name || fullScreen != screen;
    if (!changed && (!*name || !live || Clock::now() < nextPoll)) return active;
    selected = name;
    fullScreen = screen;
    // Compare contents, including missing stages, so a failed edit is retried
    // only when it changes. Editors may replace a file within one clock tick.
    Sources files = selected.empty() ? Sources{} : Load(selected);
    if (changed || files != last) {
        Apply(files);
        last = std::move(files);
    }
    reload = false;
    nextPoll = Clock::now() + std::chrono::milliseconds(500);
    return active;
}

void DrawScreen()
{
    if (!active.screen) return;
    // The game viewport and quad VAO are still bound. Copy only the view,
    // before the cursor and ImGui, and leave the letterbox bars alone.
    GLint view[4], unit, texture, program;
    glGetIntegerv(GL_VIEWPORT, view);
    if (view[2] <= 0 || view[3] <= 0) return;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    if (!screenTexture) {
        glGenTextures(1, &screenTexture);
        glBindTexture(GL_TEXTURE_2D, screenTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, screenTexture);
    }
    if (screenWidth != view[2] || screenHeight != view[3]) {
        screenWidth = view[2];
        screenHeight = view[3];
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, screenWidth, screenHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, view[0], view[1], screenWidth, screenHeight);
    glUseProgram(active.screen);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(program);
    glBindTexture(GL_TEXTURE_2D, texture);
    glActiveTexture(unit);
}

void Destroy()
{
    Release(active);
    glDeleteTextures(1, &screenTexture);
    screenTexture = 0;
    screenWidth = screenHeight = 0;
    selected.clear();
    error.clear();
    last = {};
}
}
