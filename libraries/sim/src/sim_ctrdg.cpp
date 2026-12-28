#include <simulator/sim_ctrdg.h>
#include <simulator/config/sim_config.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#ifdef SDK_BUILD_WIN64
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace {
using Bytes = std::vector<u8>;
constexpr size_t SectorSize = 4096;
constexpr size_t FlashSize = 32 * SectorSize;
constexpr uintptr_t RomBase = 0x08000000;
constexpr uintptr_t FlashBase = 0x0a000000;
Bytes rom, flash;
fs::path save;

struct Transaction {
    Bytes staged, originalCard;
    fs::path temp, card;
    std::string cardTemp;
};
Transaction pending;

bool Regular(const fs::path &path)
{
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(path, ec));
}

#ifdef SDK_BUILD_WIN64
#define OPEN(path, mode) _wfopen((path).c_str(), L##mode)
#else
#define OPEN(path, mode) fopen((path).c_str(), mode)
#endif

bool Sync(FILE *file)
{
#ifdef SDK_BUILD_WIN64
    return fflush(file) == 0 && _commit(_fileno(file)) == 0;
#else
    return fflush(file) == 0 && fsync(fileno(file)) == 0;
#endif
}

Bytes Read(const fs::path &path, size_t limit, bool writable = false)
{
    std::error_code ec;
    if (!Regular(path)) return {};
    auto size = fs::file_size(path, ec);
    if (ec || !size || size > limit) return {};
    FILE *file = writable ? OPEN(path, "r+b") : OPEN(path, "rb");
    if (!file) return {};
    Bytes data(size);
    bool ok = fread(data.data(), 1, size, file) == size && fgetc(file) == EOF && !ferror(file);
    if (fclose(file) != 0 || !ok) return {};
    return data;
}

bool Create(const fs::path &path, const Bytes &data)
{
#ifdef SDK_BUILD_WIN64
    // Older Windows CRTs may ignore fopen's exclusive-create flag.
    int fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return false;
    FILE *file = _fdopen(fd, "wb");
    if (!file) {
        _close(fd);
        _wunlink(path.c_str());
        return false;
    }
#else
    FILE *file = fopen(path.c_str(), "wbx");
    if (!file) return false;
#endif
    bool ok = fwrite(data.data(), 1, data.size(), file) == data.size() && Sync(file);
    if (fclose(file) == 0 && ok && Read(path, data.size()) == data) return true;
    std::error_code ec;
    fs::remove(path, ec);
    return false;
}

bool Replace(const fs::path &from, const fs::path &to)
{
#ifdef SDK_BUILD_WIN64
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from.c_str(), to.c_str()) == 0;
#endif
}

bool Backup(const fs::path &card, const Bytes &original)
{
    for (int i = 1; i <= 9999; i++) {
        std::string suffix = ".slot2-" + std::to_string(i) + ".bak";
        auto gbaBackup = fs::path(save) += suffix;
        auto cardBackup = fs::path(card) += suffix;
        std::error_code ec;
        if (fs::exists(gbaBackup, ec) || (!card.empty() && fs::exists(cardBackup, ec))) continue;
        if (!Create(gbaBackup, flash)) return false;
        if (!card.empty() && !Create(cardBackup, original)) {
            fs::remove(gbaBackup, ec);
            return false;
        }
        fprintf(stderr, "[slot2] Backed up saves with suffix %s\n", suffix.c_str());
        return true;
    }
    return false;
}

// Exclusive creation also serializes writers in other game windows. Never
// reuse staging files left by an interrupted transfer.
bool Begin(const fs::path &card)
{
    if (!pending.staged.empty() || flash.empty()) return false;
    auto temp = fs::path(save) += ".slot2.tmp";
    if (!Create(temp, flash)) return false;
    std::error_code ec;
    Bytes original;
    if (!card.empty()) original = Read(card, 8 * 1024 * 1024, true);
    std::string cardTemp = card.string() + ".slot2.tmp";
    if (Read(save, FlashSize, true) != flash || (!card.empty() && original.empty())
        || !Backup(card, original) || (!card.empty() && !Create(cardTemp, original))) {
        fs::remove(temp, ec);
        return false;
    }
    pending = {flash, std::move(original), temp, card, cardTemp};
    return true;
}

bool Publish()
{
    if (Read(pending.temp, FlashSize) != pending.staged || Read(save, FlashSize) != flash) return false;
    if (!pending.card.empty()) {
        if (Read(pending.card, pending.originalCard.size()) != pending.originalCard ||
            !Regular(pending.cardTemp)) return false;
        FILE *file = fopen(pending.cardTemp.c_str(), "r+b");
        if (!file) return false;
        bool ok = Sync(file);
        if (fclose(file) != 0 || !ok || !Replace(pending.cardTemp, pending.card)) return false;
    }

    // Publish the receiving card first so a crash cannot lose the originals.
    if (!Replace(pending.temp, save)) {
        if (!pending.card.empty() && (!Create(pending.cardTemp, pending.originalCard)
            || !Replace(pending.cardTemp, pending.card))) {
            fprintf(stderr, "[slot2] Could not roll back card. Restore the matching backups.\n");
        }
        return false;
    }
    flash.swap(pending.staged);
    return true;
}
}

