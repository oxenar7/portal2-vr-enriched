#pragma once

#include "tracking_space.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>

namespace RoomscaleMotion {

inline bool HasManualInput(float forward, float side, float up, bool movementButton)
{
    return movementButton || !std::isfinite(forward) || !std::isfinite(side) ||
        !std::isfinite(up) || std::fabs(forward) > 0.001f ||
        std::fabs(side) > 0.001f || std::fabs(up) > 0.001f;
}

struct Eligibility {
    bool sixDof = false;
    bool trackingValid = false;
    bool legacyYaw = false;
    bool gameplay = false;
    bool cursorVisible = true;
    bool hasPlayer = false;

    bool Allowed() const
    {
        return sixDof && trackingValid && legacyYaw && gameplay && !cursorVisible && hasPlayer;
    }
};

struct MotorSummary {
    std::uint64_t requestedCommands = 0;
    std::uint64_t manualCommands = 0;
    std::uint64_t airborneCommands = 0; // walk requests held back off the ground
    float maximumErrorUnits = 0.0f;
    std::uint64_t ridingFrames = 0;     // frames on a moving floor
    std::uint64_t ridingCommands = 0;   // walk requests made while on one
    float carriedUnits = 0.0f;          // how far the floors carried the walk target
    float ridingMaximumErrorUnits = 0.0f;
};

// An entity posed as the client draws it this frame. Key 0 is the world or nothing: a floor
// that never moves.
struct FloorPose {
    std::uintptr_t key = 0;
    Vector origin{0, 0, 0};
    float yaw = 0.0f; // degrees
};

// What the player stands on, and the top of its move-parent chain (itself without a parent).
// The feet can step between parts of one vehicle: Mel's tram floor is several models on one
// train, so a change of part is followed through the train they share.
struct Ground {
    FloorPose part;
    FloorPose root;
};

// Experimental feedback against RenderView's unmodified Source eye anchor.
// This is a view-anchor proxy, not proof of accepted collision-hull movement.
// Pose/render and command hooks communicate only through these locked snapshots.
class Motor {
public:
    using Clock = std::chrono::steady_clock;

    void Reset(bool recenter = false, bool newCommandStream = false)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        ResetLocked();
        if (newCommandStream)
            m_LastCommand = 0;
        if (recenter)
            m_HasVisualOffset = false;
    }

