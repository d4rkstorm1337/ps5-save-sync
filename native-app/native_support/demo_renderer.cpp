/*
 * ps5-native-app-boilerplate - CPU VideoOut demonstration implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Provides the bounded drawing surface and PS5 presentation loop used by the
 * editable starter application.
 */

#include "demo_renderer.hpp"
#include "frame_submission.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <fcntl.h>
#include <memory>
#include <new>
#include <span>
#include <string_view>

extern "C"
{
    std::size_t sceKernelGetDirectMemorySize();
    int sceKernelAllocateDirectMemory(std::int64_t search_start, std::int64_t search_end,
                                      std::size_t length, std::size_t alignment, int memory_type,
                                      std::int64_t *physical_address);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags,
                                 std::int64_t physical_address, std::size_t alignment);
    int sceKernelSendNotificationRequest(std::uint32_t device, void *request, std::size_t size,
                                         int blocking);
    int sceKernelUsleep(std::uint32_t microseconds);
    int sceKernelOpen(const char *path, int flags, int mode);
    std::int64_t sceKernelWrite(int descriptor, const void *buffer, std::size_t length);
    int sceKernelClose(int descriptor);
    int sceSystemServiceHideSplashScreen();
    int sceVideoOutOpen(std::int32_t user_id, std::int32_t bus_type, std::int32_t index,
                        const void *param);
    int sceVideoOutSetFlipRate(std::int32_t handle, std::int32_t rate);
    int sceVideoOutSubmitFlip(std::int32_t handle, std::int32_t buffer_index,
                              std::uint32_t flip_mode, std::int64_t flip_argument);
    int sceVideoOutWaitVblank(std::int32_t handle);
    bool ps5ObserveOwnedAllocation(const void *address) noexcept;
}

namespace ps5::demo
{
namespace
{
constexpr unsigned frame_width = 1920;
constexpr unsigned frame_height = 1080;
constexpr std::size_t frame_bytes = 0x1000000;
constexpr std::size_t memory_bytes = frame_bytes * 2;
constexpr std::size_t memory_alignment = 0x200000;
constexpr int memory_type_wc_garlic = 3;
constexpr int map_protection = 0x33;
constexpr std::uint64_t pixel_format_rgba8_srgb = UINT64_C(0x8000000022000000);

struct VideoBuffer
{
    void *data;
    void *metadata;
    void *reserved0;
    void *reserved1;
};

struct VideoAttribute
{
    std::uint8_t reserved[80];
};

extern "C" void sceVideoOutSetBufferAttribute2(VideoAttribute *attribute,
                                               std::uint64_t pixel_format,
                                               std::uint32_t tiling_mode, std::uint32_t width,
                                               std::uint32_t height, std::uint64_t option,
                                               std::uint32_t dcc_control,
                                               std::uint64_t dcc_clear_color);
extern "C" int sceVideoOutRegisterBuffers2(std::int32_t handle, std::int32_t set_index,
                                           std::int32_t buffer_index_start, VideoBuffer *buffers,
                                           std::int32_t buffer_count, VideoAttribute *attribute,
                                           std::int32_t category, void *option);

struct NotificationRequest
{
    std::uint8_t reserved[45];
    char message[3075];
};

struct Glyph
{
    char character;
    std::array<std::uint8_t, 7> rows;
};

constexpr std::array<Glyph, 42> glyphs{{
    {' ', {0, 0, 0, 0, 0, 0, 0}},        {'.', {0, 0, 0, 0, 0, 12, 12}},
    {':', {0, 12, 12, 0, 12, 12, 0}},    {'-', {0, 0, 0, 31, 0, 0, 0}},
    {'%', {24, 25, 2, 4, 8, 19, 3}},     {'/', {1, 1, 2, 4, 8, 16, 16}},
    {'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}},
    {'2', {14, 17, 1, 2, 4, 8, 31}},     {'3', {30, 1, 1, 14, 1, 1, 30}},
    {'4', {2, 6, 10, 18, 31, 2, 2}},     {'5', {31, 16, 16, 30, 1, 1, 30}},
    {'6', {14, 16, 16, 30, 17, 17, 14}}, {'7', {31, 1, 2, 4, 8, 8, 8}},
    {'8', {14, 17, 17, 14, 17, 17, 14}}, {'9', {14, 17, 17, 15, 1, 1, 14}},
    {'A', {14, 17, 17, 31, 17, 17, 17}}, {'B', {30, 17, 17, 30, 17, 17, 30}},
    {'C', {14, 17, 16, 16, 16, 17, 14}}, {'D', {30, 17, 17, 17, 17, 17, 30}},
    {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}},
    {'G', {14, 17, 16, 23, 17, 17, 14}}, {'H', {17, 17, 17, 31, 17, 17, 17}},
    {'I', {31, 4, 4, 4, 4, 4, 31}},      {'J', {7, 2, 2, 2, 18, 18, 12}},
    {'K', {17, 18, 20, 24, 20, 18, 17}}, {'L', {16, 16, 16, 16, 16, 16, 31}},
    {'M', {17, 27, 21, 21, 17, 17, 17}}, {'N', {17, 25, 21, 19, 17, 17, 17}},
    {'O', {14, 17, 17, 17, 17, 17, 14}}, {'P', {30, 17, 17, 30, 16, 16, 16}},
    {'Q', {14, 17, 17, 17, 21, 18, 13}}, {'R', {30, 17, 17, 30, 20, 18, 17}},
    {'S', {15, 16, 16, 14, 1, 1, 30}},   {'T', {31, 4, 4, 4, 4, 4, 4}},
    {'U', {17, 17, 17, 17, 17, 17, 14}}, {'V', {17, 17, 17, 17, 17, 10, 4}},
    {'W', {17, 17, 17, 21, 21, 21, 10}}, {'X', {17, 17, 10, 4, 10, 17, 17}},
    {'Y', {17, 17, 10, 4, 4, 4, 4}},     {'Z', {31, 1, 2, 4, 8, 16, 31}},
}};

class LifetimeProbe final
{
  public:
    explicit LifetimeProbe(bool &destroyed) noexcept : destroyed_{&destroyed}
    {
    }

