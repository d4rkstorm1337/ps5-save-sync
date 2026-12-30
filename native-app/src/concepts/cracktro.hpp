// PS5 Save Sync — About cracktro: starfield, sine scroller, 11 demoscene tableaux.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/lang.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace hui::concepts::cracktro
{
using gfx::Color;
using gfx::Rect;

const Color kCrackAccent = Color::rgb(0x5aa9ff);
const Color kCrackInk = Color::rgb(0xe8ecf3);
constexpr float kPi = 3.14159265358979323846f;
constexpr float kSceneTime = 10.0f;
constexpr int kSceneCount = 11;

inline Color hsv(float hue, float saturation, float value, float alpha = 1.0f)
{
    hue -= std::floor(hue);
    const float h = hue * 6.0f;
    const int sector = static_cast<int>(h) % 6;
    const float f = h - std::floor(h);
    const float p = value * (1.0f - saturation);
    const float q = value * (1.0f - f * saturation);
    const float t = value * (1.0f - (1.0f - f) * saturation);
    switch (sector)
    {
    case 0:
        return {value, t, p, alpha};
    case 1:
        return {q, value, p, alpha};
    case 2:
        return {p, value, t, alpha};
    case 3:
        return {p, q, value, alpha};
    case 4:
        return {t, p, value, alpha};
    default:
        return {value, p, q, alpha};
    }
}

inline float hash01(std::uint32_t n)
{
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27d4eb2du;
    n ^= n >> 15;
    return static_cast<float>(n & 0xffffffu) / 16777216.0f;
}

inline float smooth01(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline Color mixc(Color a, Color b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

inline const char *scene_name(int index)
{
    static const char *const kNames[kSceneCount] = {
        "STARFIELD · COPPER BARS / RASTER BARS · FEEDBACK / TRAILS",
        "PLASMA · MOIRE · GLITCH / DITHERING / HALFTONE",
        "ROTOZOOMER · CHECKERBOARD · BUMP MAPPING (2D FAKE)",
        "TUNNEL · TWISTER / TWISTED BAR · RADIAL BLUR / ZOOM BLUR",
        "FIRE · WATER / RIPPLES · METABALLS",
        "VOXEL LANDSCAPE · FLOOR / PLANE CASTING (MODE 7) · SHADOW VOLUMES / SHADOW MAPPING",
        "WIREFRAME · FLAT SHADING · PHONG SHADING · GLENZ VECTORS",
        "SPHERE MAPPING / ENVIRONMENT MAPPING · CUBE MAPPING / REFLECTIONS",
        "BOBS (BLITTER OBJECTS) · SHADEOBS · DOT SPHERE / DOT MORPHING · PARTICLE SYSTEMS",
        "FRACTALES (MANDELBROT · JULIA · MANDELBULB) · DEPTH OF FIELD (DoF) · MOTION BLUR",
        "BLOOM / GLOW · GOD RAYS · FEEDBACK / TRAILS · GLITCH / DITHERING",
    };
    return kNames[std::clamp(index, 0, kSceneCount - 1)];
}

// ---- shared demoscene pieces ---------------------------------------------
inline void draw_stars(gfx::DrawList &list, float time, float speed, int count, float alpha)
{
    constexpr float cx = 960.0f;
    constexpr float cy = 500.0f;
    for (int i = 0; i < count; ++i)
    {
        const std::uint32_t seed = static_cast<std::uint32_t>(i) * 7u;
        const float sx = hash01(seed + 1u) * 2.0f - 1.0f;
        const float sy = hash01(seed + 2u) * 2.0f - 1.0f;
        const float z0 = 0.12f + hash01(seed + 3u) * 1.15f;
        float z = std::fmod(z0 - time * speed, 1.25f);
        if (z < 0.05f)
            z += 1.25f;
        const float scale = 520.0f / (z + 0.15f);
        const float x = cx + sx * scale;
        const float y = cy + sy * scale;
        if (x < -20.0f || x > 1940.0f || y < -20.0f || y > 1100.0f)
            continue;
        const float pz = z + speed * 0.085f;
        const float pscale = 520.0f / (pz + 0.15f);
        const float depth = std::clamp((1.25f - z) / 1.25f, 0.0f, 1.0f);
        const float hue = 0.55f + 0.18f * hash01(seed + 4u);
        const Color tint = hsv(hue, 0.35f, 1.0f, alpha * (0.25f + 0.75f * depth));
        const float thickness = 1.0f + depth * 3.4f;
        list.line(cx + sx * pscale, cy + sy * pscale, x, y, thickness, tint);
        if (depth > 0.55f)
            list.circle(x, y, thickness * 0.9f, Color::rgb(0xffffff, alpha * depth * 0.8f));
    }
}

inline void draw_logo(gfx::DrawList &list, const ui::Fonts &fonts, float time, bool trails)
{
    constexpr std::string_view kTitle = "PS5 SAVE SYNC";
    constexpr float kSize = 46.0f;
    const float width = fonts.pixel.measure(kTitle, kSize);
    const float start = 960.0f - width * 0.5f;
    const auto draw_copy = [&](float dx, float dy, Color tint, float alpha)
    {
        float x = start + dx;
        for (std::size_t i = 0; i < kTitle.size(); ++i)
        {
            const std::string_view one(kTitle.data() + i, 1);
            const float w = fonts.pixel.measure(one, kSize);
            const float y = 112.0f + dy + std::sin(time * 2.8f + static_cast<float>(i) * 0.52f) * 9.0f;
            ui::text(list, fonts.pixel, one, x, y, kSize, tint.with_alpha(alpha));
            x += w;
        }
    };
    if (trails)
    {
        for (int t = 7; t >= 1; --t)
        {
            const float f = static_cast<float>(t) / 7.0f;
            draw_copy(std::sin(time * 1.7f + f * 3.0f) * 26.0f * f,
                      static_cast<float>(t) * 5.0f, hsv(0.55f + f * 0.35f, 0.8f, 1.0f),
                      (1.0f - f) * 0.22f);
        }
    }
    draw_copy(3.0f, 4.0f, Color::rgb(0x090616), 0.9f);
    draw_copy(-2.0f, 0.0f, Color::rgb(0xff2c8c), 0.55f);
    draw_copy(2.0f, 0.0f, Color::rgb(0x28e7ff), 0.55f);
    float x = start;
    for (std::size_t i = 0; i < kTitle.size(); ++i)
    {
        const std::string_view one(kTitle.data() + i, 1);
        const float w = fonts.pixel.measure(one, kSize);
        const float y = 112.0f + std::sin(time * 2.8f + static_cast<float>(i) * 0.52f) * 9.0f;
        const Color tint = hsv(0.52f + static_cast<float>(i) * 0.025f + time * 0.06f, 0.55f, 1.0f);
        ui::text(list, fonts.pixel, one, x, y, kSize, tint);
        x += w;
    }
    ui::text(list, fonts.semibold,
             ui::upper(lang::t("à propos · cracktro", "about · cracktro")), 960.0f, 158.0f,
             16.0f, Color::rgb(0x9ec5ff, 0.78f), gfx::Align::center, 4.0f);
}

// ---- 0: stars, copper / raster bars, logo feedback ------------------------
inline void scene_copper(gfx::DrawList &list, float time)
{
    for (int i = 12; i >= 0; --i)
    {
        const float y = std::fmod(static_cast<float>(i) * 92.0f + time * 130.0f, 1180.0f) - 50.0f;
        const float hue = 0.58f + 0.16f * static_cast<float>(i % 4) / 3.0f;
        list.gradient_rect_h({0.0f, y, 1920.0f, 52.0f}, 0.0f, hsv(hue, 0.65f, 0.42f, 0.24f),
                             hsv(hue + 0.08f, 0.7f, 0.5f, 0.08f));
    }
    for (int i = 0; i < 26; ++i)
    {
        const float fi = static_cast<float>(i);
        const float y = 455.0f + fi * 12.0f + std::sin(time * 1.25f + fi * 0.34f) * 88.0f;
        const float shift = std::sin(time * 0.8f + fi * 0.21f);
        const float hue = 0.85f + 0.06f * std::sin(time * 0.6f + fi * 0.3f);
        const Color hot = hsv(hue, 0.55f, 1.0f, 0.95f);
        const Color mid = mixc(hsv(0.06f, 0.92f, 0.95f), hsv(0.94f, 0.8f, 0.85f), shift * 0.5f + 0.5f);
        const Color dark = hsv(0.03f, 0.95f, 0.22f, 0.9f);
        list.glow({0.0f, y - 6.0f, 1920.0f, 22.0f}, 5.0f, 14.0f, hot.with_alpha(0.12f));
        list.gradient_rect_h({0.0f, y, 1920.0f, 6.0f}, 0.0f, dark, mid);
        list.gradient_rect_h({0.0f, y + 5.0f, 1920.0f, 3.0f}, 0.0f, mid, dark);
        list.rounded_rect({0.0f, y + 2.5f, 1920.0f, 2.0f}, 1.0f, Color::rgb(0xffffff, 0.42f));
    }
}

// ---- 1: plasma, moire, glitch / dithering / halftone ---------------------
inline void scene_plasma(gfx::DrawList &list, float time)
{
    constexpr int kCols = 64;
    constexpr int kRows = 36;
    const float cw = 1920.0f / kCols;
    const float ch = 1080.0f / kRows;
    for (int row = 0; row < kRows; ++row)
    {
        const float y = (static_cast<float>(row) + 0.5f) * ch;
        for (int col = 0; col < kCols; ++col)
        {
            const float x = (static_cast<float>(col) + 0.5f) * cw;
            const float dx = x - 960.0f;
            const float dy = y - 520.0f;
            const float v = std::sin(x * 0.011f + time * 1.6f) +
                            std::sin(y * 0.013f - time * 1.1f) +
                            std::sin((x + y) * 0.008f + time * 0.7f) +
                            std::sin(std::sqrt(dx * dx + dy * dy) * 0.015f - time * 2.2f);
            const float n = v * 0.25f;
            const float q = std::floor((n + 1.0f) * 4.0f) / 4.0f; // 8-level dither
            const float dither = ((col ^ row) & 1) ? 0.045f : -0.045f;
            const float value = std::clamp(0.30f + 0.40f * q + dither, 0.05f, 0.95f);
            list.rounded_rect({static_cast<float>(col) * cw, static_cast<float>(row) * ch,
                               cw + 0.6f, ch + 0.6f},
                              0.0f, hsv(0.54f + 0.27f * n, 0.82f, value));
        }
    }
    // Moire rings, shifting centre and spacing.
    for (int i = 0; i < 14; ++i)
    {
        const float r = 80.0f + static_cast<float>(i) * (52.0f + 8.0f * std::sin(time * 0.9f));
        list.ring(960.0f + std::sin(time * 0.77f) * 160.0f,
                  520.0f + std::cos(time * 0.63f) * 90.0f, r, 2.2f,
                  hsv(0.12f + static_cast<float>(i) * 0.02f, 0.25f, 1.0f, 0.24f));
    }
    // Halftone dots in a diagonal band.
    for (int i = 0; i < 160; ++i)
    {
        const float fx = static_cast<float>(i % 20) / 20.0f;
        const float fy = static_cast<float>(i / 20) / 8.0f;
        const float x = 120.0f + fx * 1680.0f;
        const float y = 300.0f + fy * 480.0f + std::sin(fx * 9.0f + time) * 30.0f;
        const float radius = 2.0f + 7.0f * (0.5f + 0.5f * std::sin(time * 3.0f + fx * 24.0f));
        list.circle(x, y, radius, Color::rgb(0x050711, 0.38f));
    }
    // Horizontal glitch slices.
    for (int i = 0; i < 14; ++i)
    {
        const float y = std::fmod(hash01(static_cast<std::uint32_t>(i) + 90u) * 1080.0f +
                                      time * 40.0f,
                                  1080.0f);
        const float h = 3.0f + hash01(static_cast<std::uint32_t>(i) + 12u) * 16.0f;
        const float x = (hash01(static_cast<std::uint32_t>(i) + 33u) - 0.5f) * 260.0f *
                        (0.4f + 0.6f * std::sin(time * 2.0f + i));
        list.rounded_rect({x, y, 1920.0f, h}, 0.0f,
                          hsv(0.92f, 0.85f, 1.0f, 0.20f * (0.4f + 0.6f * hash01(i + 44u))));
        list.rounded_rect({x - 18.0f, y + h * 0.25f, 1920.0f, h * 0.45f}, 0.0f,
                          Color::rgb(0x33f4ff, 0.13f));
    }
}

// ---- 2: rotozoomer, checkerboard, fake bump mapping ----------------------
inline void scene_rotozoom(gfx::DrawList &list, float time)
{
    constexpr int kCols = 64;
    constexpr int kRows = 36;
    const float cw = 1920.0f / kCols;
    const float ch = 1080.0f / kRows;
    const float ang = time * 0.42f;
    const float ca = std::cos(ang);
    const float sa = std::sin(ang);
    const float zoom = 0.0115f * (1.0f + 0.45f * std::sin(time * 1.3f));
    for (int row = 0; row < kRows; ++row)
    {
        const float dy = (static_cast<float>(row) + 0.5f) * ch - 540.0f;
        for (int col = 0; col < kCols; ++col)
        {
            const float dx = (static_cast<float>(col) + 0.5f) * cw - 960.0f;
            const float u = (dx * ca - dy * sa) * zoom + time * 0.4f;
            const float v = (dx * sa + dy * ca) * zoom;
            const int check = ((static_cast<int>(std::floor(u)) + static_cast<int>(std::floor(v))) & 1);
            // Fake 2D bump: perturbed sine height field lighting the checker.
            const float bh = std::sin(u * 5.0f + time * 1.7f) * std::cos(v * 5.0f - time);
            const float nx = std::cos(u * 5.0f + time * 1.7f) * 0.5f;
            const float ny = -std::sin(v * 5.0f - time) * 0.5f;
            const float light = std::clamp(0.48f + 0.38f * (-nx * 0.6f - ny * 0.8f) + 0.18f * bh,
                                           0.08f, 1.0f);
            const float hue = check ? 0.53f : 0.86f;
            list.rounded_rect({static_cast<float>(col) * cw, static_cast<float>(row) * ch,
                               cw + 0.6f, ch + 0.6f},
                              0.0f, hsv(hue + 0.05f * bh, 0.72f, light * (0.7f + 0.3f * check)));
        }
    }
}

// ---- 3: tunnel, twister / twisted bar, zoom blur --------------------------
inline void scene_tunnel(gfx::DrawList &list, float time)
{
    const float cx = 960.0f + std::sin(time * 0.7f) * 120.0f;
    const float cy = 520.0f + std::cos(time * 0.53f) * 70.0f;
    // radial zoom blur streaks
    for (int i = 0; i < 64; ++i)
    {
        const float a = static_cast<float>(i) / 64.0f * 2.0f * kPi + time * 0.35f;
        const float r0 = 210.0f + 80.0f * std::sin(time + i * 0.7f);
        const float r1 = r0 + 220.0f + 90.0f * std::cos(time * 1.3f + i);
        list.line(cx + std::cos(a) * r0, cy + std::sin(a) * r0 * 0.72f,
                  cx + std::cos(a) * r1, cy + std::sin(a) * r1 * 0.72f, 3.0f,
                  hsv(0.55f + static_cast<float>(i % 7) * 0.04f, 0.7f, 1.0f, 0.16f));
    }
    // tunnel rings moving toward the viewer
    for (int i = 0; i < 26; ++i)
    {
        const float z = 0.35f + std::fmod(static_cast<float>(i) + time * 2.6f, 26.0f) * 0.45f;
        const float radius = 100.0f + 1450.0f / z;
        if (radius < 40.0f || radius > 1500.0f)
            continue;
        const float alpha = std::clamp(1.25f - radius / 1500.0f, 0.08f, 0.95f);
        const float hue = 0.55f + static_cast<float>(i) * 0.035f + time * 0.1f;
        list.ring(cx, cy, radius, 4.0f + 10.0f * alpha, hsv(hue, 0.78f, 1.0f, alpha * 0.75f));
        list.circle(cx + std::cos(time + i) * radius, cy + std::sin(time + i) * radius * 0.6f,
                    5.0f + 5.0f * alpha, Color::rgb(0xffffff, alpha * 0.8f));
    }
    // twisted bars: two opposing ribbons with bright rims
    for (int side = 0; side < 2; ++side)
    {
        const float sign = side == 0 ? -1.0f : 1.0f;
        for (int i = 0; i < 54; ++i)
        {
            const float a = static_cast<float>(i) / 54.0f * 4.0f * kPi + time * 2.2f;
            const float a2 = static_cast<float>(i + 1) / 54.0f * 4.0f * kPi + time * 2.2f;
            const float y = 170.0f + static_cast<float>(i) * 13.0f + std::sin(a + side) * 14.0f;
            const float y2 = y + 13.0f;
            const float x = 960.0f + sign * (90.0f + 190.0f * std::sin(a) +
                                              std::cos(a * 3.0f + time) * 55.0f);
            const float x2 = 960.0f + sign * (90.0f + 190.0f * std::sin(a2) +
                                               std::cos(a2 * 3.0f + time) * 55.0f);
            const float depth = 0.5f + 0.5f * std::cos(a);
            const Color tint = hsv(0.5f + 0.12f * std::sin(a * 0.5f + time) + side * 0.35f, 0.82f,
                                   0.55f + 0.45f * depth, 0.92f);
            list.line(x, y, x2, y2, 26.0f + 16.0f * depth, Color::rgb(0x070912, 0.85f));
            list.line(x, y, x2, y2, 17.0f + 12.0f * depth, tint);
            list.line(x - 4.0f, y, x2 - 4.0f, y2, 3.5f, Color::rgb(0xffffff, 0.32f));
        }
    }
}

inline Color fire_color(float v)
{
    v = std::clamp(v, 0.0f, 1.0f);
    if (v < 0.28f)
        return mixc(Color::rgb(0x08060a), Color::rgb(0xb3121a), v / 0.28f);
    if (v < 0.62f)
        return mixc(Color::rgb(0xb3121a), Color::rgb(0xff8b1e), (v - 0.28f) / 0.34f);
    if (v < 0.86f)
        return mixc(Color::rgb(0xff8b1e), Color::rgb(0xfff07a), (v - 0.62f) / 0.24f);
    return mixc(Color::rgb(0xfff07a), Color::rgb(0xffffff), (v - 0.86f) / 0.14f);
}

inline void scene_fire_water(gfx::DrawList &list, float time)
{
    constexpr int kCols = 64;
    constexpr int kRows = 36;
    const float cw = 1920.0f / kCols;
    const float ch = 1080.0f / kRows;
    for (int row = 0; row < kRows; ++row)
    {
        for (int col = 0; col < kCols; ++col)
        {
            const float x = (static_cast<float>(col) + 0.5f) * cw;
            const float y = (static_cast<float>(row) + 0.5f) * ch;
            Color color;
            if (row < kRows / 2)
            {
                // water ripples: interference of drops and rolling waves
                float w = 0.0f;
                for (int d = 0; d < 3; ++d)
                {
                    const float dx = x - (360.0f + d * 580.0f + std::sin(time * 0.6f + d) * 160.0f);
                    const float dy = y - (170.0f + d * 55.0f + std::cos(time * 0.7f + d) * 40.0f);
                    const float r = std::sqrt(dx * dx + dy * dy);
                    w += std::sin(r * 0.055f - time * 3.4f + d * 1.7f) / (1.0f + r * 0.001f);
                }
                w += 0.5f * std::sin(x * 0.012f + time * 1.4f) * std::cos(y * 0.02f - time);
                const float v = std::clamp(0.45f + 0.32f * w, 0.06f, 1.0f);
                color = hsv(0.55f + 0.05f * w, 0.72f, v);
                if (v > 0.72f)
                    color = mixc(color, Color::rgb(0xe8fbff), (v - 0.72f) * 2.4f);
            }
            else
            {
                const float u = (static_cast<float>(col) + 0.5f) / kCols;
                const float fy = static_cast<float>(row - kRows / 2) / static_cast<float>(kRows / 2);
                const float turbulence =
                    std::sin(x * 0.032f + time * 4.2f + std::sin(fy * 7.0f + time * 2.0f) * 2.0f) * 0.5f +
                    0.5f;
                float v = (0.2f + 0.85f * fy) * (0.55f + 0.55f * turbulence);
                v += 0.12f * std::sin(x * 0.09f - time * 6.0f) * fy;
                v *= 0.75f + 0.25f * std::sin(u * 13.0f + time * 2.2f);
                color = fire_color(v);
            }
            list.rounded_rect({static_cast<float>(col) * cw, static_cast<float>(row) * ch,
                               cw + 0.6f, ch + 0.6f},
                              0.0f, color);
        }
    }
    // metaballs floating over the split horizon
    for (int i = 0; i < 5; ++i)
    {
        const float fi = static_cast<float>(i);
        const float x = 960.0f + std::sin(time * (0.6f + i * 0.11f) + fi * 1.7f) * (380.0f + i * 70.0f);
        const float y = 520.0f + std::cos(time * (0.5f + i * 0.09f) + fi * 2.3f) * (210.0f - i * 18.0f);
        const float r = 54.0f + 22.0f * std::sin(time * 1.6f + fi * 1.1f);
        const Color tint = hsv(0.78f + 0.06f * fi + time * 0.05f, 0.8f, 1.0f, 0.9f);
        list.glow({x - r * 1.7f, y - r * 1.7f, r * 3.4f, r * 3.4f}, r * 1.7f, 28.0f,
                  tint.with_alpha(0.22f));
        list.circle(x, y, r, tint.with_alpha(0.72f));
        list.circle(x - r * 0.28f, y - r * 0.32f, r * 0.42f, Color::rgb(0xffffff, 0.4f));
        list.circle(x - r * 0.42f, y - r * 0.48f, r * 0.13f, Color::rgb(0xffffff, 0.9f));
    }
}

// ---- 5: voxel landscape, mode 7 floor, shadows ----------------------------
inline void scene_voxel_mode7(gfx::DrawList &list, float time)
{
    constexpr float kHorizon = 438.0f;
    list.gradient_rect({0.0f, 0.0f, 1920.0f, kHorizon}, 0.0f, Color::rgb(0x090a24),
                       Color::rgb(0x5a1c68));
    list.glow({1250.0f, 210.0f, 320.0f, 320.0f}, 160.0f, 40.0f, Color::rgb(0xff7a3d, 0.42f));
    list.circle(1410.0f, 370.0f, 74.0f, Color::rgb(0xffb35c, 0.95f));
    // Mode 7 floor: perspective checker plane.
    constexpr int kCols = 64;
    constexpr int kRows = 26;
    const float cw = 1920.0f / kCols;
    for (int row = 0; row < kRows; ++row)
    {
        const float v = (static_cast<float>(row) + 0.5f) / kRows;
        const float y = kHorizon + std::pow(v, 2.15f) * (1080.0f - kHorizon);
        const float cell_h = std::max(4.0f, (2.0f * v + 0.08f) * 22.0f);
        const float z = 2.2f / (v + 0.035f);
        for (int col = 0; col < kCols; ++col)
        {
            const float u = (static_cast<float>(col) + 0.5f) / kCols * 2.0f - 1.0f;
            const float wx = u * z * 1.55f + std::sin(time * 0.45f) * 1.2f;
            const float wz = z + time * 2.2f;
            const int chk = ((static_cast<int>(std::floor(wx * 0.7f)) +
                              static_cast<int>(std::floor(wz * 0.7f))) & 1);
            const float fog = std::clamp(v * 1.15f, 0.0f, 1.0f);
            const Color near = chk ? Color::rgb(0x1d7f95) : Color::rgb(0x16204d);
            const Color far = Color::rgb(0x2a0e4f);
            list.rounded_rect({static_cast<float>(col) * cw, y, cw + 0.6f, cell_h + 1.2f},
                              0.0f, mixc(far, near, 0.25f + 0.75f * fog));
        }
    }
    // Voxel hills made of stacked blocks + projected shadows.
    for (int i = 0; i < 16; ++i)
    {
        const float fx = static_cast<float>(i) / 16.0f;
        const float bx = 120.0f + fx * 1680.0f;
        const float h = 40.0f + 125.0f * (0.5f + 0.5f * std::sin(fx * 11.0f + time * 0.5f)) +
                        55.0f * (0.5f + 0.5f * std::sin(fx * 23.0f - time * 0.3f));
        const int levels = 3 + static_cast<int>(h / 44.0f);
        // long shadow sweeping across the floor
        list.rotated_rect({bx + 36.0f, kHorizon + 10.0f, 140.0f + h * 1.2f, 15.0f}, 8.0f, 0.19f,
                          Color::rgb(0x05020c, 0.42f));
        for (int lv = 0; lv < levels; ++lv)
        {
            const float block_y = kHorizon - static_cast<float>(lv + 1) * 19.0f;
            const float shrink = 1.0f - 0.07f * lv;
            const float bw = (118.0f - static_cast<float>(lv) * 4.0f) * shrink;
            const float hue = 0.78f + 0.08f * std::sin(fx * 4.0f + time);
            const Color top = hsv(hue, 0.5f, 0.5f + 0.06f * lv);
            const Color side = hsv(hue + 0.08f, 0.7f, 0.24f + 0.04f * lv);
            list.rounded_rect({bx - bw * 0.5f, block_y, bw, 19.0f}, 0.0f, side);
            list.rounded_rect({bx - bw * 0.5f, block_y, bw, 5.0f}, 0.0f, top);
            if (h <= static_cast<float>(lv) * 44.0f)
                break;
        }
    }
}

// ---- 6: wireframe, flat, phong, glenz --------------------------------------
struct Vec3
{
    float x, y, z;
};

inline Vec3 rot3(Vec3 p, float rx, float ry, float rz)
{
    const float cx = std::cos(rx), sx = std::sin(rx);
    const float cy = std::cos(ry), sy = std::sin(ry);
    const float cz = std::cos(rz), sz = std::sin(rz);
    Vec3 a{p.x, p.y * cx - p.z * sx, p.y * sx + p.z * cx};
    Vec3 b{a.x * cy + a.z * sy, a.y, -a.x * sy + a.z * cy};
    return {b.x * cz - b.y * sz, b.x * sz + b.y * cz, b.z};
}

inline bool proj3(Vec3 p, float cx, float cy, float &sx, float &sy)
{
    const float d = p.z + 5.0f;
    if (d < 0.5f)
        return false;
    const float s = 820.0f / d;
    sx = cx + p.x * s;
    sy = cy - p.y * s;
    return true;
}

inline void shade_ball(gfx::DrawList &list, float cx, float cy, float radius, float time, bool phong)
{
    (void)time;
    if (phong)
    {
        list.glow({cx - radius * 1.15f, cy - radius * 1.15f, radius * 2.3f, radius * 2.3f}, radius,
                  50.0f, Color::rgb(0x4aa8ff, 0.22f));
        list.circle(cx, cy, radius, Color::rgb(0x12213d));
        for (int i = 10; i >= 1; --i)
        {
            const float f = static_cast<float>(i) / 10.0f;
            const float lx = cx - radius * 0.34f * f;
            const float ly = cy - radius * 0.38f * f;
            const float lr = radius * (0.94f * f);
            const float light = std::clamp(1.0f - f * 0.86f, 0.0f, 1.0f);
            const Color c = mixc(Color::rgb(0x09142c), Color::rgb(0x7ed7ff), light);
            list.circle(lx, ly, lr, c.with_alpha(0.85f));
        }
        list.glow({cx - radius * 0.55f, cy - radius * 0.6f, radius * 0.5f, radius * 0.5f},
                  radius * 0.25f, 20.0f, Color::rgb(0xffffff, 0.45f));
        list.circle(cx - radius * 0.36f, cy - radius * 0.4f, radius * 0.17f,
                    Color::rgb(0xffffff, 0.95f));
        list.arc(cx, cy, radius, 3.0f, -0.2f, 2.9f, Color::rgb(0xffffff, 0.32f));
        return;
    }
    list.circle(cx, cy, radius, Color::rgb(0x0c1730));
    const float bands = 5.0f;
    for (int i = 5; i >= 1; --i)
    {
        const float f = static_cast<float>(i) / bands;
        const float light = std::clamp(1.0f - f * 0.75f, 0.0f, 1.0f);
        const Color c = mixc(Color::rgb(0x102650), Color::rgb(0xffb36b), light);
        list.circle(cx - radius * 0.26f * f, cy - radius * 0.28f * f, radius * (0.92f * f),
                    Color::rgb(0x000000, 0.0f));
        list.circle(cx - radius * 0.26f * f, cy - radius * 0.28f * f, radius * (0.92f * f), c);
    }
    list.ring(cx, cy, radius, 3.0f, Color::rgb(0xffffff, 0.3f));
}

inline void scene_vectors(gfx::DrawList &list, float time)
{
    // wireframe rotating cube
    static const Vec3 verts[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                                  {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    static const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                     {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    Vec3 tv[8];
    for (int i = 0; i < 8; ++i)
        tv[i] = rot3(verts[i], time * 0.7f, time * 0.95f, time * 0.4f);
    for (int e = 0; e < 12; ++e)
    {
        float x1, y1, x2, y2;
        if (!proj3(tv[edges[e][0]], 300.0f, 540.0f, x1, y1) ||
            !proj3(tv[edges[e][1]], 300.0f, 540.0f, x2, y2))
            continue;
        const float z = (tv[edges[e][0]].z + tv[edges[e][1]].z) * 0.5f;
        const Color tint = hsv(0.53f + z * 0.06f + time * 0.07f, 0.65f, 1.0f, 0.9f);
        list.glow({std::min(x1, x2) - 10, std::min(y1, y2) - 10, std::fabs(x2 - x1) + 20,
                   std::fabs(y2 - y1) + 20},
                  8.0f, 14.0f, tint.with_alpha(0.18f));
        list.line(x1, y1, x2, y2, 4.0f, tint);
        list.circle(x1, y1, 4.0f, Color::rgb(0xffffff, 0.75f));
    }
    shade_ball(list, 770.0f, 540.0f, 152.0f, time, false);
    shade_ball(list, 1130.0f, 540.0f, 152.0f, time, true);
    // Glenz vectors: translucent thick polygon edges with additive-like overlap.
    static const Vec3 gv[6] = {{0, 1.5f, 0},      {1.35f, 0.35f, 0.4f},  {0.9f, -1.1f, -0.6f},
                               {-0.9f, -1.1f, -0.6f}, {-1.35f, 0.35f, 0.4f}, {0, 0, 1.1f}};
    static const int ge[9][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 0},
                                 {0, 2}, {1, 3}, {2, 4}, {3, 0}};
    Vec3 tg[6];
    for (int i = 0; i < 6; ++i)
        tg[i] = rot3(gv[i], time * 0.4f, time * 0.8f, 0.0f);
    for (int e = 0; e < 9; ++e)
    {
        float x1, y1, x2, y2;
        if (!proj3(tg[ge[e][0]], 1530.0f, 540.0f, x1, y1) ||
            !proj3(tg[ge[e][1]], 1530.0f, 540.0f, x2, y2))
            continue;
        const Color tint = hsv(0.08f + static_cast<float>(e) * 0.08f + time * 0.08f, 0.78f, 1.0f,
                               0.42f);
        list.glow({std::min(x1, x2) - 18, std::min(y1, y2) - 18, std::fabs(x2 - x1) + 36,
                   std::fabs(y2 - y1) + 36},
                  14.0f, 22.0f, tint.with_alpha(0.18f));
        list.line(x1, y1, x2, y2, 22.0f, tint);
        list.line(x1, y1, x2, y2, 3.0f, Color::rgb(0xffffff, 0.5f));
    }
}

// ---- 7: sphere/environment mapping + cube mapping/reflections -------------
inline void fill_quad_lines(gfx::DrawList &list, float x0[2], float y0[2], float x1[2], float y1[2],
                            Color color)
{
    constexpr int kSteps = 20;
    for (int i = 0; i < kSteps; ++i)
    {
        const float t0 = static_cast<float>(i) / kSteps;
        const float t1 = static_cast<float>(i + 1) / kSteps;
        const float ax = x0[0] + (x1[0] - x0[0]) * t0;
        const float ay = y0[0] + (y1[0] - y0[0]) * t0;
        const float bx = x0[1] + (x1[1] - x0[1]) * t0;
        const float by = y0[1] + (y1[1] - y0[1]) * t0;
        const float mx = (ax + bx) * 0.5f, my = (ay + by) * 0.5f;
        const float dx = bx - ax, dy = by - ay;
        const float thick = std::sqrt(dx * dx + dy * dy) * (t1 - t0) + 1.0f;
        (void)mx;
        (void)my;
        list.line(ax, ay, bx, by, std::max(2.0f, std::fabs(dx) * (t1 - t0) * 1.35f + 1.0f), color);
        (void)thick;
        (void)dy;
    }
}

inline void scene_env_cube(gfx::DrawList &list, float time)
{
    // Sphere with lat/long environment bands mapped across it.
    const float cx = 560.0f, cy = 540.0f, r = 232.0f;
    list.glow({cx - r * 1.2f, cy - r * 1.2f, r * 2.4f, r * 2.4f}, r, 50.0f,
              Color::rgb(0x3f8cff, 0.22f));
    list.circle(cx, cy, r, Color::rgb(0x070b1c));
    for (int i = 0; i < 18; ++i)
    {
        const float a = static_cast<float>(i) / 18.0f * kPi + time * 0.4f;
        const float y = cy + std::sin(a) * r * 0.96f;
        const float half = std::cos(a) * r;
        if (half < 8.0f)
            continue;
        const Color tint = hsv(0.55f + 0.16f * std::sin(a * 2.0f + time) + time * 0.04f, 0.72f,
                               0.75f + 0.25f * std::sin(a + time));
        list.line(cx - half, y, cx + half, y, 7.0f, tint.with_alpha(0.74f));
        list.line(cx - half, y - 2.5f, cx + half, y - 2.5f, 2.0f, Color::rgb(0xffffff, 0.24f));
    }
    for (int i = 0; i < 12; ++i)
    {
        const float lon = static_cast<float>(i) / 12.0f * 2.0f * kPi + time * 0.6f;
        const float rx = std::fabs(std::cos(lon)) * r;
        list.line(cx + std::cos(lon) * r * 0.96f, cy, cx + std::cos(lon) * r * 0.96f, cy, 1.0f,
                  Color::rgb(0x000000, 0.0f));
        list.arc(cx, cy, r * 0.97f, 3.0f, 0.0f, kPi, hsv(0.55f + i * 0.03f, 0.6f, 1.0f, 0.16f));
        (void)rx;
    }
    list.ring(cx, cy, r, 4.0f, Color::rgb(0x8fdcff, 0.7f));
    list.glow({cx - r * 0.55f, cy - r * 0.62f, r * 0.4f, r * 0.4f}, r * 0.2f, 22.0f,
              Color::rgb(0xffffff, 0.5f));
    list.circle(cx - r * 0.34f, cy - r * 0.4f, r * 0.15f, Color::rgb(0xffffff, 0.86f));
    // Cube with environment-reflected faces, rotating in 3D.
    static const Vec3 cv[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                               {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    static const int faces[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4},
                                    {2, 3, 7, 6}, {1, 2, 6, 5}, {0, 3, 7, 4}};
    Vec3 tv[8];
    float px[8], py[8];
    float pz[8];
    for (int i = 0; i < 8; ++i)
    {
        tv[i] = rot3(cv[i], time * 0.55f, time * 0.8f, 0.15f);
        pz[i] = tv[i].z;
        proj3(tv[i], 1390.0f, 520.0f, px[i], py[i]);
    }
    struct FaceOrder
    {
        int idx;
        float depth;
    };
    FaceOrder order[6];
    for (int f = 0; f < 6; ++f)
    {
        order[f].idx = f;
        order[f].depth = (pz[faces[f][0]] + pz[faces[f][1]] + pz[faces[f][2]] + pz[faces[f][3]]) * 0.25f;
    }
    std::sort(order, order + 6, [](const FaceOrder &a, const FaceOrder &b) { return a.depth < b.depth; });
    for (int oi = 0; oi < 6; ++oi)
    {
        const int f = order[oi].idx;
        const int a = faces[f][0], b = faces[f][1], c = faces[f][2], d = faces[f][3];
        const float topx[2] = {px[a], px[b]};
        const float topy[2] = {py[a], py[b]};
        const float botx[2] = {px[d], px[c]};
        const float boty[2] = {py[d], py[c]};
        const Color tint = hsv(0.54f + 0.20f * std::sin(time * 1.1f + static_cast<float>(f) * 1.3f) +
                                   time * 0.05f,
                               0.65f, 0.62f + 0.22f * std::sin(static_cast<float>(oi) * 0.9f + time), 0.86f);
        for (int s = 0; s < 14; ++s)
        {
            const float t0 = static_cast<float>(s) / 14.0f;
            const float t1 = static_cast<float>(s + 1) / 14.0f;
            const float lx = topx[0] + (botx[0] - topx[0]) * t0;
            const float ly = topy[0] + (boty[0] - topy[0]) * t0;
            const float rx = topx[1] + (botx[1] - topx[1]) * t0;
            const float ry = topy[1] + (boty[1] - topy[1]) * t0;
            const Color stripe = mixc(tint, hsv((t0 + time * 0.2f) * 0.5f, 0.5f, 1.0f, 0.6f),
                                      0.35f * (0.5f + 0.5f * std::sin(t0 * 12.0f + time * 3.0f)));
            list.line(lx, ly, rx, ry,
                      std::sqrt((rx - lx) * (rx - lx) + (ry - ly) * (ry - ly)) / 14.0f + 2.0f,
                      stripe);
            (void)t1;
        }
        list.line(px[a], py[a], px[b], py[b], 3.0f, Color::rgb(0xffffff, 0.6f));
        list.line(px[b], py[b], px[c], py[c], 3.0f, Color::rgb(0xffffff, 0.6f));
        list.line(px[c], py[c], px[d], py[d], 3.0f, Color::rgb(0xffffff, 0.6f));
        list.line(px[d], py[d], px[a], py[a], 3.0f, Color::rgb(0xffffff, 0.6f));
    }
    // mirror reflection under the cube
    list.gradient_rect({1120.0f, 790.0f, 540.0f, 110.0f}, 20.0f, Color::rgb(0x4fb7ff, 0.2f),
                       Color::rgb(0x04050d, 0.0f));
}

// ---- 8: bobs, shadebobs, dot sphere/morphing, particles --------------------
inline void scene_bobs_dots(gfx::DrawList &list, float time)
{
    // shadebobs trails
    for (int bob = 0; bob < 6; ++bob)
    {
        const float phase = static_cast<float>(bob) * 0.897f;
        for (int trail = 18; trail >= 0; --trail)
        {
            const float t = time - static_cast<float>(trail) * 0.03f;
            const float x = 960.0f + std::sin(t * (0.8f + 0.07f * bob) + phase) * 620.0f +
                            std::sin(t * 1.7f + phase * 1.3f) * 110.0f;
            const float y = 500.0f + std::cos(t * (1.05f + 0.05f * bob) + phase * 1.7f) * 240.0f +
                            std::sin(t * 0.6f + phase) * 60.0f;
            const float fade = 1.0f - static_cast<float>(trail) / 19.0f;
            const float radius = 18.0f + 42.0f * fade + 10.0f * std::sin(t * 3.0f + phase);
            const float hue = 0.58f + 0.28f * std::sin(t * 0.45f + phase) + bob * 0.045f;
            list.circle(x, y, radius, hsv(hue, 0.88f, 1.0f, 0.05f + 0.52f * fade * fade));
            if (trail < 2)
                list.glow({x - radius, y - radius, radius * 2.0f, radius * 2.0f}, radius, 18.0f,
                          hsv(hue, 0.8f, 1.0f, 0.3f));
        }
    }
    // Blitter objects
    for (int i = 0; i < 18; ++i)
    {
        const float fi = static_cast<float>(i);
        const float cx = 960.0f + std::sin(time * 0.7f + fi * 0.9f) * (320.0f + (i % 4) * 120.0f);
        const float cy = 490.0f + std::cos(time * 0.9f + fi * 0.6f) * (150.0f + (i % 3) * 60.0f);
        const float radius = 22.0f + 12.0f * std::sin(time * 1.8f + fi);
        const float hue = fi / 18.0f + time * 0.1f;
        list.shadow({cx - radius * 1.3f, cy - radius * 1.3f, radius * 2.6f, radius * 2.6f},
                    radius * 1.3f, 20.0f, hsv(hue, 0.8f, 1.0f, 0.18f));
        list.circle(cx, cy, radius, hsv(hue + 0.02f, 0.9f, 0.32f));
        list.circle(cx - radius * 0.12f, cy - radius * 0.12f, radius * 0.82f,
                    hsv(hue, 0.75f, 0.98f));
        list.circle(cx - radius * 0.32f, cy - radius * 0.34f, radius * 0.3f,
                    Color::rgb(0xffffff, 0.6f));
    }
    // Dot sphere morphing to torus and back
    const float morph = 0.5f + 0.5f * std::sin(time * 0.85f);
    for (int i = 0; i < 240; ++i)
    {
        const float fi = static_cast<float>(i);
        const float u = std::acos(1.0f - 2.0f * (fi + 0.5f) / 240.0f);
        const float v = kPi * (1.0f + std::sqrt(5.0f)) * fi;
        const float sx = std::sin(u) * std::cos(v);
        const float sy = std::cos(u);
        const float sz = std::sin(u) * std::sin(v);
        const float tu = fi / 240.0f * 2.0f * kPi * 9.0f;
        const float tv = fi / 240.0f * 2.0f * kPi * 25.0f;
        const float tx = (1.0f + 0.42f * std::cos(tv)) * std::cos(tu);
        const float ty = 0.42f * std::sin(tv);
        const float tz = (1.0f + 0.42f * std::cos(tv)) * std::sin(tu);
        Vec3 p{sx * (1.0f - morph) + tx * morph, sy * (1.0f - morph) + ty * morph,
               sz * (1.0f - morph) + tz * morph};
        p = rot3(p, time * 0.35f, time * 0.55f, 0.0f);
        float px, py;
        const float s = 1180.0f / (p.z + 5.0f);
        px = 960.0f + p.x * s;
        py = 470.0f + p.y * s;
        const float depth = std::clamp((p.z + 1.5f) / 3.0f, 0.0f, 1.0f);
        list.circle(px, py, 3.0f + 5.0f * depth,
                    hsv(0.52f + 0.16f * morph + p.y * 0.06f + time * 0.05f, 0.7f, 1.0f,
                        0.35f + 0.6f * depth));
    }
    // Particle systems: drifting embers / sparkles
    for (int i = 0; i < 150; ++i)
    {
        const float seed = hash01(static_cast<std::uint32_t>(i) * 13u + 7u);
        const float speed = 60.0f + 110.0f * hash01(static_cast<std::uint32_t>(i) * 7u + 3u);
        const float x = std::fmod(hash01(static_cast<std::uint32_t>(i) * 5u + 1u) * 1920.0f +
                                      std::sin(time * 1.2f + i) * 40.0f,
                                  1920.0f);
        const float y = std::fmod(hash01(static_cast<std::uint32_t>(i) * 3u + 2u) * 1080.0f -
                                      time * speed,
                                  1080.0f);
        const float r = 1.5f + 4.0f * seed;
        const Color tint = hsv(0.08f + 0.15f * seed + time * 0.03f, 0.65f, 1.0f,
                               0.25f + 0.65f * seed);
        list.circle(x, y, r, tint);
        if (i % 7 == 0)
            list.line(x, y, x + std::sin(time + i) * 18.0f, y + 26.0f + r * 2.0f, 1.5f,
                      tint.with_alpha(0.25f));
    }
}

// ---- 9: fractals triptych, DoF, motion blur -------------------------------
inline Color fractal_color(float iter, float max_iter, float hue)
{
    if (iter >= max_iter)
        return Color::rgb(0x03040c);
    const float t = std::pow(iter / max_iter, 0.55f);
    return hsv(hue + 0.45f * t + 0.08f * std::sin(iter * 0.6f), 0.82f, 0.22f + 0.78f * t);
}

inline void scene_fractals(gfx::DrawList &list, float time)
{
    constexpr int kCols = 26;
    constexpr int kRows = 26;
    constexpr float kPanelY = 228.0f;
    constexpr float kPanelW = 548.0f;
    constexpr float kPanelH = 548.0f;
    const float panel_x[3] = {104.0f, 686.0f, 1268.0f};
    const float cw = kPanelW / kCols;
    const float ch = kPanelH / kRows;
    for (int p = 0; p < 3; ++p)
    {
        list.bordered_rect({panel_x[p] - 3.0f, kPanelY - 3.0f, kPanelW + 6.0f, kPanelH + 6.0f}, 12.0f,
                           Color::rgb(0x070a16, 0.9f), 2.0f, Color::rgb(0x78c8ff, 0.55f));
        for (int row = 0; row < kRows; ++row)
        {
            for (int col = 0; col < kCols; ++col)
            {
                const float u = (static_cast<float>(col) + 0.5f) / kCols;
                const float v = (static_cast<float>(row) + 0.5f) / kRows;
                const float x0 = (u - 0.5f) * 2.7f + (p == 0 ? -0.55f : 0.0f);
                const float y0 = (v - 0.5f) * 2.7f;
                float zr, zi, cr, ci;
                int max_it = 22;
                if (p == 0)
                {
                    zr = zi = 0.0f;
                    cr = x0 + 0.5f + 0.09f * std::sin(time * 0.2f);
                    ci = y0;
                }
                else if (p == 1)
                {
                    zr = x0 * 1.15f;
                    zi = y0 * 1.15f;
                    cr = -0.745f + 0.11f * std::cos(time * 0.23f);
                    ci = 0.186f + 0.12f * std::sin(time * 0.31f);
                }
                else
                {
                    zr = x0 * 1.1f;
                    zi = y0 * 1.1f;
                    cr = x0 * 0.82f + 0.14f * std::sin(time * 0.2f);
                    ci = y0 * 0.82f + 0.10f * std::cos(time * 0.27f);
                    max_it = 15;
                }
                int it = 0;
                for (; it < max_it; ++it)
                {
                    float zr2, zi2, nr;
                    if (p == 2)
                    {
                        // Power-8 Mandelbulb 2D slice flavor
                        const float r = std::sqrt(zr * zr + zi * zi);
                        const float a = std::atan2(zi, zr);
                        const float r8 = std::pow(r, 8.0f);
                        nr = r8 * std::cos(8.0f * a) + cr;
                        zi2 = r8 * std::sin(8.0f * a) + ci;
                    }
                    else
                    {
                        zr2 = zr * zr;
                        zi2 = zi * zi;
                        nr = zr2 - zi2 + cr;
                        zi2 = 2.0f * zr * zi + ci;
                    }
                    zr = nr;
                    zi = zi2;
                    if (zr * zr + zi * zi > 16.0f)
                        break;
                }
                const float hue = p == 0 ? 0.56f : (p == 1 ? 0.78f : 0.07f);
                list.rounded_rect({panel_x[p] + static_cast<float>(col) * cw,
                                   kPanelY + static_cast<float>(row) * ch, cw + 0.7f, ch + 0.7f},
                                  0.0f, fractal_color(static_cast<float>(it), static_cast<float>(max_it),
                                                      hue + 0.05f * std::sin(time * 0.3f)));
            }
        }
        list.glow({panel_x[p] - 10.0f, kPanelY - 10.0f, kPanelW + 20.0f, kPanelH + 20.0f}, 14.0f,
                  30.0f, Color::rgb(0x4aa8ff, 0.14f));
    }
    // Depth of field: large soft bokeh discs in the foreground.
    for (int i = 0; i < 16; ++i)
    {
        const float fx = hash01(static_cast<std::uint32_t>(i) * 11u + 2u);
        const float fy = hash01(static_cast<std::uint32_t>(i) * 17u + 5u);
        const float x = 80.0f + fx * 1760.0f + std::sin(time * 0.4f + i) * 20.0f;
        const float y = 200.0f + fy * 640.0f + std::cos(time * 0.35f + i) * 18.0f;
        const float r = 22.0f + 34.0f * hash01(static_cast<std::uint32_t>(i) * 23u + 1u);
        const Color tint = hsv(0.55f + 0.2f * fx, 0.55f, 1.0f, 0.08f + 0.09f * fy);
        list.circle(x, y, r, tint);
        list.ring(x, y, r, 2.0f, tint.with_alpha(0.18f));
    }
    // Motion blur: comet streak + repeated ghost bars.
    const float mx = std::fmod(time * 190.0f, 2200.0f) - 140.0f;
    list.glow({mx - 60.0f, 806.0f, 260.0f, 20.0f}, 10.0f, 22.0f, Color::rgb(0x8fe0ff, 0.2f));
    for (int i = 0; i < 12; ++i)
    {
        const float x = mx - static_cast<float>(i) * 16.0f;
        list.line(x, 816.0f, x + 42.0f, 816.0f, 8.0f - i * 0.4f,
                  Color::rgb(0xd8f4ff, (1.0f - static_cast<float>(i) / 12.0f) * 0.55f));
    }
}

// ---- 10: bloom, god rays, feedback, glitch --------------------------------
inline void scene_bloom_godrays(gfx::DrawList &list, float time)
{
    const float sx = 1330.0f + std::sin(time * 0.4f) * 40.0f;
    const float sy = 350.0f + std::cos(time * 0.33f) * 22.0f;
    for (int i = 0; i < 44; ++i)
    {
        const float a = static_cast<float>(i) / 44.0f * 2.0f * kPi + time * 0.18f;
        const float len = 780.0f + 380.0f * hash01(static_cast<std::uint32_t>(i) + 3u);
        const float thick = 14.0f + 36.0f * hash01(static_cast<std::uint32_t>(i) + 11u);
        const float cx = sx + std::cos(a) * len * 0.5f;
        const float cy = sy + std::sin(a) * len * 0.5f;
        const Color tint = hsv(0.08f + 0.10f * hash01(i + 19u) + time * 0.03f, 0.7f, 1.0f,
                               0.035f + 0.08f * hash01(i + 29u));
        list.rotated_rect({cx - len * 0.5f, cy - thick * 0.5f, len, thick}, 8.0f, a, tint);
    }
    for (int i = 0; i < 7; ++i)
    {
        const float r = 40.0f + static_cast<float>(i) * 34.0f + 10.0f * std::sin(time + i);
        list.glow({sx - r, sy - r, r * 2.0f, r * 2.0f}, r, 30.0f,
                  Color::rgb(0xffd27a, 0.08f + 0.05f * std::sin(time * 2.0f + i)));
    }
    list.circle(sx, sy, 58.0f, Color::rgb(0xfff0c0, 0.98f));
    list.circle(sx - 18.0f, sy - 20.0f, 18.0f, Color::rgb(0xffffff, 0.9f));
    // Blooming rotating diamond with feedback trails.
    const float cx = 620.0f, cy = 540.0f;
    for (int trail = 7; trail >= 0; --trail)
    {
        const float tf = time - static_cast<float>(trail) * 0.09f;
        const float scale = 1.0f + static_cast<float>(trail) * 0.08f;
        const float fade = 1.0f - static_cast<float>(trail) / 8.0f;
        const float ang = tf * 0.9f;
        const float r = 150.0f * scale;
        const Color tint = hsv(0.53f + trail * 0.04f + time * 0.08f, 0.7f, 1.0f, 0.18f + 0.7f * fade);
        float pts[4][2];
        for (int k = 0; k < 4; ++k)
        {
            const float a = ang + static_cast<float>(k) * kPi * 0.5f;
            pts[k][0] = cx + std::cos(a) * r;
            pts[k][1] = cy + std::sin(a) * r * 1.18f;
        }
        for (int k = 0; k < 4; ++k)
        {
            const int n = (k + 1) % 4;
            list.glow({std::min(pts[k][0], pts[n][0]) - 14.0f, std::min(pts[k][1], pts[n][1]) - 14.0f,
                       std::fabs(pts[n][0] - pts[k][0]) + 28.0f,
                       std::fabs(pts[n][1] - pts[k][1]) + 28.0f},
                      12.0f, 22.0f, tint.with_alpha(0.22f * fade));
            list.line(pts[k][0], pts[k][1], pts[n][0], pts[n][1], 9.0f + 8.0f * fade, tint);
            list.line(pts[k][0], pts[k][1], pts[n][0], pts[n][1], 2.5f,
                      Color::rgb(0xffffff, 0.4f * fade));
        }
    }
    // Glitch / dithering final overlay.
    for (int i = 0; i < 12; ++i)
    {
        const float y = std::fmod(hash01(i + 55u) * 1080.0f + time * 120.0f, 1080.0f);
        const float h = 2.0f + hash01(i + 71u) * 10.0f;
        const float shift = std::sin(time * 2.4f + i) * 120.0f;
        list.rounded_rect({shift, y, 1920.0f, h}, 0.0f, hsv(0.9f, 0.8f, 1.0f, 0.14f));
        list.rounded_rect({shift + 14.0f, y, 1920.0f, h * 0.4f}, 0.0f,
                          Color::rgb(0x35f2ff, 0.12f));
    }
    for (int i = 0; i < 90; ++i)
    {
        const float x = hash01(i * 7u + 1u) * 1920.0f;
        const float y = hash01(i * 7u + 2u) * 1080.0f;
        list.circle(x + std::fmod(time * 12.0f, 24.0f), y, 1.5f, Color::rgb(0xffffff, 0.16f));
    }
}

inline void draw_scene(gfx::DrawList &list, const ui::Fonts &fonts, int scene, float local,
                       float time)
{
    switch (scene)
    {
    case 0:
        scene_copper(list, time);
        break;
    case 1:
        scene_plasma(list, local);
        break;
    case 2:
        scene_rotozoom(list, local);
        break;
    case 3:
        scene_tunnel(list, local);
        break;
    case 4:
        scene_fire_water(list, local);
        break;
    case 5:
        scene_voxel_mode7(list, local);
        break;
    case 6:
        scene_vectors(list, local);
        break;
    case 7:
        scene_env_cube(list, local);
        break;
    case 8:
        scene_bobs_dots(list, local);
        break;
    case 9:
        scene_fractals(list, local);
        break;
    default:
        scene_bloom_godrays(list, local);
        break;
    }
    (void)fonts;
}

inline void draw_scroller(gfx::DrawList &list, const ui::FontRef &font, float time,
                          float left_edge, float right_edge)
{
    constexpr std::string_view kMessage =
        "PS5 SAVE SYNC CRACKTRO ... 32 DEMOSCENE EFFECTS ON ONE TABLE ... STARFIELD * COPPER BARS * "
        "RASTER BARS * PLASMA * MOIRE * FIRE * WATER RIPPLES * ROTOZOOMER * BOBS * SHADEOBS * "
        "CHECKERBOARD * GLITCH * DITHERING * HALFTONE * TUNNEL * TWISTED BARS * VOXEL LANDSCAPE * "
        "MODE 7 * SPHERE MAPPING * CUBE MAPPING * BUMP MAPPING * DOT SPHERE * WIREFRAME * FLAT AND "
        "PHONG SHADING * GLENZ VECTORS * SHADOW MAPPING * MANDELBROT * JULIA * MANDELBULB * "
        "METABALLS * PARTICLES * BLOOM * GOD RAYS * MOTION BLUR * DEPTH OF FIELD * FEEDBACK TRAILS "
        "... GREETINGS TO ALL PS5 HOMEBREW LEGENDS ... ";
    constexpr float kSize = 23.0f;
    float total = 0.0f;
    for (char c : kMessage)
    {
        const char one[2] = {c, '\0'};
        total += font.measure(std::string_view(one, 1), kSize);
    }
    total += 160.0f;
    if (total <= 1.0f)
        return;
    const float travel = std::fmod(time * 190.0f, total);
    for (int copy = 0; copy < 2; ++copy)
    {
        float x = right_edge - travel + static_cast<float>(copy) * total;
        for (char c : kMessage)
        {
            const char one[2] = {c, '\0'};
            const std::string_view glyph(one, 1);
            const float advance = font.measure(glyph, kSize);
            if (x + advance >= left_edge && x <= right_edge)
            {
                const float wave = std::sin(x * 0.0115f + time * 4.6f) * 22.0f;
                const float baseline = 1002.0f + wave;
                const Color tint = hsv(time * 0.11f + x * 0.00065f, 0.72f, 1.0f, 0.96f);
                ui::text(list, font, glyph, x + 3.0f, baseline + 4.0f, kSize,
                         Color::rgb(0x120a24, 0.88f));
                ui::text(list, font, glyph, x, baseline, kSize, tint);
            }
            x += advance;
        }
    }
}

// Full about screen: background, always-on starfield, current tableau, logo,
// scene badge, 10 s progress bar and sine scroller.
inline void draw(gfx::DrawList &list, const ui::Fonts &fonts, float about_time, float scroller_edge)
{
    const float local = std::fmod(about_time, kSceneTime);
    const int scene = static_cast<int>(about_time / kSceneTime) % kSceneCount;
    const float fade = smooth01(local / 0.30f) * smooth01((kSceneTime - local) / 0.30f);
    const float time = about_time;
    list.gradient_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0x04050d),
                       Color::rgb(0x0e0a26));
    draw_stars(list, time, scene == 0 ? 0.78f : 0.16f, scene == 0 ? 280 : 150,
               scene == 0 ? 0.95f : 0.42f);
    list.push_opacity(fade);
    draw_scene(list, fonts, scene, local, time);
    list.pop_opacity();
    draw_logo(list, fonts, time, scene == 0 || scene == 10);

    // Scene badge + progress timer.
    const std::string name = scene_name(scene);
    const float label_w = std::min(1540.0f, fonts.semibold.measure(name, 19.0f, 2.0f) + 64.0f);
    list.shadow({56.0f, 186.0f, label_w, 48.0f}, 12.0f, 22.0f, Color::rgb(0x000000, 0.45f));
    list.rounded_rect({56.0f, 180.0f, label_w, 44.0f}, 12.0f, Color::rgb(0x080a18, 0.76f));
    list.bordered_rect({56.0f, 180.0f, label_w, 44.0f}, 12.0f, Color::rgb(0x000000, 0.0f), 1.5f,
                       kCrackAccent.with_alpha(0.55f));
    list.rounded_rect({74.0f, 194.0f, 5.0f, 16.0f}, 2.5f, kCrackAccent);
    ui::text(list, fonts.semibold, name, 92.0f, 209.0f, 19.0f, kCrackInk, gfx::Align::left, 2.0f);

    char counter[32];
    std::snprintf(counter, sizeof(counter), "%02d / %02d", scene + 1, kSceneCount);
    ui::text(list, fonts.mono, counter, 1856.0f, 212.0f, 20.0f, kCrackInk.with_alpha(0.8f),
             gfx::Align::right);
    const Rect track{1560.0f, 226.0f, 296.0f, 4.0f};
    list.rounded_rect(track, 2.0f, Color::rgb(0xffffff, 0.16f));
    list.rounded_rect({track.x, track.y, std::max(4.0f, track.w * local / kSceneTime), track.h}, 2.0f,
                      kCrackAccent);

    // Bottom gradient for hint/scroller legibility.
    list.gradient_rect({0.0f, 900.0f, 1920.0f, 180.0f}, 0.0f, Color::rgb(0x04050d, 0.0f),
                       Color::rgb(0x04050d, 0.8f));
    list.push_clip({40.0f, 900.0f, std::max(0.0f, scroller_edge - 40.0f), 170.0f});
    draw_scroller(list, fonts.pixel, time, 40.0f, scroller_edge);
    list.pop_clip();
}

} // namespace hui::concepts::cracktro
