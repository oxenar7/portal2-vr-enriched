#pragma once

#include <chrono>
#include <cstdint>
#include <cstring>

// What +use would act on while the gun aims it (ControllerAimedUse). The server's use
// search reports it once a tick; the aim line and the gun hand show it before the press.
namespace UseTarget {

struct Color {
    int r, g, b;
};

// Blue to Aperture orange: a hue swap that a one-pixel line still shows. A light green
// beside the blue was too close in brightness to notice in the headset.
inline Color LineColor(bool hasTarget)
{
    return hasTarget ? Color{255, 140, 0} : Color{64, 200, 255};
}

// On a target the line also widens: extra strands fan out from the gun by this angle
// (radians), about 0.15 degrees, a few pixels wide anywhere along the beam.
inline constexpr float kStrandSpread = 0.0025f;

// A pick off the gun's line stands when it lies near the line, but not when it hides behind the
// surface the line stops on: Mel's tram floats on a usable, passable func_tanktrain box under its
// floor, which counted as aimed at whenever the hand pointed down (headset test 2026-11-23).
// Distances from the gun to the line's hit and to the pick's nearest point; a few units of
// slack keep a button flush with the wall the line grazes.
inline constexpr float kBehindSurfaceSlack = 6.0f;

inline bool HiddenBehindHit(float hitDistance, float pickDistance)
{
    return pickDistance > hitDistance + kBehindSurfaceSlack;
}

// Portal Reloaded's pedestal buttons are two entities: a solid prop_dynamic pedestal
// (switch002.mdl) that nothing can use, and on its cap an 8x8x5-unit func_button that takes the
// press. The button sits sunk in the pedestal's 46-unit box, its top half a unit above it. A head
// at 64 units looks down on it; a gun held below the cap does not, so the game's search, which
// needs a clear line to what it picks, refused it from any natural hold (headset tests
// 2026-12-02 and, after only steering that search, 2026-12-03). When the gun's line stops on a
// small body like that, the func_button resting on its top is the use target itself, so the
// whole pedestal answers, as a prop_button does. Valve's buttons are usable props and never take
// this path.
inline constexpr float kButtonBodyMaxSide = 96.0f;  // larger than any pedestal, smaller than a room
inline constexpr float kButtonBodyReach = 96.0f;    // how far along the gun's line the pedestal may be
inline constexpr float kButtonProbeAbove = 24.0f;   // the probe starts this far above the body
inline constexpr float kButtonProbeBelow = 12.0f;   // and ends this far inside its top
// The game takes anything usable within 100 units of the eye (its cone search's radius); the
// button on the pedestal is taken within the same distance of the gun.
inline constexpr float kButtonUseReach = 100.0f;

// Distance from the gun to the nearest point of the button on the pedestal.
inline bool ButtonWithinReach(float distance)
{
    return distance >= 0.0f && distance <= kButtonUseReach;
}

// PlayerUse asks PollForUseEntity every tick and presses whatever it returns, button held or not.
// The search inside runs only in the sv_use_trace_duration window a press opens, and a pick it
// makes closes that window. Handing over the pedestal button in every tick pressed it as soon as
// the gun pointed at it (headset test 2026-12-03). So the button stands in only in a tick where
// the game searched, and since the game does not close its window after a pick it did not make,
// the rest of that window then gives nothing, as if the game had closed it.
struct SearchRun {
    bool searching = false;  // the game searched in the previous tick
    bool answered = false;   // this window already gave a pick
};

enum class PedestalPick {
    Keep,  // leave the game's answer
    Take,  // the pedestal button is the pick
    Drop,  // nothing: the window already gave its pick
};

// pressed: use went down in this tick (it opens a new window). gameSearched: the game's own
// search ran in this tick. gamePicked: it found something. buttonAimed: the gun points at a
// pedestal with its button in reach.
inline PedestalPick PedestalPickFor(SearchRun &run, bool pressed, bool gameSearched, bool gamePicked, bool buttonAimed)
{
    if (!gameSearched) {
        run = SearchRun{};
        return PedestalPick::Keep;
    }
    if (pressed || !run.searching)
        run = SearchRun{true, false};
    if (run.answered)
        return PedestalPick::Drop;
    if (buttonAimed) {
        run.answered = true;
        return PedestalPick::Take;
    }
    if (gamePicked)
        run.answered = true;
    return PedestalPick::Keep;
}

// Bounds of what the gun's line stopped on (world axes) and how far along the line it was.
inline bool ButtonBodyCandidate(const float mins[3], const float maxs[3], float hitDistance)
{
    for (int axis = 0; axis < 3; ++axis) {
        const float side = maxs[axis] - mins[axis];
        if (!(side >= 0.0f) || side > kButtonBodyMaxSide)
            return false;
    }
    return hitDistance >= 0.0f && hitDistance <= kButtonBodyReach;
}

// A vertical probe through the middle of the body's top, which passes through the body itself.
inline void ButtonProbe(const float mins[3], const float maxs[3], float start[3], float end[3])
{
    start[0] = end[0] = (mins[0] + maxs[0]) * 0.5f;
    start[1] = end[1] = (mins[1] + maxs[1]) * 0.5f;
    start[2] = maxs[2] + kButtonProbeAbove;
    end[2] = maxs[2] - kButtonProbeBelow;
}

// Only a func_button resting on the body becomes the target: a cube left on a pedestal or a
// floor button stays where the line points.
inline bool ButtonOnBody(const char *className)
{
    return className && std::strcmp(className, "func_button") == 0;
}

// The server entity's ObjectCaps (CBaseEntity vtable slot 39) and its use bits in this engine
// branch: 1 impulse, 2 continuous, 4 on/off, 8 directional. Directional alone is a train's
// driving control, and a child inherits its parent's use bits: Mel's tram body, floor and doors
// ride a func_tanktrain, so the use search took them while a press does nothing (headset test
// 2026-11-23, the line stayed orange in the whole tram). Checked by RTTI in the server.dll of
// Portal 2, Alive & Kicking, Mel, Time Machine and Reloaded.
inline constexpr int kObjectCapsSlot = 39;
inline constexpr int kPressUseCaps = 0x7;

inline bool PressUsable(int objectCaps)
{
    return (objectCaps & kPressUseCaps) != 0;
}

// The server entity's m_nRenderMode (FIELD_CHARACTER) and m_fEffects (FIELD_INTEGER), read
// from server.dll's datamap at run time: +0xB9 and +0xA8 in all five supported games.
inline constexpr int kFieldCharacter = 8;
inline constexpr int kRenderNone = 10;  // kRenderNone: never drawn
inline constexpr int kEffectNoDraw = 0x20; // EF_NODRAW

// A model nobody can see is not something to press: Mel's tram carries an invisible, usable
// npc_personality_core ("@cave", Cave Johnson's voice) above the player's head, and the gun hand
// ticked on it all ride long (headset test 2026-11-23). Brush entities (model "*N") stay: Mel's
// 100 invisible func_buttons sit on the world's own drawn surfaces and are meant to be pressed.
// So do button classes: a map can hide a prop_button behind a model of its own.
inline bool UnseenModel(int renderMode, int effects, bool brushModel, const char *className)
{
    return !brushModel && (renderMode == kRenderNone || (effects & kEffectNoDraw) != 0) &&
        !(className && std::strstr(className, "button"));
}

class Hover {
public:
    using Clock = std::chrono::steady_clock;