    Vector ViewOffset(const Vector &hmdOffset)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_HasVisualOffset ? SafeView(hmdOffset) : hmdOffset;
    }

    Vector OnRender(const Vector &sourceAnchor, const Vector &hmdOffset,
                    std::uint64_t poseSequence, std::uintptr_t playerKey,
                    float scale, Clock::time_point now, bool airborne = false,
                    const Ground &ground = {})
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!Finite(sourceAnchor) || !Finite(hmdOffset) || !poseSequence || !playerKey ||
            !std::isfinite(scale) || scale <= 0.0f) {
            ResetLocked();
            return SafeView(hmdOffset);
        }
        if (!m_HasVisualOffset) {
            m_VisualOffset = ClampVisual({hmdOffset.x, hmdOffset.y, 0.0f});
            m_HasVisualOffset = true;
        }
        const bool changedPlayer = playerKey != m_PlayerKey;
        if (changedPlayer)
            m_LastCommand = 0;
        const bool changedStream = poseSequence < m_PoseSequence;
        const bool changedScale = scale != m_Scale;
        if (!m_HasPoseTime || poseSequence != m_PoseSequence) {
            m_PoseTime = now;
            m_HasPoseTime = true;
        }
        const bool anchorJump = m_HasRender && HorizontalLength(sourceAnchor - m_SourceAnchor) > 35.0f;
        const bool poseJump = m_HasRender && HorizontalLength(hmdOffset - m_HmdOffset) > 0.35f * scale;

        // Off the ground the body goes where the game takes it: a funnel, a
        // fling, a fall. That travel is not an error to walk back, so the
        // anchor rides along and only the head's own movement stays pending.
        if (airborne && m_HasRender) {
            m_OriginAnchor.x += sourceAnchor.x - m_SourceAnchor.x;
            m_OriginAnchor.y += sourceAnchor.y - m_SourceAnchor.y;
        }
        m_Airborne = airborne;

        // A moving floor (Mel's tram, a lift platform) pushes the body along, and the walk target
        // rides with it: without this, a head moving during the ride made the tram's travel an
        // error to walk back (headset tests 2026-11-23 and 2026-11-30, pushed backwards in the
        // tram). A turning floor carries the target around its origin. Recorded in Mel's tram on
        // 2026-11-30: the client draws the body and the floor in step (within 0.001 units a
        // frame in 99.9% of them, speeding up and slowing down included), so the floor's motion
        // is the body's.
        Vector carriedAnchor = m_SourceAnchor; // where the floor alone takes the body
        m_Riding = false;
        const FloorPose *from = nullptr, *to = nullptr;
        if (!airborne && m_HasRender) {
            if (ground.part.key && ground.part.key == m_Ground.part.key) {
                from = &m_Ground.part;
                to = &ground.part;
            } else if (ground.root.key && ground.root.key == m_Ground.root.key) {
                from = &m_Ground.root;
                to = &ground.root;
            }
        }
        if (to && Finite(to->origin) && std::isfinite(to->yaw)) {
            const Vector carried = Carry(m_SourceAnchor, *from, *to);
            const float distance = HorizontalLength(carried - m_SourceAnchor);
            const float turn = std::fabs(std::remainder(to->yaw - from->yaw, 360.0f));
            // A floor that jumps was teleported; the anchor jump below starts afresh. A floor at
            // rest changes nothing, so rounding never builds up.
            if (std::isfinite(distance) && distance <= kMaximumCarryUnits &&
                turn <= kMaximumCarryDegrees && (distance > 0.0f || turn > 0.0f)) {
                m_OriginAnchor = Carry(m_OriginAnchor, *from, *to);
                carriedAnchor = carried;
                m_Riding = true;
                ++m_Summary.ridingFrames;
                m_Summary.carriedUnits += distance;
            }
        }
        m_Ground = ground;

        // Motion the floor does not explain, with a still head and no walk request: the game
        // moved the body, so start afresh from there. If the floor's own travel counted here, a
        // ride would start afresh on every frame and real steps would never be walked.
        const bool externalMotion = m_HasRender && !m_LastRequested &&
            HorizontalLength(sourceAnchor - carriedAnchor) > kDeadzoneUnits &&
            HorizontalLength(hmdOffset - m_HmdOffset) <= kDeadzoneUnits;

        m_SourceAnchor = sourceAnchor;
        m_HmdOffset = hmdOffset;
        m_PlayerKey = playerKey;
        m_PoseSequence = poseSequence;
        m_Scale = scale;
        m_RenderTime = now;
        if (now < m_PoseTime || now - m_PoseTime > std::chrono::milliseconds(250)) {
            ResetLocked();
            return SafeView(hmdOffset);
        }
        if (!m_HasRender || changedPlayer || changedStream || changedScale || anchorJump || poseJump ||
            externalMotion || m_ManualMovement) {
            ReanchorLocked();
            m_LastRequested = false;
        }
        m_HasRender = true;
        m_Error = m_OriginAnchor + (m_HmdOffset - m_HmdAnchor) - m_SourceAnchor;
        m_Error.z = 0.0f;
        const float errorLength = HorizontalLength(m_Error);
        if (!std::isfinite(errorLength)) {
            ResetLocked();
            return SafeView(hmdOffset);
        }
        m_Summary.maximumErrorUnits = (std::max)(m_Summary.maximumErrorUnits, errorLength);
        if (m_Riding)
            m_Summary.ridingMaximumErrorUnits = (std::max)(m_Summary.ridingMaximumErrorUnits, errorLength);
        const float fraction = errorLength > kMaximumLeanUnits ? kMaximumLeanUnits / errorLength : 1.0f;
        m_VisualOffset = ClampVisual(m_BaseVisualOffset + m_Error * fraction);
        return SafeView(hmdOffset);
    }

    std::optional<TrackingSpace::MoveAxes> OnCommand(int commandNumber,
        const Vector &viewForward, bool manualMovement, Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        // An older prediction callback is not evidence of a new level stream.
        // Only the player/level lifecycle may clear this guard.
        if (commandNumber <= 0 || commandNumber <= m_LastCommand)
            return std::nullopt;
        m_LastCommand = commandNumber;
        if (!m_HasRender)
            return std::nullopt;
        if (now < m_RenderTime || now - m_RenderTime > std::chrono::milliseconds(250) ||
            now < m_PoseTime || now - m_PoseTime > std::chrono::milliseconds(250)) {
            ResetLocked();
            return std::nullopt;
        }
        if (manualMovement || m_ManualMovement) {
            // A manual-input release also establishes a fresh physical target.
            ReanchorLocked();
            m_ManualMovement = manualMovement;
            m_LastRequested = false;
            if (manualMovement)
                ++m_Summary.manualCommands;
            return std::nullopt;
        }
        const auto heading = TrackingSpace::HorizontalDirection({true, viewForward});
        const float errorLength = HorizontalLength(m_Error);
        if (m_Airborne) {
            // Walking resumes on the ground. Inside a funnel the game reads a
            // movement command as the player struggling against the beam.
            if (std::isfinite(errorLength) && errorLength > kDeadzoneUnits)
                ++m_Summary.airborneCommands;
            m_LastRequested = false;
            return std::nullopt;
        }
        if (!heading || !std::isfinite(errorLength) || errorLength <= kDeadzoneUnits) {
            m_LastRequested = false;
            return std::nullopt;
        }
        const float speed = (std::min)(175.0f, errorLength * 16.0f);
        const Vector velocity = m_Error * (speed / errorLength);
        const Vector right{heading->y, -heading->x, 0.0f};
        m_LastRequested = true;
        ++m_Summary.requestedCommands;
        if (m_Riding)
            ++m_Summary.ridingCommands;
        return TrackingSpace::MoveAxes{
            velocity.x * heading->x + velocity.y * heading->y,
            velocity.x * right.x + velocity.y * right.y};
    }

    MotorSummary TakeSummary()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto summary = m_Summary;
        m_Summary = {};
        return summary;
    }