namespace SIM::Slot2 {
std::vector<std::string> Discover()
{
    std::vector<std::string> names;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status("ctrdg", ec))) return names;
    for (fs::directory_iterator it("ctrdg", ec), end; !ec && it != end; it.increment(ec)) {
        if (!Regular(it->path())) continue;
        auto bytes = it->path().filename().u8string();
        std::string name(bytes.begin(), bytes.end());
        if (name.size() >= sizeof(SIM_config_type::agbRom) || name.front() == ' ' ||
            name.find_first_of("\r\n;:\\") != std::string::npos) continue;
        if (name.ends_with(".gba") || name.ends_with(".GBA")) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

void Init(const char *name)
{
    rom.clear();
    flash.clear();
    if (!name || !*name) return;
    auto names = Discover();
    if (std::find(names.begin(), names.end(), name) != names.end()) {
        save = "ctrdg" / fs::path(reinterpret_cast<const char8_t *>(name));
        rom = Read(save, FlashBase - RomBase);
        save.replace_extension(".sav");
    }
    if (rom.size() < 0xc0) {
        rom.clear();
        fprintf(stderr, "[slot2] Cannot load ctrdg/%s\n", name);
    }
}
}

BOOL SIM_CTRDG_IsInserted(void)
{
    return !rom.empty();
}

BOOL SIM_CTRDG_Copy(const void *src, void *dst, u32 size)
{
    uintptr_t address = reinterpret_cast<uintptr_t>(src);
    if (address >= FlashBase && address < FlashBase + 0x10000)
        return SIM_CTRDG_ReadFlash(0, address - FlashBase, dst, size);
    uintptr_t offset = address - RomBase;
    if (!dst || offset >= rom.size() || size > rom.size() - offset) return FALSE;
    memcpy(dst, rom.data() + offset, size);
    return TRUE;
}

BOOL SIM_CTRDG_LoadFlash(void)
{
    if (rom.empty() || !pending.staged.empty()) return FALSE;
    flash = Read(save, FlashSize);
    if (flash.size() == FlashSize) return TRUE;
    flash.clear();
    fprintf(stderr, "[slot2] Expected a matching 128 KiB .sav in ctrdg/\n");
    return FALSE;
}

BOOL SIM_CTRDG_ReadFlash(u16 sector, u32 offset, void *dst, u32 size)
{
    const auto &data = pending.staged.empty() ? flash : pending.staged;
    size_t start = sector * SectorSize;
    if (!dst || start >= data.size() || offset > data.size() - start || size > data.size() - start - offset)
        return FALSE;
    memcpy(dst, data.data() + start + offset, size);
    return TRUE;
}

const char *SIM_CTRDG_BeginSave(const char *cardPath)
{
    if (!cardPath || !*cardPath || !Begin(cardPath)) {
        fprintf(stderr, "[slot2] Cannot stage saves. Check backups, permissions and competing writers.\n");
        return nullptr;
    }
    return pending.cardTemp.c_str();
}

BOOL SIM_CTRDG_EndSave(BOOL commit)
{
    if (pending.staged.empty()) return FALSE;
    bool ok = commit && Publish();
    std::error_code ec;
    if (!ok) {
        fs::remove(pending.temp, ec);
        if (!pending.card.empty()) fs::remove(pending.cardTemp, ec);
        fprintf(stderr, "[slot2] Save cancelled\n");
    }
    pending = {};
    return ok;
}

BOOL SIM_CTRDG_VerifyFlash(u16 sector, const void *src, u32 size)
{
    if (!src || sector >= 32 || size > SectorSize || flash.empty()) return FALSE;
    auto data = Read(pending.staged.empty() ? save : pending.temp, FlashSize);
    return data.size() == FlashSize && memcmp(data.data() + sector * SectorSize, src, size) == 0;
}

BOOL SIM_CTRDG_WriteSector(u16 sector, const void *src)
{
    if (!src || sector >= 32) return FALSE;
    bool single = pending.staged.empty();
    if (single && !Begin({})) return FALSE;
    FILE *file = OPEN(pending.temp, "r+b");
    bool ok = false;
    if (file) {
        ok = fseek(file, sector * SectorSize, SEEK_SET) == 0 &&
             fwrite(src, 1, SectorSize, file) == SectorSize && Sync(file);
        ok = fclose(file) == 0 && ok && SIM_CTRDG_VerifyFlash(sector, src, SectorSize);
    }
    if (ok) memcpy(pending.staged.data() + sector * SectorSize, src, SectorSize);
    return single ? SIM_CTRDG_EndSave(ok) : ok;
}
