#pragma once

// Thinking with Time Machine's time machine is a tablet the player holds: @player_hand_model, a
// prop_dynamic_override of models/time_plancshet.mdl parented to the invisible first-person body
// @player_body, which a flat screen shows down-left of the view. Its screen picture is a
// func_monitor (@player_plansh_monitor2) attached to the model's "plansh" attachment, with the
// labels, digits and record lights parented to that. The model also holds Chell's whole left
// arm, from the shoulder to the hand gripping the tablet's left edge.
//
// In VR the mod puts the tablet in the off hand on the client, every frame before the eyes draw:
// it sets the tablet's local origin and angles so that its screen sits on the controller, and the
// pieces parented to it follow by themselves. All the model's sequences (show, hide, move,
// sit_idle and the rest) only turn its root bone, the arm's, which carries the tablet bones
// rigidly, so the client draws it with the idle sequence and the tablet stays still in the hand.
// The arm's materials are hidden; no other model uses them. The server's entities are left as
// they are, so the game's own logic sees what it always saw.

#include "sdk/vector.h"
#include <cmath>
#include <cstdint>

namespace TimeTablet {

struct Model {
    const char *path;                // model precache name
    std::int32_t checksum;           // studiohdr checksum the numbers below were read from
    int idleSequence;
    const char *armMaterials[2];     // skins 0 and 1
    // The screen with the idle sequence, in model space: its centre, the way its top points (the
    // camera bump), its right as seen from the front, and its outward normal.
    float screenCentre[3], screenTop[3], screenRight[3], screenNormal[3];
};

// Thinking with Time Machine's own model (time_plancshet.mdl, 7816 bytes). Read from its idle
// animation and the four corners of its glass.
inline constexpr Model kTimeMachine{"models/time_plancshet.mdl", 1435356787, 0,
    {"models/chell_hand", "models/chell_hand2"},
    {13.512f, 5.680f, 53.386f}, {0.508f, 0.213f, 0.835f}, {0.681f, -0.693f, -0.237f},
    {-0.528f, -0.689f, 0.497f}};

// Where the screen centre sits on the hand, in Source units along the controller's axes
// (forward at ControllerPitchDegrees' default -30). The screen faces out of the controller's top,
// the thumb side; its top points forward and it reaches across the palm, as if held by its outer
// edge between thumb and fingers. Raising the fist in front of the chest turns it to the eyes.
inline constexpr float kHoldForward = 2.0f;
inline constexpr float kHoldAcross = 3.5f;
inline constexpr float kHoldUp = 1.5f;
inline constexpr float kHoldPitchDegrees = -30.0f;

// A rigid frame in Source axes: x forward, y left, z up.
struct Frame {
    Vector origin{0.0f, 0.0f, 0.0f};
    Vector forward{1.0f, 0.0f, 0.0f};
    Vector left{0.0f, 1.0f, 0.0f};
    Vector up{0.0f, 0.0f, 1.0f};
};

inline Vector Rotate(const Frame &frame, const Vector &direction)
{
    return frame.forward * direction.x + frame.left * direction.y + frame.up * direction.z;
}

inline Vector ToWorld(const Frame &frame, const Vector &point)
{
    return frame.origin + Rotate(frame, point);
}

inline Frame Compose(const Frame &outer, const Frame &inner)
{
    return {ToWorld(outer, inner.origin), Rotate(outer, inner.forward), Rotate(outer, inner.left),
            Rotate(outer, inner.up)};
}

inline Frame Inverse(const Frame &frame)
{
    Frame inverse;
    inverse.forward = {frame.forward.x, frame.left.x, frame.up.x};
    inverse.left = {frame.forward.y, frame.left.y, frame.up.y};
    inverse.up = {frame.forward.z, frame.left.z, frame.up.z};
    inverse.origin = Rotate(inverse, frame.origin) * -1.0f;
    return inverse;
}

inline Frame FromAngles(const QAngle &angles, const Vector &origin)
{
    Frame frame;
    Vector right;
    QAngle::AngleVectors(angles, &frame.forward, &right, &frame.up);
    frame.left = right * -1.0f;
    frame.origin = origin;
    return frame;
}

inline QAngle Angles(const Frame &frame)
{
    QAngle angles;
    QAngle::VectorAngles(frame.forward, frame.up, angles);
    return angles;
}

inline Vector Unit(const Vector &v)
{
    const float length = std::sqrt(DotProduct(v, v));
    return length > 0.0f ? v * (1.0f / length) : v;
}

// The tablet entity's world frame for a hand at `hand` with the controller's forward, right and up
// (unit vectors, forward at kHoldPitchDegrees). A right hand (left-handed mode) holds it mirrored:
// it reaches to the left, still across the palm.
inline Frame HeldFrame(const Model &model, const Vector &hand, const Vector &forward, const Vector &right,
                       const Vector &up, bool rightHand)
{
    // The model's screen axes, made exactly perpendicular: top and normal as read, right from them.
    const Vector normal = Unit({model.screenNormal[0], model.screenNormal[1], model.screenNormal[2]});
    Vector top{model.screenTop[0], model.screenTop[1], model.screenTop[2]};
    top = Unit(top - normal * DotProduct(top, normal));
    const Vector screenRight = CrossProduct(top, normal);
    // Model axes to world: the screen's top goes to forward, its right to right, its normal to up.
    const auto toWorld = [&](const Vector &axis) {
        return forward * DotProduct(top, axis) + right * DotProduct(screenRight, axis) +
            up * DotProduct(normal, axis);
    };
    Frame frame;
    frame.forward = toWorld({1.0f, 0.0f, 0.0f});
    frame.left = toWorld({0.0f, 1.0f, 0.0f});
    frame.up = toWorld({0.0f, 0.0f, 1.0f});
    const Vector centre = hand + forward * kHoldForward + right * (rightHand ? -kHoldAcross : kHoldAcross) +
        up * kHoldUp;
    frame.origin = centre - Rotate(frame, {model.screenCentre[0], model.screenCentre[1], model.screenCentre[2]});
    return frame;
}

// The controls card (vr.cpp shows it while the player looks at the tablet) lies on the screen's
// plane past the top of the tablet's body, facing the same way. The body reaches kBodyTop units
// above the screen centre (it is 8.66 long along the screen's top).
inline constexpr float kBodyTop = 4.23f;
inline constexpr float kCardGap = 0.6f;
inline constexpr float kCardLift = 0.3f; // in front of the screen's plane

struct CardPlacement {
    Vector centre, x, y, z; // x right on the card, y its up, z out of its face
};

// The card in the space of the hand's own axes (forward, right, up as the controller reports them,
// before any pitch), in Source units: the tablet's hold tilts them by kHoldPitchDegrees.
inline CardPlacement ControlsCard(const Model &model, const Vector &forward, const Vector &right, const Vector &up,
                                  bool rightHand, float cardHeight)
{
    const Vector tiltedForward = VectorRotate(forward, right, kHoldPitchDegrees);
    const Vector tiltedUp = VectorRotate(up, right, kHoldPitchDegrees);
    const Frame held = HeldFrame(model, {0.0f, 0.0f, 0.0f}, tiltedForward, right, tiltedUp, rightHand);
    const Vector screen = ToWorld(held, {model.screenCentre[0], model.screenCentre[1], model.screenCentre[2]});
    CardPlacement card;
    card.y = tiltedForward;
    card.z = tiltedUp;
    card.x = CrossProduct(card.y, card.z);
    card.centre = screen + card.y * (kBodyTop + kCardGap + cardHeight * 0.5f) + card.z * kCardLift;
    return card;
}

// The local frame that puts an entity at `wanted`, given its local and absolute frames now: its
// parent's frame is absolute * local^-1, so the new local is local * absolute^-1 * wanted.
inline Frame LocalFor(const Frame &local, const Frame &absolute, const Frame &wanted)
{
    return Compose(Compose(local, Inverse(absolute)), wanted);
}

} // namespace TimeTablet