private:
    static constexpr float kDeadzoneUnits = 0.5f;
    static constexpr float kMaximumLeanUnits = 8.0f;
    static constexpr float kMaximumCarryUnits = 35.0f;
    static constexpr float kMaximumCarryDegrees = 20.0f;

    static bool Finite(const Vector &value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    static float HorizontalLength(const Vector &value)
    {
        return std::hypot(value.x, value.y);
    }

    // A point fixed to the floor, moved from the floor's last pose to its new one (horizontal).
    static Vector Carry(const Vector &point, const FloorPose &from, const FloorPose &to)
    {
        if (to.yaw == from.yaw)
            return {point.x + (to.origin.x - from.origin.x),
                    point.y + (to.origin.y - from.origin.y), point.z};
        const float turn = std::remainder(to.yaw - from.yaw, 360.0f) * 3.14159265f / 180.0f;
        const float c = std::cos(turn), s = std::sin(turn);
        const float x = point.x - from.origin.x, y = point.y - from.origin.y;
        return {to.origin.x + c * x - s * y, to.origin.y + s * x + c * y, point.z};
    }

    static Vector ClampVisual(const Vector &offset)
    {
        const float length = HorizontalLength(offset);
        return length > kMaximumLeanUnits ? offset * (kMaximumLeanUnits / length) : offset;
    }

    Vector SafeView(const Vector &hmdOffset) const
    {
        return {m_HasVisualOffset ? m_VisualOffset.x : 0.0f,
                m_HasVisualOffset ? m_VisualOffset.y : 0.0f,
                std::isfinite(hmdOffset.z) ? hmdOffset.z : 0.0f};
    }

    void ReanchorLocked()
    {
        m_OriginAnchor = m_SourceAnchor;
        m_HmdAnchor = m_HmdOffset;
        m_BaseVisualOffset = m_VisualOffset;
        m_Error = {0.0f, 0.0f, 0.0f};
    }

    void ResetLocked()
    {
        m_HasRender = false;
        m_ManualMovement = false;
        m_LastRequested = false;
        m_Riding = false;
        m_Ground = {};
        m_Error = {0.0f, 0.0f, 0.0f};
        // Preserve compensated XY across portals/tracking loss. Explicit recenter
        // clears it; forgetting it would re-add all previously accepted HMD motion.
    }

    std::mutex m_Mutex;
    bool m_HasRender = false;
    bool m_HasVisualOffset = false;
    bool m_HasPoseTime = false;
    bool m_ManualMovement = false;
    bool m_LastRequested = false;
    bool m_Airborne = false;
    bool m_Riding = false;
    Ground m_Ground;
    int m_LastCommand = 0;
    std::uint64_t m_PoseSequence = 0;
    std::uintptr_t m_PlayerKey = 0;
    Clock::time_point m_RenderTime{};
    Clock::time_point m_PoseTime{};
    float m_Scale = 0.0f;
    Vector m_SourceAnchor{0, 0, 0};
    Vector m_HmdOffset{0, 0, 0};
    Vector m_OriginAnchor{0, 0, 0};
    Vector m_HmdAnchor{0, 0, 0};
    Vector m_VisualOffset{0, 0, 0};
    Vector m_BaseVisualOffset{0, 0, 0};
    Vector m_Error{0, 0, 0};
    MotorSummary m_Summary;
};

} // namespace RoomscaleMotion
