#pragma once

#include <Windows.h>
#include <mutex>
#include <string>

#include "logger.h"

// The launcher writes the full 3D portal gun (setting FullGunModel) as one VPK of its own,
// VR\full_gun\pak01_dir.vpk in the game's folder (tools/full_gun_install.py), and deletes it when the
// setting is off. The game's own folders cannot carry it: every supported engine mounts only
// portal2_dlc<N> folders (the name is fixed in filesystem_stdio.dll), below the mod's folder, and
// Alive & Kicking keeps its gun in that mod folder. Loose files lose to any VPK wherever it is
// mounted. So the DLL mounts VR\full_gun at the head of the GAME search path, which mounts the VPK in
// it first (checked 2026-12-03 in Reloaded: the full gun's checksum in the game's memory). It does
// so from Direct3DCreate9, on the game's main thread, as the engine mounts paths of its own at run
// time, and before any map loads the gun.
namespace FullGunMount {

inline constexpr const char *kFolder = "VR\\full_gun";
inline constexpr const char *kPack = "pak01_dir.vpk";
// filesystem_stdio.dll's IFileSystem: AddSearchPath(path, pathID, addType) is slot 10 (IAppSystem's
// eight, IsSteam, MountSteamContent), and it takes three arguments (ret 0Ch), in the
// filesystem_stdio.dll of Portal 2, Alive & Kicking, Mel, Reloaded and Time Machine (checked
// 2026-12-03). PATH_ADD_TO_HEAD is 0.
inline constexpr const char *kInterface = "VFileSystem017";
inline constexpr int kAddSearchPathSlot = 10;
inline constexpr int kAddToHead = 0;

// The game's folder: where its exe (portal2.exe, aak.exe) is.
inline std::string GameRoot(const std::string &exePath)
{
    const auto slash = exePath.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : exePath.substr(0, slash);
}

namespace Detail {
inline std::mutex &Mutex() { static std::mutex mutex; return mutex; }
inline std::string &Pending() { static std::string pending; return pending; }
inline bool &LoggerReady() { static bool ready = false; return ready; }

// The mount runs before the mod's log has its path; its line waits for LoggerStarted.
inline void Note(const std::string &line)
{
    std::lock_guard<std::mutex> lock(Mutex());
    if (LoggerReady())
        Logger::Write(line);
    else
        Pending() = line;
}
}

// Called once Logger::Initialize has run.
inline void LoggerStarted()
{
    std::lock_guard<std::mutex> lock(Detail::Mutex());
    Detail::LoggerReady() = true;
    if (!Detail::Pending().empty())
        Logger::Write(Detail::Pending());
    Detail::Pending().clear();
}

// Mounts VR\full_gun when the launcher put a gun there. Runs once per process.
inline void Mount()
{
    static std::once_flag once;
    std::call_once(once, [] {
        char exe[MAX_PATH]{};
        const DWORD length = GetModuleFileNameA(nullptr, exe, MAX_PATH);
        if (!length || length >= MAX_PATH)
            return Detail::Note("Full 3D portal gun: the game's folder is unknown; the game's own gun stays");
        const std::string folder = GameRoot(exe) + "\\" + kFolder;
        const std::string pack = folder + "\\" + kPack;
        if (GetFileAttributesA(pack.c_str()) == INVALID_FILE_ATTRIBUTES)
            return Detail::Note("Full 3D portal gun: none in " + folder + " (launcher setting off, or not built for this game)");
        using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
        const HMODULE module = GetModuleHandleA("filesystem_stdio.dll");
        const auto create = module ? reinterpret_cast<CreateInterfaceFn>(GetProcAddress(module, "CreateInterface")) : nullptr;
        void *const fileSystem = create ? create(kInterface, nullptr) : nullptr;
        if (!fileSystem)
            return Detail::Note(std::string("Full 3D portal gun: filesystem_stdio.dll/") + kInterface +
                " not found; the game's own gun stays");
        using AddSearchPathFn = void(__thiscall *)(void *, const char *, const char *, int);
        (*reinterpret_cast<AddSearchPathFn **>(fileSystem))[kAddSearchPathSlot](fileSystem, folder.c_str(), "GAME", kAddToHead);
        Detail::Note("Full 3D portal gun: mounted " + folder + " at the head of the GAME search path");
    });
}

} // namespace FullGunMount
