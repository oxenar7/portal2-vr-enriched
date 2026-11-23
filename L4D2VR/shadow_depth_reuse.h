#pragma once

#include <algorithm>
#include <cmath>

// Shadow maps of projected-texture lights (env_projectedtexture) once per stereo frame.
//
// Source renders every shadowed light's depth map in CClientShadowMgr::ComputeShadowDepthTextures
// (IClientShadowMgr slot 45), which ViewDrawScene calls for every main view, so the mod's two
// eyes render each map twice. The maps are seen from the lights, not from the eyes: the second
// eye can use the first eye's. Portal Stories: Mel keeps 5-8 such lights on in its chambers.
//
// Checked in client.dll of Portal 2, Alive & Kicking, Mel, Reloaded and Time Machine (same
// code in all five, 2026-11-23):
// - compute(const CViewSetup &view) uses the view only to cull lights whose frustum box is
//   outside it (BuildActiveShadowDepthList: origin, angles, fov, aspect, near and far), then
//   locks a depth texture per light, renders it and hands it to the engine's shadow manager.
//   It ends with shadowmgr PushSinglePassFlashlightStateEnabled(false) (slot 0x6C) and
//   SetSinglePassFlashlightRenderState(first light) (slot 0x68).
// - UnlockAllShadowDepthTextures (slot 30), at the end of the same main view, frees the locks,
//   sets the render state to none and pops that push (slot 0x70).
// So the first eye's unlock is held back and the second eye's compute is skipped: one push, one
// pop, and the textures stay locked until the second eye has drawn with them. The first eye
// culls with its origin moved back far enough that its frustum holds the second eye's.
namespace ShadowDepthReuse {

enum class Mode { Off, On, AB };

enum class ComputeAction {
    Original,          // run compute as the game does
    Widened,           // first eye: run compute with the culling view moved back
    CloseThenOriginal, // release the open pair (original unlock), then run compute
    CloseThenWidened,
    Skip               // second eye: the first eye's maps are still locked and bound
};

enum class UnlockAction { Original, Hold };

constexpr int kFirstEye = 1;  // Hooks::m_ActiveAimEye
constexpr int kSecondEye = 2;
constexpr float kMaxAngleDifference = 0.5f; // degrees; eyes share the head's angles
constexpr float kSeparationSlack = 1.5f;    // second eye within 1.5 eye separations
constexpr float kMinSeparation = 0.5f;      // units

inline bool NeedsClose(ComputeAction action)
{
    return action == ComputeAction::CloseThenOriginal || action == ComputeAction::CloseThenWidened;
}

// How far the second eye may be from the first one and still use its maps.
inline float MaxSecondEyeDistance(float eyeSeparation)
{
    return (std::max)(kMinSeparation, std::fabs(eyeSeparation) * kSeparationSlack);
}

// A frustum with the same angles and fov contains a copy of itself moved sideways by `distance`
// when its apex is moved back by distance / tan(half angle). Source's fov is horizontal and the
// vertical half angle is atan(tan(fov / 2) / aspect); the narrower one decides.
inline float CullPullback(float distance, float fovDegrees, float aspect)
{
    const float fov = (std::min)((std::max)(fovDegrees, 10.0f), 170.0f);
    float halfTan = std::tan(fov * 0.5f * 3.14159265f / 180.0f);
    if (aspect > 0.0f && std::isfinite(aspect))
        halfTan = (std::min)(halfTan, halfTan / aspect);
    return distance / halfTan;
}

inline float AngleDifference(float a, float b)
{
    float d = std::fmod(std::fabs(a - b), 360.0f);
    return d > 180.0f ? 360.0f - d : d;
}

struct View {
    float origin[3];
    float angles[3]; // pitch, yaw, roll in degrees
};

inline bool SameViewpoint(const View &first, const View &second, float maxDistance)
{
    const float dx = first.origin[0] - second.origin[0];
    const float dy = first.origin[1] - second.origin[1];
    const float dz = first.origin[2] - second.origin[2];
    if (!(std::sqrt(dx * dx + dy * dy + dz * dz) <= maxDistance))
        return false;
    for (int i = 0; i < 3; ++i)
        if (!(AngleDifference(first.angles[i], second.angles[i]) <= kMaxAngleDifference))
            return false;
    return true;
}

// Source's AngleVectors forward for (pitch, yaw).
inline void Forward(const float angles[3], float out[3])
{
    const float pitch = angles[0] * 3.14159265f / 180.0f;
    const float yaw = angles[1] * 3.14159265f / 180.0f;
    out[0] = std::cos(pitch) * std::cos(yaw);
    out[1] = std::cos(pitch) * std::sin(yaw);
    out[2] = -std::sin(pitch);
}

// The pairing of one stereo frame's compute and unlock calls.
class Pair {
public:
    // eye: Hooks::m_ActiveAimEye. wanted: reuse is on for this frame. sameViewpoint: for the
    // second eye, whether it is close to the first eye's view (eyes split by a portal are not).
    ComputeAction Compute(int eye, bool wanted, bool sameViewpoint)
    {
        const bool wasOpen = m_Open;
        if (eye == kFirstEye) {
            Reset();
            if (wanted) m_Open = true;
            if (wasOpen) return wanted ? ComputeAction::CloseThenWidened : ComputeAction::CloseThenOriginal;
            return wanted ? ComputeAction::Widened : ComputeAction::Original;
        }
        if (eye == kSecondEye && m_Open && m_FirstUnlockHeld && !m_Reused && sameViewpoint) {
            m_Reused = true;
            return ComputeAction::Skip;
        }
        Reset();
        return wasOpen ? ComputeAction::CloseThenOriginal : ComputeAction::Original;
    }

    UnlockAction Unlock(int eye)
    {
        if (m_Open && eye == kFirstEye && !m_FirstUnlockHeld) {
            m_FirstUnlockHeld = true;
            return UnlockAction::Hold;
        }
        // The second eye's unlock pops the first eye's push; anything else closes the pair too.
        Reset();
        return UnlockAction::Original;
    }

    // After the second eye: true when the first eye's push still waits for its pop, because the
    // second eye never reached compute or unlock. The caller then runs the original unlock.
    bool Finish()
    {
        const bool owed = m_Open;
        Reset();
        return owed;
    }

    bool Open() const { return m_Open; }

private:
    void Reset() { m_Open = m_FirstUnlockHeld = m_Reused = false; }

    bool m_Open = false;            // the first eye computed with reuse in mind
    bool m_FirstUnlockHeld = false; // its unlock was held back, so its push is still on
    bool m_Reused = false;          // the second eye skipped compute
};

} // namespace ShadowDepthReuse
