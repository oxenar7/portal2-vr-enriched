#pragma once

// Thinking with Time Machine teaches its tablet with videos of keyboard keys (R records, F plays the
// recording, Q stops). In VR those keys mean nothing, so a small card beside the tablet shows each
// action with the icon of the controller input it is on (read from the SteamVR bindings, as the
// instructor hints do) and the keys the videos name. In VR one button starts and stops each
// (game_profile.h), so two rows cover all three keys. Painted on the CPU like the in-world menu.

#include "instructor_hints.h"
#include "vr_menu_paint.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace TimeControlsCard {

inline constexpr int kWidth = 512;
inline constexpr int kHeight = 240;
inline constexpr int kRows = 2;
inline constexpr float kWidthMeters = 0.15f;

struct Row {
    std::optional<InstructorHints::Glyph> glyph; // nullopt: an input the icons do not cover
    const wchar_t *action;
    const wchar_t *keys[2]; // the keyboard keys in the game's videos
};

inline void Paint(VrMenuPaint::Canvas &canvas, VrMenuPaint::Text &text, const Row (&rows)[kRows])
{
    using VrMenuPaint::Rect;
    using VrMenuPaint::Rgba;
    const VrMenuPaint::Theme theme;
    canvas.Clear();
    const Rect body{4, 4, kWidth - 8, kHeight - 8};
    canvas.Put(body, theme.panel);
    canvas.GradientH({body.x, body.y, body.w, 58}, Rgba{theme.accent.r, theme.accent.g, theme.accent.b, 90},
                     Rgba{theme.accent.r, theme.accent.g, theme.accent.b, 0});
    canvas.Outline(body, 2, theme.frame);
    text.Draw(canvas, 24, 14, L"TIME MACHINE", 30, true, 2, theme.bright);
    constexpr int kCap = 48, kCapGap = 8;
    const int keyLeft = kWidth - 24 - 2 * kCap - kCapGap;
    const std::wstring keyboard = L"KEYS";
    text.Draw(canvas, keyLeft + (2 * kCap + kCapGap - text.Measure(keyboard, 18, true, 1)) / 2, 24, keyboard, 18,
              true, 1, theme.textDim);
    canvas.Fill({body.x, 62, body.w, 1}, theme.rule);

    constexpr int kIcon = 64, kRowTop = 72, kRowHeight = 78;
    for (int i = 0; i < kRows; ++i) {
        const int y = kRowTop + i * kRowHeight;
        const Row &row = rows[i];
        if (row.glyph) {
            const std::vector<std::uint8_t> icon = InstructorHints::RenderGlyph(*row.glyph, kIcon);
            for (int py = 0; py < kIcon; ++py)
                for (int px = 0; px < kIcon; ++px) {
                    const std::uint8_t *p = &icon[(static_cast<std::size_t>(py) * kIcon + px) * 4u];
                    if (p[3]) canvas.Blend(24 + px, y + py, Rgba{p[0], p[1], p[2], 255}, p[3]);
                }
        } else {
            canvas.Outline({24 + 8, y + 8, kIcon - 16, kIcon - 16}, 2, theme.textDim);
            text.Draw(canvas, 24 + 24, y + 14, L"?", 32, true, 0, theme.textDim);
        }
        text.Draw(canvas, 24 + kIcon + 20, y + 12, row.action, 36, true, 1, theme.text);
        for (int k = 0; k < 2; ++k) {
            if (!row.keys[k]) continue;
            const Rect cap{keyLeft + k * (kCap + kCapGap), y + 8, kCap, 48};
            canvas.Outline(cap, 2, theme.textDim);
            const std::wstring key = row.keys[k];
            text.Draw(canvas, cap.x + (cap.w - text.Measure(key, 30, true, 0)) / 2, cap.y + 7, key, 30, true, 0,
                      theme.textDim);
        }
    }
}

// The canvas (straight-alpha 0xAARRGGBB) as the RGBA bytes IVROverlay::SetOverlayRaw takes.
inline std::vector<std::uint8_t> RgbaBytes(const VrMenuPaint::Canvas &canvas)
{
    const std::size_t count = static_cast<std::size_t>(canvas.Width()) * canvas.Height();
    std::vector<std::uint8_t> bytes(count * 4u);
    const std::uint32_t *pixels = canvas.Data();
    for (std::size_t i = 0; i < count; ++i) {
        bytes[i * 4 + 0] = static_cast<std::uint8_t>(pixels[i] >> 16);
        bytes[i * 4 + 1] = static_cast<std::uint8_t>(pixels[i] >> 8);
        bytes[i * 4 + 2] = static_cast<std::uint8_t>(pixels[i]);
        bytes[i * 4 + 3] = static_cast<std::uint8_t>(pixels[i] >> 24);
    }
    return bytes;
}

} // namespace TimeControlsCard
