#include <simulator/sim_layered_fs.h>
#include <simulator/config/config_check.h>

#include <fstream>
#include <map>
#include <unordered_map>

namespace fs = std::filesystem;

namespace SIM::LayeredFS {
static constexpr char OrderFile[] = "mods.csv";
// Built before NitroMain. GUI edits never change open archives or the running game's lookup order.
static std::unordered_map<std::string, std::vector<fs::path>> sFiles;

static std::string Utf8(const fs::path &path)
{
    auto bytes = path.generic_u8string();
    return std::string(bytes.begin(), bytes.end());
}

std::vector<Mod> Discover()
{
    std::map<std::string, fs::path> folders;
    std::error_code error;
    for (fs::directory_iterator it("mods", error), end; !error && it != end; it.increment(error)) {
        std::error_code statusError;
        if (!fs::is_directory(it->symlink_status(statusError))) continue;
        std::string name = Utf8(it->path().filename());
        if (name.empty() || name.front() == '.' || name.find_first_of("\r\n") != std::string::npos) continue;
        folders.emplace(name, it->path());
    }

    // Only names found on disk are valid. A stale or edited CSV cannot supply a path.
    std::vector<Mod> mods;
    if (folders.empty()) return mods;
    std::ifstream order;
    if (fs::is_regular_file(OrderFile, error)) order.open(OrderFile);
    std::string line;
    while (std::getline(order, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 3 || line[line.size() - 2] != ',' || (line.back() != '0' && line.back() != '1')) continue;
        auto found = folders.find(line.substr(0, line.size() - 2));
        if (found == folders.end()) continue;
        mods.push_back({found->first, found->second, line.back() == '1'});
        folders.erase(found);
    }
    for (const auto &[name, folder] : folders) mods.push_back({name, folder, true});
    return mods;
}

bool Save(const std::vector<Mod> &mods)
{
    SIM_ConfigText text = {};
    SIM_ConfigText_Printf(&text, "#folder name,enabled\n");
    for (const auto &mod : mods) SIM_ConfigText_Printf(&text, "%s,%d\n", mod.name.c_str(), mod.enabled);
    bool saved = SIM_ConfigText_Save(&text, OrderFile);
    SIM_ConfigText_Free(&text);
    return saved;
}

static std::string Key(std::string path)
{
    for (char &c : path) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    while (path.starts_with("./")) path.erase(0, 2);
    return path;
}

void Init(bool enabled)
{
    sFiles.clear();
    if (!enabled) return;
    for (const auto &mod : Discover()) {
        if (!mod.enabled) continue;
        std::error_code error;
        fs::recursive_directory_iterator it(mod.folder, fs::directory_options::skip_permission_denied, error), end;
        for (; !error && it != end; it.increment(error)) {
            std::error_code statusError;
            if (!fs::is_regular_file(it->symlink_status(statusError))) continue;
            auto key = Key(Utf8(it->path().lexically_relative(mod.folder)));
            sFiles[key].push_back(it->path());
        }
        if (error) fprintf(stderr, "[mods] Could not finish scanning %s\n", mod.name.c_str());
    }
    fprintf(stderr, "[mods] Indexed %zu replacement file%s\n", sFiles.size(), sFiles.size() == 1 ? "" : "s");
}

size_t FileCount()
{
    return sFiles.size();
}
}

FILE *SIM_LayeredFS_Open(const char *path)
{
    using namespace SIM::LayeredFS;
    if (sFiles.empty()) return nullptr;
    auto found = sFiles.find(Key(path));
    if (found == sFiles.end()) return nullptr;
    for (const auto &candidate : found->second) {
        std::error_code error;
        if (!fs::is_regular_file(fs::symlink_status(candidate, error))) continue;
#ifdef SDK_BUILD_WIN64
        FILE *file = _wfopen(candidate.c_str(), L"rb");
#else
        FILE *file = fopen(candidate.c_str(), "rb");
#endif
        if (file) return file;
    }
    return nullptr;
}