    ~LifetimeProbe()
    {
        *destroyed_ = true;
    }

    LifetimeProbe(const LifetimeProbe &) = delete;
    LifetimeProbe &operator=(const LifetimeProbe &) = delete;

  private:
    bool *destroyed_;
};

NotificationRequest notification{};

void copy_message(std::span<char> destination, std::string_view source) noexcept
{
    if (destination.empty())
        return;

    const std::size_t count =
        source.size() < destination.size() - 1 ? source.size() : destination.size() - 1;
    for (std::size_t index = 0; index < count; ++index)
        destination[index] = source[index];
    destination[count] = '\0';
}

void notify(std::string_view message) noexcept
{
    copy_message(std::span{notification.message}, message);
    (void)sceKernelSendNotificationRequest(0, &notification, sizeof(notification), 0);
}

[[nodiscard]] bool verify_unique_ownership() noexcept
{
    bool destroyed = false;
    {
        std::unique_ptr<LifetimeProbe> probe{new (std::nothrow_t{}) LifetimeProbe{destroyed}};
        if (!ps5ObserveOwnedAllocation(probe.get()))
            return false;
    }
    return destroyed;
}

[[noreturn]] void halt(std::string_view message) noexcept
{
    notify(message);
    for (;;)
        (void)sceKernelUsleep(1000000);
}

[[nodiscard]] constexpr std::span<const std::uint8_t, 7> glyph_rows(char character) noexcept
{
    for (const auto &glyph : glyphs)
    {
        if (glyph.character == character)
            return glyph.rows;
    }
    return glyphs.front().rows;
}

[[nodiscard]] constexpr std::size_t tiled_byte_offset(unsigned x, unsigned y) noexcept
{
    const std::uint32_t offset = ((y << 4) & 0x70U) ^ ((y << 5) & 0xf00U) ^ ((y << 9) & 0x1000U) ^
                                 ((y << 8) & 0x4000U) ^ ((x << 2) & 0xcU) ^ ((x << 5) & 0x380U) ^
                                 ((x << 4) & 0x400U) ^ ((x << 6) & 0x800U) ^ ((x << 9) & 0xa000U);
    const std::uint32_t blocks_per_row = (frame_width + 127U) >> 7;
    const std::uint32_t block_index = (y >> 7) * blocks_per_row + (x >> 7);

    return (static_cast<std::size_t>(block_index) << 16) + offset;
}

void put_pixel_unchecked(std::uint32_t *pixels, unsigned x, unsigned y, Color color) noexcept
{
    auto *bytes = reinterpret_cast<std::uint8_t *>(pixels);
    *reinterpret_cast<std::uint32_t *>(bytes + tiled_byte_offset(x, y)) =
        static_cast<std::uint32_t>(color);
}

void fill_rect(std::uint32_t *pixels, unsigned x, unsigned y, unsigned width, unsigned height,
               Color color) noexcept
{
    if (x >= frame_width || y >= frame_height)
        return;

    const unsigned right = width > frame_width - x ? frame_width : x + width;
    const unsigned bottom = height > frame_height - y ? frame_height : y + height;
    for (unsigned row = y; row < bottom; ++row)
    {
        for (unsigned column = x; column < right; ++column)
            put_pixel_unchecked(pixels, column, row, color);
    }
}

void fill_circle(std::uint32_t *pixels, unsigned center_x, unsigned center_y, unsigned radius,
                 Color color) noexcept
{
    const int signed_radius = static_cast<int>(radius);
    for (int y = -signed_radius; y <= signed_radius; ++y)
    {
        for (int x = -signed_radius; x <= signed_radius; ++x)
        {
            if (x * x + y * y <= signed_radius * signed_radius)
            {
                const int pixel_x = static_cast<int>(center_x) + x;
                const int pixel_y = static_cast<int>(center_y) + y;
                if (pixel_x >= 0 && pixel_y >= 0)
                {
                    const auto bounded_x = static_cast<unsigned>(pixel_x);
                    const auto bounded_y = static_cast<unsigned>(pixel_y);
                    if (bounded_x < frame_width && bounded_y < frame_height)
                        put_pixel_unchecked(pixels, bounded_x, bounded_y, color);
                }
            }
        }
    }
}

void fill_triangle(std::uint32_t *pixels, unsigned center_x, unsigned top, unsigned half_width,
                   unsigned height, Color color) noexcept
{
    if (height == 0 || center_x >= frame_width)
        return;

    for (unsigned row = 0; row < height; ++row)
    {
        const unsigned half = row * half_width / height;
        const unsigned left = half > center_x ? 0 : center_x - half;
        const unsigned right = half >= frame_width - center_x ? frame_width : center_x + half + 1;
        fill_rect(pixels, left, top + row, right - left, 1, color);
    }
}

void draw_text(std::uint32_t *pixels, unsigned x, unsigned y, std::string_view value,
               unsigned scale, Color color) noexcept
{
    for (const char character : value)
    {
        const auto rows = glyph_rows(character);
        for (unsigned row = 0; row < rows.size(); ++row)
        {
            for (unsigned column = 0; column < 5; ++column)
            {
                if ((rows[row] & (1U << (4 - column))) != 0)
                    fill_rect(pixels, x + column * scale, y + row * scale, scale, scale, color);
            }
        }
        x += 6 * scale;
        if (x >= frame_width)
            return;
    }
}

void flush_range(void *address, std::size_t length) noexcept
{
    auto *at = static_cast<std::uint8_t *>(address);
    const auto *end = at + length;

    for (; at < end; at += 64)
        __asm__ volatile("clflush (%0)" : : "r"(at) : "memory");
    __asm__ volatile("mfence" ::: "memory");
}
} // namespace

void Canvas::clear(Color color) noexcept
{
    fill_rect(pixels_, 0, 0, frame_width, frame_height, color);
}

void Canvas::rectangle(unsigned x, unsigned y, unsigned width, unsigned height,
                       Color color) noexcept
{
    fill_rect(pixels_, x, y, width, height, color);
}

void Canvas::circle(unsigned center_x, unsigned center_y, unsigned radius, Color color) noexcept
{
    fill_circle(pixels_, center_x, center_y, radius, color);
}

void Canvas::triangle(unsigned center_x, unsigned top, unsigned half_width, unsigned height,
                      Color color) noexcept
{
    fill_triangle(pixels_, center_x, top, half_width, height, color);
}

void Canvas::text(unsigned x, unsigned y, std::string_view value, unsigned scale,
                  Color color) noexcept
{
    draw_text(pixels_, x, y, value, scale, color);
}

namespace
{
inline void unpack_color(Color color, int &r, int &g, int &b, int &a) noexcept
{
    const unsigned v = static_cast<unsigned>(color);
    r = static_cast<int>(v & 0xffu);
    g = static_cast<int>((v >> 8) & 0xffu);
    b = static_cast<int>((v >> 16) & 0xffu);
    a = static_cast<int>((v >> 24) & 0xffu);
}
inline Color pack_color(int r, int g, int b, int a = 255) noexcept
{
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    if (a < 0) a = 0; if (a > 255) a = 255;
    return static_cast<Color>((static_cast<unsigned>(a) << 24) | (static_cast<unsigned>(b) << 16) |
                              (static_cast<unsigned>(g) << 8) | static_cast<unsigned>(r));
}
inline void blend_pixel_at(std::uint32_t *pixels, unsigned x, unsigned y, Color color,
                           unsigned alpha) noexcept
{
    if (alpha == 0 || x >= frame_width || y >= frame_height) return;
    auto *bytes = reinterpret_cast<std::uint8_t *>(pixels);
    auto *dst = reinterpret_cast<std::uint32_t *>(bytes + tiled_byte_offset(x, y));
    if (alpha >= 255) { *dst = static_cast<std::uint32_t>(color); return; }
    const unsigned d = *dst;
    const int dr = static_cast<int>(d & 0xffu), dg = static_cast<int>((d >> 8) & 0xffu);
    const int db = static_cast<int>((d >> 16) & 0xffu), da = static_cast<int>((d >> 24) & 0xffu);
    int sr, sg, sb, sa;
    unpack_color(color, sr, sg, sb, sa);
    const int inv = 255 - static_cast<int>(alpha);
    const int na = static_cast<int>(alpha) + (da * inv) / 255;
    const int nr = (sr * static_cast<int>(alpha) + dr * inv) / 255;
    const int ng = (sg * static_cast<int>(alpha) + dg * inv) / 255;
    const int nb = (sb * static_cast<int>(alpha) + db * inv) / 255;
    *dst = static_cast<std::uint32_t>(pack_color(nr, ng, nb, na ? na : 255));
}
inline float smooth(float edge0, float edge1, float x) noexcept
{
    if (edge0 == edge1) return x < edge0 ? 0.0f : 1.0f;
    float t = (x - edge0) / (edge1 - edge0);
    if (t < 0.0f) t = 0.0f; if (t > 1.0f) t = 1.0f;
    return t * t * (3.0f - 2.0f * t);
}
} // namespace

void Canvas::vertical_gradient(unsigned x, unsigned y, unsigned width, unsigned height,
                               Color top, Color bottom) noexcept
{
    if (x >= frame_width || y >= frame_height || height == 0) return;
    const unsigned right = width > frame_width - x ? frame_width : x + width;
    const unsigned end = height > frame_height - y ? frame_height : y + height;
    int tr, tg, tb, ta, br, bg, bb, ba;
    unpack_color(top, tr, tg, tb, ta);
    unpack_color(bottom, br, bg, bb, ba);
    for (unsigned row = y; row < end; ++row) {
        const int f = static_cast<int>(((row - y) * 255u) / (height ? height - 1 : 1));
        const Color col = pack_color(tr + (br - tr) * f / 255, tg + (bg - tg) * f / 255,
                                     tb + (bb - tb) * f / 255, 255);
        for (unsigned colx = x; colx < right; ++colx)
            put_pixel_unchecked(pixels_, colx, row, col);
    }
}

void Canvas::blend_rect(int x, int y, int width, int height, Color color, unsigned alpha) noexcept
{
    if (width <= 0 || height <= 0 || alpha == 0) return;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + width; if (x1 > static_cast<int>(frame_width)) x1 = static_cast<int>(frame_width);
    int y1 = y + height; if (y1 > static_cast<int>(frame_height)) y1 = static_cast<int>(frame_height);
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
            blend_pixel_at(pixels_, static_cast<unsigned>(px), static_cast<unsigned>(py), color, alpha);
}

void Canvas::soft_circle(int cx, int cy, int radius, Color color, unsigned alpha) noexcept
{
    if (radius <= 0 || alpha == 0) return;
    const int x0 = cx - radius < 0 ? 0 : cx - radius;
    const int y0 = cy - radius < 0 ? 0 : cy - radius;
    const int x1 = cx + radius >= static_cast<int>(frame_width) ? frame_width - 1 : cx + radius;
    const int y1 = cy + radius >= static_cast<int>(frame_height) ? frame_height - 1 : cy + radius;
    const float r2 = static_cast<float>(radius) * radius;
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float dx = static_cast<float>(px - cx), dy = static_cast<float>(py - cy);
            const float d2 = dx * dx + dy * dy;
            if (d2 >= r2) continue;
            const float fall = 1.0f - d2 / r2;
            const unsigned a = static_cast<unsigned>(static_cast<float>(alpha) * fall * fall);
            if (a) blend_pixel_at(pixels_, static_cast<unsigned>(px), static_cast<unsigned>(py), color, a);
        }
    }
}

