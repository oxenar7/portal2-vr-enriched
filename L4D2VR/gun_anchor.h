#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

// Where the gun is anchored while the player moves (issue #9, 2026-11-27).
//
// Source poses the viewmodel in CViewRender::SetUpViews (C_BasePlayer::CalcViewModelView), before
// RenderView. The gun used to be built from VR::m_SetupOrigin, which dRenderView only sets
// afterwards, so it stood where the player's eye was one frame earlier: speed x frame time behind
// the camera (about 2 units at 90 fps with the stick, 5 at 36 fps), swinging whenever the speed
// changed. CalcViewModelView receives this frame's eye, the same origin RenderView gets, so the
// gun is now built from it. Spencer0187's portal2vr-roomscale fork (commit 0524f03,
// dCalcViewModelView) builds its gun from that eye too, and players compared the two.
//
// The perf log measures both: how far the old anchor was from this frame's eye, and how far the
// eye CalcViewModelView got is from the one RenderView got.
namespace GunAnchor {

// A portal, a teleport or a level change moves the eye further than this in one frame; that is
// not the gun trailing.
constexpr float kMaxTrailUnits = 35.0f;
// Below this the player stands still.
constexpr float kMovingUnits = 0.1f;

struct Vec3 {
    float x, y, z;
};

inline float Distance(const Vec3 &a, const Vec3 &b)
{
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

class Trail {
public:
    // oldTrail: last frame's eye to this frame's eye (where the old code put the gun).
    // newTrail: the eye the gun was built from to this frame's eye; negative when the gun was
    // not posed this frame.
    void Add(float oldTrail, float newTrail)
    {
        if (!std::isfinite(oldTrail) || oldTrail > kMaxTrailUnits)
            return;
        ++m_Samples;
        m_OldMax = (std::max)(m_OldMax, oldTrail);
        if (oldTrail > kMovingUnits) {
            ++m_Moving;
            m_OldSum += oldTrail;
        }
        if (std::isfinite(newTrail) && newTrail >= 0.0f && newTrail <= kMaxTrailUnits) {
            ++m_Posed;
            m_NewMax = (std::max)(m_NewMax, newTrail);
        }
    }

    // " gunTrail=<old max>/<old mean while moving>/<new max>" in Source units, or "" without
    // samples. The new value is "-" when the gun was never posed (no gun, menus).
    std::string Format() const
    {
        if (!m_Samples)
            return {};
        char text[96];
        const double mean = m_Moving ? m_OldSum / m_Moving : 0.0;
        if (m_Posed)
            std::snprintf(text, sizeof(text), " gunTrail=%.1f/%.1f/%.1f", m_OldMax, mean, m_NewMax);
        else
            std::snprintf(text, sizeof(text), " gunTrail=%.1f/%.1f/-", m_OldMax, mean);
        return text;
    }

    void Clear() { *this = Trail{}; }

private:
    unsigned m_Samples = 0;
    unsigned m_Moving = 0;
    unsigned m_Posed = 0;
    float m_OldMax = 0.0f;
    float m_NewMax = 0.0f;
    double m_OldSum = 0.0;
};

// Where the aim line and ring are built each frame. They start at the gun's muzzle, so they must
// use the same eye as the gun. RenderView builds them once it has moved m_SetupOrigin to this
// frame's eye (roomscale did so already). UpdateTracking, at the end of the frame, built them
// from that frame's eye for the next one: one frame behind the gun since the gun follows the eye
// it is drawn with. It now builds them only for frames RenderView did not draw in stereo
// (menus, lost tracking), so the line and ring are never missing.
class AimSchedule {
public:
    // VR::Update, once per presented frame, before its UpdateTracking.
    void OnPresent() { ++m_Frame; }
    // RenderView built the line and ring for the frame it draws.
    void OnRender()
    {
        m_Rendered = m_Frame;
        m_HasRendered = true;
    }
    // For UpdateTracking: true when RenderView built them in the frame now ending, or will build
    // them in the frame it is drawing (a portal crossing rebuilds the pose inside RenderView).
    bool BuiltAtRender() const { return m_HasRendered && m_Rendered + 1 >= m_Frame; }

private:
    std::uint64_t m_Frame = 0;
    std::uint64_t m_Rendered = 0;
    bool m_HasRendered = false;
};

} // namespace GunAnchor