    // Returns true when the gun has just settled on a usable entity: a new one, or the
    // same one after a real absence. Grazing its edge back and forth stays silent.
    bool Observe(std::uintptr_t entity, Clock::time_point now)
    {
        const bool returned = m_Entity == 0 && m_HasLeft && now - m_LeftAt >= kReturnGap;
        const bool tick = entity != 0 && entity != m_Entity &&
            (entity != m_Ticked || returned) && (!m_HasTick || now - m_TickAt >= kTickGap);
        if (entity == 0 && m_Entity != 0) {
            m_LeftAt = now;
            m_HasLeft = true;
        }
        m_Entity = entity;
        m_SeenAt = now;
        m_HasSeen = true;
        if (tick) {
            m_Ticked = entity;
            m_TickAt = now;
            m_HasTick = true;
        }
        return tick;
    }

    // False once the reports stop (pause, menu, option off), so the line never stays lit.
    bool Active(Clock::time_point now) const
    {
        return m_Entity != 0 && m_HasSeen && now >= m_SeenAt && now - m_SeenAt <= kStale;
    }

private:
    static constexpr auto kTickGap = std::chrono::milliseconds(100);
    static constexpr auto kReturnGap = std::chrono::milliseconds(400);
    static constexpr auto kStale = std::chrono::milliseconds(250);

    std::uintptr_t m_Entity = 0;
    std::uintptr_t m_Ticked = 0;
    bool m_HasSeen = false, m_HasLeft = false, m_HasTick = false;
    Clock::time_point m_SeenAt{}, m_LeftAt{}, m_TickAt{};
};

} // namespace UseTarget