void Canvas::rounded_rect_gradient(int x, int y, int width, int height, int radius,
                                   Color top, Color bottom, Color border, int border_width) noexcept
{
    if (width <= 0 || height <= 0) return;
    if (radius < 0) radius = 0;
    if (radius > width / 2) radius = width / 2;
    if (radius > height / 2) radius = height / 2;
    if (border_width < 0) border_width = 0;
    int tr, tg, tb, ta, br, bg, bb, ba, cr, cg, cb, ca;
    unpack_color(top, tr, tg, tb, ta);
    unpack_color(bottom, br, bg, bb, ba);
    unpack_color(border, cr, cg, cb, ca);
    const int x1 = x + width, y1 = y + height;
    const float halfw = width * 0.5f, halfh = height * 0.5f;
    const float cxf = x + halfw, cyf = y + halfh;
    const float innerw = halfw - static_cast<float>(radius);
    const float innerh = halfh - static_cast<float>(radius);
    for (int py = y; py < y1; ++py) {
        if (py < 0 || py >= static_cast<int>(frame_height)) continue;
        const float fy = static_cast<float>(py) + 0.5f - cyf;
        const float qy = std::fabs(fy) - innerh;
        const int grad = height > 1 ? ((py - y) * 255) / (height - 1) : 0;
        const int fr = tr + (br - tr) * grad / 255;
        const int fg = tg + (bg - tg) * grad / 255;
        const int fb = tb + (bb - tb) * grad / 255;
        for (int px = x; px < x1; ++px) {
            if (px < 0 || px >= static_cast<int>(frame_width)) continue;
            const float fx = static_cast<float>(px) + 0.5f - cxf;
            const float qx = std::fabs(fx) - innerw;
            const float ox = qx > 0.0f ? qx : 0.0f;
            const float oy = qy > 0.0f ? qy : 0.0f;
            const float mx = qx > qy ? qx : qy;
            const float d = std::sqrt(ox * ox + oy * oy) + (mx < 0.0f ? mx : 0.0f) -
                            static_cast<float>(radius);
            const float cover = 1.0f - smooth(-0.9f, 0.9f, d);
            if (cover <= 0.002f) continue;
            const float border_t = border_width > 0
                ? smooth(static_cast<float>(-border_width) - 0.9f,
                         static_cast<float>(-border_width) + 0.9f, d)
                : 0.0f;
            const int r = static_cast<int>(fr + (cr - fr) * border_t);
            const int g = static_cast<int>(fg + (cg - fg) * border_t);
            const int b = static_cast<int>(fb + (cb - fb) * border_t);
            const unsigned alpha = static_cast<unsigned>(cover * 255.0f + 0.5f);
            blend_pixel_at(pixels_, static_cast<unsigned>(px), static_cast<unsigned>(py),
                           pack_color(r, g, b, 255), alpha);
        }
    }
}

