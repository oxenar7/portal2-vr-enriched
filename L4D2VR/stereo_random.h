#pragma once

// Hooks vstdlib's random float draws so both eyes of a stereo frame see the same material noise
// (see stereo_random_replay.h). vstdlib exports the three by name in every supported game:
// RandomFloat (the global stream), CUniformRandomStream::RandomFloat (the engine's and client's
// own streams; the global one calls into it) and CGaussianRandomStream::RandomFloat (the
// GaussianNoise proxy). Only draws made on the thread that renders the eyes, and only while an
// eye renders, are recorded or replayed; every other draw goes straight to the game.

#include "MinHook.h"
#include "stereo_random_replay.h"

#include <Windows.h>
#include <intrin.h>

namespace StereoRandom {

using GlobalFloatFn = float(__cdecl *)(float, float);
using StreamFloatFn = float(__thiscall *)(void *, float, float);

inline GlobalFloatFn g_GlobalFloat = nullptr;
inline StreamFloatFn g_UniformFloat = nullptr;
inline StreamFloatFn g_GaussianFloat = nullptr;
inline StereoRandomReplay g_Replay;
inline DWORD g_RenderThread = 0;
inline bool g_Installed = false;
// A Gaussian draw calls the uniform stream, and the global draw calls a stream: only the
// outermost draw is the caller that counts.
inline thread_local int g_Depth = 0;

inline bool Recording()
{
    return g_Depth == 0 && GetCurrentThreadId() == g_RenderThread &&
           g_Replay.CurrentEye() != StereoRandomReplay::Eye::None;
}

inline float __cdecl GlobalFloat(float low, float high)
{
    if (!Recording()) return g_GlobalFloat(low, high);
    ++g_Depth;
    const float value = g_Replay.Draw(StereoRandomReplay::Caller(nullptr, _ReturnAddress()),
                                      [&] { return g_GlobalFloat(low, high); });
    --g_Depth;
    return value;
}

inline float __fastcall UniformFloat(void *stream, void *, float low, float high)
{
    if (!Recording()) return g_UniformFloat(stream, low, high);
    ++g_Depth;
    const float value = g_Replay.Draw(StereoRandomReplay::Caller(stream, _ReturnAddress()),
                                      [&] { return g_UniformFloat(stream, low, high); });
    --g_Depth;
    return value;
}

inline float __fastcall GaussianFloat(void *stream, void *, float mean, float deviation)
{
    if (!Recording()) return g_GaussianFloat(stream, mean, deviation);
    ++g_Depth;
    const float value = g_Replay.Draw(StereoRandomReplay::Caller(stream, _ReturnAddress()),
                                      [&] { return g_GaussianFloat(stream, mean, deviation); });
    --g_Depth;
    return value;
}

// Call once MinHook is initialised. False leaves the game's own random draws untouched.
inline bool Install()
{
    if (g_Installed) return true;
    HMODULE vstdlib = GetModuleHandleW(L"vstdlib.dll");
    if (!vstdlib) return false;
    void *const targets[] = {
        reinterpret_cast<void *>(GetProcAddress(vstdlib, "RandomFloat")),
        reinterpret_cast<void *>(GetProcAddress(vstdlib, "?RandomFloat@CUniformRandomStream@@UAEMMM@Z")),
        reinterpret_cast<void *>(GetProcAddress(vstdlib, "?RandomFloat@CGaussianRandomStream@@QAEMMM@Z"))};
    void *const detours[] = {reinterpret_cast<void *>(&GlobalFloat), reinterpret_cast<void *>(&UniformFloat),
                             reinterpret_cast<void *>(&GaussianFloat)};
    void **const originals[] = {reinterpret_cast<void **>(&g_GlobalFloat), reinterpret_cast<void **>(&g_UniformFloat),
                                reinterpret_cast<void **>(&g_GaussianFloat)};
    for (void *target : targets)
        if (!target) return false;
    int created = 0;
    for (; created < 3; ++created)
        if (MH_CreateHook(targets[created], detours[created], originals[created]) != MH_OK) break;
    if (created == 3) {
        int enabled = 0;
        for (; enabled < 3; ++enabled)
            if (MH_EnableHook(targets[enabled]) != MH_OK) break;
        if (enabled == 3) {
            g_Installed = true;
            return true;
        }
        for (int i = 0; i < enabled; ++i) MH_DisableHook(targets[i]);
    }
    for (int i = 0; i < created; ++i) MH_RemoveHook(targets[i]);
    return false;
}

inline void BeginEye(StereoRandomReplay::Eye eye)
{
    if (!g_Installed) return;
    g_RenderThread = GetCurrentThreadId();
    g_Replay.BeginEye(eye);
}

inline void EndEye()
{
    if (g_Installed) g_Replay.EndEye();
}

inline StereoRandomReplay::Counts TakeCounts() { return g_Replay.TakeCounts(); }

} // namespace StereoRandom
