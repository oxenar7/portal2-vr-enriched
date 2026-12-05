#pragma once

// Portal gun viewmodels whose grip the mod knows. Their idle animations hold the gun at
// different places relative to the model origin, so each needs its own shift of the grip
// offset. They are told apart by the checksum the model compiler stores in studiohdr_t, which
// the game reads from whichever models/weapons/v_portalgun.mdl it mounted (a texture/model
// pack in a later VPK replaces the game's own).

#include <cstdint>

namespace GunModels {

struct Model {
    std::int32_t checksum; // studiohdr_t::checksum
    const char *name;      // for the log
    // Added to the grip offset, in the units and axes of ViewmodelPosCustomOffset (x forward,
    // y right, z up; the model moves against them), relative to Portal 2's own model.
    float shift[3];
    // Added to ViewmodelAngCustomOffset (x pitch, positive raises the nose; y yaw, positive turns
    // left; z roll), so the model turns about the grip.
    float turn[3];
    // A material that only the model's arms use, hidden while the viewmodels draw (none: null).
    const char *armsMaterial;
};

// Portal 2's own model (portal2/pak01_dir.vpk). In frame 0 of idle its barrel (the axis measured on
// the mesh, carried into the pose) points 5.4 degrees off the model's x axis, 3.8 left and 3.9 up,
// and the gun is rolled 3.9 degrees; the 2026-12-05 headset test showed it as a beam leaving the
// barrel at an angle. The turn puts the barrel on the aim line, upright; the shift puts the muzzle
// back where it was, 1 unit above the controller's aim line.
inline constexpr float kPortal2GunTurn[3] = {-4.10f, -3.56f, 3.62f};
inline constexpr float kPortal2GunShift[3] = {0.16f, 1.20f, -1.13f};
inline constexpr Model kPortal2{-1707162297, "Portal 2", {kPortal2GunShift[0], kPortal2GunShift[1],
    kPortal2GunShift[2]}, {kPortal2GunTurn[0], kPortal2GunTurn[1], kPortal2GunTurn[2]}, nullptr};
// Portal: Alive & Kicking's (AAK/pak01_dir.vpk): Portal 2's skeleton, but every sequence puts the
// root bone, and so the hand and muzzle, 6 units further forward and 1 further left (frame 0 of
// each sequence decoded from both models); the barrel points the same way, so Portal 2's turn.
inline constexpr Model kAliveAndKicking{435277794, "Portal: Alive & Kicking", {6.0f + kPortal2GunShift[0],
    -1.0f + kPortal2GunShift[1], kPortal2GunShift[2]}, {kPortal2GunTurn[0], kPortal2GunTurn[1], kPortal2GunTurn[2]},
    nullptr};
// Portal Stories: Mel's (portal_stories/pak01_dir.vpk): its own 1970s gun on a new rig with both
// of Mel's arms. In frame 0 of idle its muzzle attachment points 21 degrees off the model's x axis
// (18 left, 11 up; Portal 2's is 7 off), which the 2026-11-23 headset test showed as a beam
// leaving the gun at an angle. The turn puts the muzzle's axis on the aim line, upright, and the
// shift puts the muzzle 1 unit above the controller's aim line, as on Portal 2's gun
// (mel-re/gun_barrel_offset.py). The arms (chell_torso_diffuse, used by no other mesh of the
// model) swung around the controller, so they are hidden.
inline constexpr Model kPortalStoriesMel{1942580893, "Portal Stories: Mel", {3.51f, 2.49f, 0.89f},
    {-10.38f, -18.50f, -4.16f}, "models/player/chell/chell_torso_diffuse"};
// "Portal VR Gun Model" from GameBanana, part of the Portal 2 VR HD Collection (pak25 there): its
// idle holds the gun axis-aligned at the model origin, so with Portal 2's grip it shows about
// 26 cm too high. The shift was matched to the controller in the headset on 2026-11-10.
inline constexpr Model kVrGunModel{-1964506577, "Portal VR Gun Model", {-7.3f, -8.2f, 11.35f},
    {0.0f, 0.0f, 0.0f}, nullptr};

// The full guns the launcher builds from the game's own models (tools/full_gun.py): the stock gun
// with its open underside closed, so the same skeleton, animations and grip. Their checksum is
// the stock one XOR 0x4C4C5546 ("FULL").
inline constexpr Model kPortal2Full{-697135103, "Portal 2 (full gun built by the launcher)",
    {kPortal2.shift[0], kPortal2.shift[1], kPortal2.shift[2]}, {kPortal2.turn[0], kPortal2.turn[1], kPortal2.turn[2]},
    nullptr};
inline constexpr Model kAliveAndKickingFull{1438489252, "Portal: Alive & Kicking (full gun built by the launcher)",
    {kAliveAndKicking.shift[0], kAliveAndKicking.shift[1], kAliveAndKicking.shift[2]},
    {kAliveAndKicking.turn[0], kAliveAndKicking.turn[1], kAliveAndKicking.turn[2]}, nullptr};

inline constexpr const Model *kKnown[] = {&kPortal2, &kAliveAndKicking, &kPortalStoriesMel, &kVrGunModel,
    &kPortal2Full, &kAliveAndKickingFull};

inline const Model *Find(std::int32_t checksum)
{
    for (const Model *model : kKnown)
        if (model->checksum == checksum) return model;
    return nullptr;
}

// The model whose grip applies: the loaded one when it was read and is known, otherwise the
// game's own.
inline const Model &Choose(bool read, std::int32_t checksum, const Model &gameDefault)
{
    const Model *known = read ? Find(checksum) : nullptr;
    return known ? *known : gameDefault;
}

} // namespace GunModels