bool Canvas::save_ppm(const char *path) const noexcept
{
    if (path == nullptr)
        return false;
    const int file = sceKernelOpen(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file < 0)
        return false;
    const auto write_all = [&](const void *data, std::size_t length)
    {
        auto *bytes = static_cast<const std::uint8_t *>(data);
        while (length != 0)
        {
            const std::int64_t written = sceKernelWrite(file, bytes, length);
            if (written <= 0)
                return false;
            bytes += written;
            length -= static_cast<std::size_t>(written);
        }
        return true;
    };
    constexpr char header[] = "P6\n1920 1080\n255\n";
    bool ok = write_all(header, sizeof(header) - 1);
    std::array<std::uint8_t, frame_width * 3> row{};
    const auto *pixels = reinterpret_cast<const std::uint8_t *>(pixels_);
    for (unsigned y = 0; ok && y < frame_height; ++y)
    {
        for (unsigned x = 0; x < frame_width; ++x)
        {
            const std::size_t offset = tiled_byte_offset(x, y);
            row[x * 3] = pixels[offset];
            row[x * 3 + 1] = pixels[offset + 1];
            row[x * 3 + 2] = pixels[offset + 2];
        }
        ok = write_all(row.data(), row.size());
    }
    return sceKernelClose(file) == 0 && ok;
}

[[noreturn]] void run(DrawScene draw, std::string_view ready_message) noexcept
{
    detail::present(draw, ready_message, false);
}

[[noreturn]] void run_frames(DrawScene draw, std::string_view ready_message) noexcept
{
    detail::present(draw, ready_message, true);
}

[[noreturn]] void detail::present(DrawScene draw, std::string_view ready_message,
                                  bool every_frame) noexcept
{
    if (!verify_unique_ownership())
        halt("Hello World: unique ownership failed");
    if (draw == nullptr)
        halt("Hello World: scene callback missing");

    (void)sceSystemServiceHideSplashScreen();
    const int video = sceVideoOutOpen(0xff, 0, 0, nullptr);
    if (video < 0)
        halt("Hello World: sceVideoOutOpen failed");

    const std::size_t pool_size = sceKernelGetDirectMemorySize();
    if (pool_size < memory_bytes)
        halt("Hello World: insufficient direct memory");

    std::int64_t physical_address = 0;
    int result =
        sceKernelAllocateDirectMemory(0, static_cast<std::int64_t>(pool_size), memory_bytes,
                                      memory_alignment, memory_type_wc_garlic, &physical_address);
    if (result < 0)
        halt("Hello World: direct-memory allocation failed");

    void *mapped = nullptr;
    result = sceKernelMapDirectMemory(&mapped, memory_bytes, map_protection, 0, physical_address,
                                      memory_alignment);
    if (result < 0)
        halt("Hello World: direct-memory mapping failed");

    Canvas first{static_cast<std::uint32_t *>(mapped)};
    auto *second_frame = static_cast<std::uint8_t *>(mapped) + frame_bytes;
    Canvas second{reinterpret_cast<std::uint32_t *>(second_frame)};
    draw(first);
    draw(second);
    flush_range(mapped, memory_bytes);

    std::array<VideoBuffer, 2> buffers{{
        {mapped, nullptr, nullptr, nullptr},
        {second_frame, nullptr, nullptr, nullptr},
    }};
    VideoAttribute attribute{};
    (void)sceVideoOutSetFlipRate(video, 0);
    sceVideoOutSetBufferAttribute2(&attribute, pixel_format_rgba8_srgb, 0, frame_width,
                                   frame_height, 0, 0, 0);

    result = sceVideoOutRegisterBuffers2(video, 0, 0, buffers.data(),
                                         static_cast<std::int32_t>(buffers.size()), &attribute, 0,
                                         nullptr);
    if (result < 0)
        halt("Hello World: buffer registration failed");
    if (sceVideoOutSubmitFlip(video, 0, 1, 1) < 0)
        halt("Hello World: initial flip failed");

    if (sceVideoOutWaitVblank(video) < 0)
        halt("Hello World: initial vblank failed");
    notify(ready_message);

    if (every_frame)
    {
        detail::FrameSubmission submission;
        for (;;)
        {
            const bool presented = submission.present_next(
                [&](int buffer)
                {
                    auto &back = buffers[static_cast<std::size_t>(buffer)];
                    Canvas canvas{static_cast<std::uint32_t *>(back.data)};
                    draw(canvas);
                    flush_range(back.data, frame_bytes);
                },
                [&](int buffer, std::uint64_t frame) {
                    return sceVideoOutSubmitFlip(video, buffer, 1,
                                                 static_cast<std::int64_t>(frame)) >= 0;
                },
                [&] { return sceVideoOutWaitVblank(video) >= 0; });
            if (!presented)
                halt("Hello World: frame presentation failed");
        }
    }

    // Returning from main or calling exit crashes this launch context.
    for (;;)
        (void)sceKernelUsleep(1000000);
}
} // namespace ps5::demo
