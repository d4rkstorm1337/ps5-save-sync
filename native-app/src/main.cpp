// ps5-homebrew-ui - Application entry point.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opens the display, controller and audio, then runs the shell every frame:
// read input, update, play the sounds it asked for, draw, present. Lifecycle
// markers and frame pacing are logged for hardware runs.

#include "app/shell.hpp"
#include "app/tour.hpp"
#include "audio/cues.hpp"
#include "audio/mixer.hpp"
#include "audio/music.hpp"
#include "core/frame_stats.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "core/settings.hpp"
#include "core/version.hpp"
#include "demo/catalog.hpp"
#include "gfx/canvas.hpp"
#include "fs/explorer_fs.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/display_egl.hpp"
#include "platform/ps5/elevation.hpp"
#include "platform/ps5/pad.hpp"
#include "platform/ps5/system.hpp"
#include "ui/fonts.hpp"
#include "core/lang.hpp"
#include "core/localization.hpp"
#include "embedded_assets.hpp"
#include "savesync/bridge.h"

#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <GL/glcorearb.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <vector>

extern "C" void hui_heap_stats(std::size_t *live_bytes, std::size_t *peak_bytes,
                               std::size_t *blocks, std::size_t *failures);

extern "C" int sceSystemServiceParamGetInt(int, int *);
namespace
{

constexpr const char *kAssets = "/app0/assets";
// Settings live in the title's own save area.
constexpr const char *kDataRoot = "/download0/hui";
// Development output (the tour's pictures and report, the log). A title's
// sandbox has no /data, so it lives in the title's own storage. While the
// title runs, a PC can *read* the folder over FTP as
// /mnt/sandbox/<TITLE_ID>_000/download0/hui/dev, but cannot write there.
constexpr const char *kDevRoot = "/download0/hui/dev";
// Requests therefore come in through the install folder, which a PC can
// write: /data/homebrew/<TITLE_ID>/dev/request.txt is /app0/dev/request.txt
// here. One line: "tour <design id|all> <token>" or "quit - <token>". A
// request is honoured once per token (the last one is remembered in kDevRoot).
constexpr const char *kRequestPath = "/app0/dev/request.txt";
// How long a finished tour stays up so the PC can copy its evidence (the
// storage is unmounted when the title closes) before the app closes itself.
constexpr double kCollectSeconds = 240.0;
// Quarter of a quarter: the title's storage is small and a tour takes
// hundreds of pictures. Enough to compare layout and colour with the PC's.
constexpr int kCaptureWidth = 480;
constexpr int kCaptureHeight = 270;

// Sits on the failure screen while repeating the reason as a PS5 toast, so a
// black screen can still say which stage failed.
[[noreturn]] void park_with(const char *message)
{
    hui::sys::log("[EXPLORER] parked: %s", message);
    // Keep the reason on screen for about 20 seconds, then stay silent.
    for (int i = 0; i < 8; ++i)
    {
        hui::sys::notify(hui::lang::t("Explorateur: %s", "Explorer: %s"), message);
        hui::sys::sleep_us(2500000);
    }
    hui::sys::park();
}

void log_heap(std::uint64_t frames)
{
    std::size_t live = 0;
    std::size_t peak = 0;
    std::size_t blocks = 0;
    std::size_t failures = 0;
    hui_heap_stats(&live, &peak, &blocks, &failures);
    hui::sys::log("[HUI] heap frames=%llu live=%zu peak=%zu blocks=%zu failures=%zu",
                  static_cast<unsigned long long>(frames), live, peak, blocks, failures);
}

// Opens at *resolution (an index into Settings::kResolutions), falling back
// to 1080p; *resolution reports the mode that opened.
bool open_display(hui::ps5::Display &display, int *resolution)
{
    using hui::Settings;
    const Settings::Resolution &mode = Settings::kResolutions[*resolution];
    if (display.open(mode.width, mode.height))
    {
        hui::sys::log("[HUI] display mode %dx%d", display.width(), display.height());
        return true;
    }
    if (*resolution == 0)
        return false;
    hui::sys::log("[HUI] display mode %s failed, using 1080p", mode.label);
    *resolution = 0;
    return display.open(Settings::kResolutions[0].width, Settings::kResolutions[0].height);
}

char g_font_error[256] = {};

struct EmbeddedBlob
{
    const unsigned char *data = nullptr;
    std::size_t size = 0;
};

EmbeddedBlob embedded_font(const char *name)
{
    using namespace embedded_assets;
    if (std::strcmp(name, "inter-regular.huifont") == 0)
        return {kFontInterRegular, kFontInterRegularSize};
    if (std::strcmp(name, "inter-semibold.huifont") == 0)
        return {kFontInterSemibold, kFontInterSemiboldSize};
    if (std::strcmp(name, "montserrat-medium.huifont") == 0)
        return {kFontMontserrat, kFontMontserratSize};
    if (std::strcmp(name, "dejavu-sans-mono.huifont") == 0)
        return {kFontMono, kFontMonoSize};
    if (std::strcmp(name, "press-start-2p.huifont") == 0 ||
        std::strcmp(name, "patrick-hand.huifont") == 0 ||
        std::strcmp(name, "dejavu-serif.huifont") == 0)
        return {kFontInterRegular, kFontInterRegularSize};
    return {};
}

// Writes a small probe of /app0 to the app log and to /download0/hui/dev/paths.log.
void probe_paths()
{
    struct stat status
    {
    };
    const auto has = [&status](const char *path)
    { return ::stat(path, &status) == 0 ? 1 : 0; };
    char line[256];
    std::snprintf(line, sizeof(line), "app0=%d font=%d lapy=%d dl0=%d", has("/app0"),
                  has("/app0/assets/fonts/inter-regular.huifont"), has("/app0/lapy.elf"),
                  has("/download0"));
    hui::sys::log("[EXPLORER] probe %s", line);
    std::FILE *out = std::fopen("/download0/hui/dev/paths.log", "w");
    if (out == nullptr)
        return;
    std::fprintf(out, "%s\n", line);
    for (const char *folder : {"/", "/app0"})
    {
        DIR *dir = opendir(folder);
        if (dir == nullptr)
            continue;
        std::fprintf(out, "%s :", folder);
        for (;;)
        {
            struct dirent *entry = readdir(dir);
            if (entry == nullptr)
                break;
            std::fprintf(out, " %s", entry->d_name);
        }
        std::fprintf(out, "\n");
        closedir(dir);
    }
    std::fclose(out);
}

char g_space_status[200] = {};
const char *g_space_net_detail = "";

void set_space_status(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(g_space_status, sizeof(g_space_status), format, arguments);
    va_end(arguments);
}

extern "C"
{
    int sceNetInit(void);
    int sceNetPoolCreate(const char *name, int size, int flags);
    int sceNetConnect(int socket, const void *address, std::uint32_t address_length);
    int sceNetSend(int socket, const void *data, std::size_t length, int flags);
    int sceNetSetsockopt(int socket, int level, int option, const void *value, std::uint32_t size);
    int sceNetSocket(const char *name, int domain, int type, int protocol);
    int sceNetSocketClose(int socket);
}

struct NetEndpoint
{
    std::uint8_t length;
    std::uint8_t family;
    std::uint16_t port;
    std::uint32_t address;
    std::uint16_t virtual_port;
    std::uint8_t zero[6];
};

bool send_payload_to_elfldr(const char *path)
{
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
    {
        set_space_status(hui::lang::t("helper: relecture KO errno=%d", "helper: read failed errno=%d"), errno);
        return false;
    }
    static bool network_ready = false;
    if (!network_ready)
    {
        const int net_init = sceNetInit();
        const int pool = sceNetPoolCreate("dark-explorer", 64 * 1024, 0);
        hui::sys::log("[EXPLORER] net init=0x%08x pool=%d", static_cast<unsigned>(net_init),
                      pool);
        static char detail[80];
        std::snprintf(detail, sizeof(detail), "net=0x%08x pool=%d",
                      static_cast<unsigned>(net_init), pool);
        g_space_net_detail = detail;
        network_ready = true;
    }
    const int sock = sceNetSocket("space_helper", 2, 1, 6);
    if (sock < 0)
    {
        set_space_status(hui::lang::t("helper: socket KO (%s)", "helper: socket failed (%s)"), g_space_net_detail);
        std::fclose(file);
        return false;
    }
    constexpr int socket_level = 0xffff;
    constexpr int timeout_us = 2000000;
    bool configured = true;
    for (const int option : {0x1105, 0x1106, 0x1109})
        configured &=
            sceNetSetsockopt(sock, socket_level, option, &timeout_us, sizeof(timeout_us)) >= 0;
    constexpr std::uint16_t port = 9021;
    const NetEndpoint endpoint{sizeof(NetEndpoint), 2,
                               static_cast<std::uint16_t>((port << 8) | (port >> 8)),
                               0x0100007f, 0, {0}};
    bool ok = false;
    const int connect_result = configured ? sceNetConnect(sock, &endpoint, sizeof(endpoint)) : -999;
    if (connect_result < 0)
        set_space_status(hui::lang::t("helper: connect 9021 KO (%d, %s)", "helper: connect 9021 failed (%d, %s)"), connect_result,
                         g_space_net_detail);
    if (connect_result >= 0)
    {
        ok = true;
        unsigned char buffer[4096];
        for (;;)
        {
            const std::size_t got = std::fread(buffer, 1, sizeof(buffer), file);
            if (got == 0)
                break;
            std::size_t sent = 0;
            while (sent < got)
            {
                const int count =
                    sceNetSend(sock, buffer + sent, got - sent, 0);
                if (count <= 0)
                {
                    ok = false;
                    break;
                }
                sent += static_cast<std::size_t>(count);
            }
            if (!ok)
                break;
        }
    }
    if (std::ferror(file))
        ok = false;
    std::fclose(file);
    sceNetSocketClose(sock);
    if (connect_result >= 0)
        set_space_status(ok ? hui::lang::t("helper: envoye OK", "helper: sent OK") : hui::lang::t("helper: envoi KO", "helper: send failed"));
    return ok;
}

// Writes the embedded space-probe payload to /download0 and sends it to the
// local elfldr (port 9021). The payload runs outside this process, so its
// statfs calls cannot crash the app.
void launch_space_helper()
{
    using namespace embedded_assets;
    set_space_status(hui::lang::t("helper: demarrage", "helper: starting"));
    if (kSpaceHelperElfSize == 0)
    {
        set_space_status(hui::lang::t("helper: taille 0 (non embarque)", "helper: size 0 (not embedded)"));
        return;
    }
    std::vector<unsigned char> decoded(kSpaceHelperElfSize);
    for (std::size_t i = 0; i < kSpaceHelperElfSize; ++i)
        decoded[i] = static_cast<unsigned char>(kSpaceHelperElf[i] ^ 0xA5);
    static const char *kCandidates[] = {
        "/download0/hui/space_helper.elf",
        "/download0/hui/dev/space_helper.elf",
        "/download0/space_helper.elf",
        "/data/dark-space-helper.elf",
    };
    const char *helper_path = nullptr;
    for (const char *candidate : kCandidates)
    {
        std::FILE *file = std::fopen(candidate, "wb");
        if (file == nullptr)
            continue;
        const std::size_t written = std::fwrite(decoded.data(), 1, decoded.size(), file);
        std::fclose(file);
        if (written == decoded.size())
        {
            chmod(candidate, 0755);
            helper_path = candidate;
            break;
        }
        (void)std::remove(candidate);
    }
    if (helper_path == nullptr)
    {
        const int error = errno;
        set_space_status(hui::lang::t("helper: ecriture KO errno=%d (%s)", "helper: write failed errno=%d (%s)"), error, kCandidates[0]);
        return;
    }
    hui::sys::log("[EXPLORER] helper ecrit dans %s", helper_path);
    send_payload_to_elfldr(helper_path);
}

// The packaged helper lives in /app0/lapy.elf; if /app0 is not readable on this
// firmware, fall back to the copy embedded in eboot.bin written to /download0.
bool prepare_helper(std::string &helper_path)
{
    helper_path = "/app0/lapy.elf";
    if (std::FILE *probe = std::fopen(helper_path.c_str(), "rb"))
    {
        std::fclose(probe);
        return true;
    }
    using namespace embedded_assets;
    if (kLapyElfSize == 0)
        return false;
    helper_path = "/download0/hui/lapy.elf";
    std::FILE *file = std::fopen(helper_path.c_str(), "wb");
    if (file == nullptr)
        return false;
    std::vector<unsigned char> decoded(kLapyElfSize);
    for (std::size_t i = 0; i < kLapyElfSize; ++i)
        decoded[i] = static_cast<unsigned char>(kLapyElf[i] ^ 0xA5);
    const std::size_t written = std::fwrite(decoded.data(), 1, decoded.size(), file);
    std::fclose(file);
    if (written != kLapyElfSize)
        return false;
    chmod(helper_path.c_str(), 0755);
    hui::sys::log("[EXPLORER] helper Lapy embarque ecrit dans %s", helper_path.c_str());
    return true;
}

bool load_font(hui::gfx::Renderer &renderer, const char *name, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    const std::string path = std::string(kAssets) + "/fonts/" + name;
    if (!hui::save::read_file(path, &data))
    {
        const int error = errno;
        const EmbeddedBlob blob = embedded_font(name);
        if (blob.data == nullptr)
        {
            hui::sys::log("[HUI] font %s read failed errno=%d (%s)", name, error, path.c_str());
            std::snprintf(g_font_error, sizeof(g_font_error), hui::lang::t("police %s: lecture KO errno=%d", "font %s: read failed errno=%d"),
                          name, error);
            return false;
        }
        data.assign(reinterpret_cast<const char *>(blob.data), blob.size);
        hui::sys::log("[EXPLORER] font %s: /app0 illisible errno=%d, police embarquee utilisee",
                      name, error);
    }
    if (!font->load(data))
    {
        hui::sys::log("[HUI] font %s parse failed: %s", name, font->error().c_str());
        std::snprintf(g_font_error, sizeof(g_font_error), hui::lang::t("police %s: parse KO: %s", "font %s: parse failed: %s"), name,
                      font->error().c_str());
        return false;
    }
    if (std::string_view(name) == "inter-regular.huifont")
        font->discover_system_fonts(hui::i18n::current().language());
    ref->font = font;
    ref->texture = renderer.batch().create_font_texture(*font);
    return true;
}

// The frame as drawn, bottom row first, as a 24-bit BMP (tour pictures).
bool save_picture(const std::string &path, int width, int height)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const std::uint32_t row = (static_cast<std::uint32_t>(width) * 3 + 3) & ~3u;
    const std::uint32_t size = 54 + row * static_cast<std::uint32_t>(height);
    unsigned char header[54] = {'B', 'M'};
    const auto put = [&](int at, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
            header[at + i] = static_cast<unsigned char>(value >> (8 * i));
    };
    put(2, size);
    put(10, 54);
    put(14, 40);
    put(18, static_cast<std::uint32_t>(width));
    put(22, static_cast<std::uint32_t>(height));
    header[26] = 1;
    header[28] = 24;
    put(34, size - 54);
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    bool ok = std::fwrite(header, 1, sizeof(header), file) == sizeof(header);
    std::vector<unsigned char> line(row);
    for (int y = 0; ok && y < height; ++y)
    {
        const unsigned char *in = pixels.data() + static_cast<std::size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x)
        {
            line[static_cast<std::size_t>(x) * 3 + 0] = in[x * 4 + 2];
            line[static_cast<std::size_t>(x) * 3 + 1] = in[x * 4 + 1];
            line[static_cast<std::size_t>(x) * 3 + 2] = in[x * 4 + 0];
        }
        ok = std::fwrite(line.data(), 1, line.size(), file) == line.size();
    }
    return std::fclose(file) == 0 && ok;
}

} // namespace

extern "C" void explorer_refresh_space()
{
    launch_space_helper();
}

extern "C" const char *explorer_space_status()
{
    return g_space_status;
}

int main()
{
    const auto launch_started = hui::sys::monotonic_us();
    using namespace hui;
    std::snprintf(g_space_status, sizeof(g_space_status), "%s",
                  hui::lang::t("helper: non lance", "helper: not launched"));
    sys::log("[HUI] entry");
    probe_paths();
    // The file explorer needs the whole filesystem: ask the resident Lapy
    // service, or the packaged one-shot helper, before any thread starts.
    {
        std::string helper_path;
        prepare_helper(helper_path);
        const auto elev = elevation::request(elevation::Capability::filesystem,
                                             helper_path.empty() ? "/app0/lapy.elf"
                                                                 : helper_path.c_str());
        sys::log("[SAVESYNC] elevation status=%d path=%s", static_cast<int>(elev),
                 elevation::path());
        struct stat home_stat
        {
        };
        const int home_ok = ::stat("/user/home", &home_stat) == 0 ? 1 : 0;
        char diag[220];
        std::snprintf(diag, sizeof(diag), "Lapy %s (code %d) · /user/home %s",
                      elev == elevation::Status::ok ? "OK" : "erreur",
                      static_cast<int>(elev), home_ok ? "accessible" : "inaccessible");
        ps5sync_ui_set_diag(diag);
        if (std::FILE *boot = std::fopen("/download0/ps5sync/boot.log", "a"))
        {
            std::fprintf(boot, "elevation status=%d path=%s user_home=%d\n",
                         static_cast<int>(elev), elevation::path(), home_ok);
            std::fclose(boot);
        }
    }
    sys::log("[HUI] storage dir=%d", save::ensure_directory(kDataRoot) ? 1 : 0);

    // The display opens at the saved resolution (1080p if that fails).
    const Settings saved = app::Shell::load_settings(kDataRoot);
    int resolution = ps5::Display::supports_display_modes() ? saved.resolution : 0;
    ps5::Display display;
    if (!open_display(display, &resolution))
    {
        sys::log("[HUI] fatal: display open failed");
        park_with(hui::lang::t("Save Sync: init affichage EGL KO (voir app.log)", "Save Sync: EGL display init failed (see app.log)"));
    }

    gfx::Renderer renderer;
    int language_code = 1;
    if (sceSystemServiceParamGetInt(1, &language_code) == 0)
        i18n::current().set_system(i18n::ps5_language(language_code));
    i18n::current().select(saved.language);
    auto active_language = i18n::current().language();
    gfx::Font regular;

    gfx::Font semibold;
    gfx::Font display_font;
    gfx::Font mono;
    gfx::Font pixel;
    gfx::Font hand;
    gfx::Font serif;
    ui::Fonts fonts;
    if (!renderer.init())
    {
        sys::log("[HUI] fatal: renderer init failed");
        park_with(hui::lang::t("Save Sync: init rendu OpenGL KO (voir app.log)", "Save Sync: OpenGL renderer init failed (see app.log)"));
    }
    if (!load_font(renderer, "inter-regular.huifont", &regular, &fonts.regular))
        park_with(g_font_error);
    if (!load_font(renderer, "inter-semibold.huifont", &semibold, &fonts.semibold))
        park_with(g_font_error);
    if (!load_font(renderer, "montserrat-medium.huifont", &display_font, &fonts.display))
        park_with(g_font_error);
    if (!load_font(renderer, "dejavu-sans-mono.huifont", &mono, &fonts.mono))
        park_with(g_font_error);
    if (!load_font(renderer, "press-start-2p.huifont", &pixel, &fonts.pixel))
        park_with(g_font_error);
    if (!load_font(renderer, "patrick-hand.huifont", &hand, &fonts.hand))
        park_with(g_font_error);
    if (!load_font(renderer, "dejavu-serif.huifont", &serif, &fonts.serif))
        park_with(g_font_error);
    demo::Catalog catalog;
    // The explorer draws its own file icons; the showcase's 25 rendered cover
    // textures are unused here and are skipped on 4.xx-startup grounds.
    sys::log("[EXPLORER] cover art skipped for the explorer");

    ps5::Pad pad;
    const bool pad_open = pad.open();
    sys::log("[EXPLORER] pad open=%d", pad_open ? 1 : 0);
    InputTracker tracker;
    std::array<ps5::Pad, 3> guests;
    std::array<InputTracker, 3> guest_inputs;
    std::array<int, 3> guest_users{-1, -1, -1};
    unsigned profile = 0;
    PatternPlayer patterns;
    audio::Mixer mixer;
    // The music stream attaches to the mixer before the audio thread starts.
    audio::MusicPlayer music;
    const int tracks = music.init(mixer, std::string(kAssets) + "/audio/music",
                                  static_cast<std::uint64_t>(sys::monotonic_us()));
    sys::log("[HUI] music songs=%d", tracks);
    ps5::AudioOut audio_out;
    const bool audio_started = audio_out.start(mixer);
    sys::log("[EXPLORER] audio start=%d", audio_started ? 1 : 0);
    audio::SoundBank sounds;
    const auto bank = sounds.load(std::string(kAssets) + "/audio/sfx");
    sys::log("[HUI] sounds files=%d rejected=%d", bank.files, bank.rejected);
    for (const std::string &error : bank.errors)
        sys::log("[HUI] sound rejected %s", error.c_str());

    std::int64_t upload_us = 0;
    gfx::ArtworkCache artwork(
        [&](const gfx::ArtworkCache::Pixels &pixels)
        {
            const auto start = sys::monotonic_us();
            const auto texture =
                renderer.batch().create_texture(pixels.width, pixels.height, pixels.rgba.data());
            upload_us += sys::monotonic_us() - start;
            return texture;
        },
        [](std::uint32_t handle) { glDeleteTextures(1, &handle); }, {.max_dimension = 1920});
    for (auto *face : {&semibold, &display_font, &mono, &pixel, &hand, &serif})
        face->add_fallback(&regular, fonts.regular.texture);
    ps5sync_ui_start();
    sys::log("[SAVESYNC] bridge started");
    app::Shell shell(fonts, catalog, kDataRoot, renderer.glass_texture(), &artwork,
                     "/app0/assets/artwork");
    const std::string version = release_version(read_content_version("/app0/sce_sys/param.json"));
    shell.set_version(version);
    sys::log("[HUI] version %s designs=%zu", version.empty() ? "unknown" : version.c_str(),
             shell.concept_count());

    // A tour request turns this launch into an unattended validation run:
    // every design is shown with scripted input, pictures and a report are
    // written to kDevRoot, and the app closes itself a while later.
    std::unique_ptr<app::Tour> tour;
    save::ensure_directory(kDevRoot);
    const std::string handled_path = std::string(kDevRoot) + "/handled.txt";
    const std::string report_path = std::string(kDevRoot) + "/tour/report.txt";
    bool quit_requested = false;
    const auto poll_request = [&]()
    {
        std::string request;
        if (!save::read_file(kRequestPath, &request, 256))
            return;
        char verb[16] = {};
        char argument[64] = {};
        char token[64] = {};
        if (std::sscanf(request.c_str(), "%15s %63s %63s", verb, argument, token) != 3)
            return;
        std::string handled;
        save::read_file(handled_path, &handled, 128);
        if (handled == token)
            return; // this request was honoured by an earlier launch (or frame)
        save::write_atomic(handled_path, token);
        if (std::strcmp(verb, "quit") == 0)
        {
            quit_requested = true;
        }
        else if (std::strcmp(verb, "tour") == 0 && !tour)
        {
            save::ensure_directory(std::string(kDevRoot) + "/tour");
            std::remove(report_path.c_str()); // a new report must not be taken for an old one
            const bool all = std::strcmp(argument, "all") == 0;
            tour = std::make_unique<app::Tour>(shell, all ? std::string() : std::string(argument));
            sys::log("[HUI] tour requested: %s token=%s", argument, token);
        }
    };
    poll_request();
    double collect_wait = -1.0; // seconds a finished tour has waited to be collected

    std::int64_t previous = sys::monotonic_us();
    std::uint64_t frames = 0;
    FrameStats stats;
    HitchTrace hitches;
    const auto log_hitches = [&](bool flush)
    {
        for (const auto &sample : hitches.take(flush))
        {
            char line[360];
            sample.format(line, sizeof(line));
            sys::log("[HUI] %s", line);
        }
    };
    std::int64_t maintenance_file_us = 0;
    // The FPS readout averages over half a second so the number is readable.
    double fps_seconds = 0.0;
    int fps_frames = 0;
    PadSample samples[64];
    gfx::Canvas capture;
    std::int64_t last_frame_start = sys::monotonic_us();
    for (;;)
    {
        const std::int64_t now = sys::monotonic_us();
        upload_us = 0;
        // Animation time is start-to-start (one full frame), not the gap
        // between the previous swap returning and this frame beginning.
        float dt = frames == 0 ? 1.0f / 60.0f : static_cast<float>(now - last_frame_start) / 1e6f;
        last_frame_start = now;
        if (dt > 0.05f)
            dt = 0.05f; // a hitch must not teleport the animations
        const std::size_t count = pad.read(samples);
        InputFrame input = tracker.update(std::span<const PadSample>(samples, count),
                                          static_cast<std::uint64_t>(now));
        if (tour)
            input = tour->step(dt);
        else
        {
            input.profile = profile;
            input.players[0] = {input.connected, input.pressed, input.nav, pad.user()};
            if (frames % 60 == 0)
                pad.discover(guests);
            for (std::size_t j = 0; j < guests.size(); ++j)
            {
                auto &p = guests[j];
                if (guest_users[j] != p.user())
                {
                    guest_users[j] = p.user();
                    guest_inputs[j] = {};
                }
                if (!p.is_open())
                    continue;
                auto options = guest_inputs[j].settings();
                options.swap_confirm = shell.settings().swap_confirm;
                guest_inputs[j].set_settings(options);
                const auto n = p.read(samples);
                const auto guest = guest_inputs[j].update({samples, n}, now);
                input.players[j + 1] = {guest.connected && !guest.intercepted, guest.pressed,
                                        guest.nav, p.user()};
            }
        }

        const auto input_done = sys::monotonic_us();
        shell.update(input, dt);
        const auto ui_done = sys::monotonic_us();
        if (shell.take_settings_changed())
        {
            const Settings &settings = shell.settings();
            if (active_language != i18n::current().language())
            {
                active_language = i18n::current().language();
                regular.discover_system_fonts(active_language);
            }
            mixer.set_bus_gain(audio::Bus::music, Settings::gain(settings.music_volume));
            mixer.set_bus_gain(audio::Bus::sfx, Settings::gain(settings.sfx_volume));
            mixer.set_bus_gain(audio::Bus::ui, Settings::gain(settings.ui_volume));
            InputSettings input_settings = tracker.settings();
            input_settings.swap_confirm = settings.swap_confirm;
            tracker.set_settings(input_settings);
        }
        const app::Feedback &feedback = shell.feedback();
        for (const audio::CueEvent &event : feedback.cues)
        {
            sounds.play(mixer, event.set == audio::SoundSet::count ? shell.sound_set() : event.set,
                        event);
            if (event.cue == audio::Cue::complete || event.cue == audio::Cue::welcome)
                music.duck();
        }
        if (feedback.next_profile)
        {
            profile = (profile + 1) % controller_profiles().size();
            auto options = controller_profiles()[profile].settings;
            options.swap_confirm = shell.settings().swap_confirm;
            tracker.set_settings(options);
        }
        pad.tick(dt);
        if (!shell.settings().haptics || !input.connected || input.intercepted ||
            input.focus_lost || tour)
        {
            pad.silence();
            patterns.stop();
        }
        else
        {
            pad.resistance(feedback.resistance);
            patterns.play(feedback.pattern, feedback.pattern_gain);
            const float pulse = patterns.tick(dt);
            if (pulse > 0)
                pad.rumble(pulse, dt);
            else if (feedback.rumble_strength > 0)
                pad.rumble(feedback.rumble_strength, feedback.rumble_seconds);
        }
        if (shell.settings().light_bar)
        {
            const gfx::Color accent = shell.accent();
            pad.set_light_bar(static_cast<std::uint8_t>(accent.r * 255.0f),
                              static_cast<std::uint8_t>(accent.g * 255.0f),
                              static_cast<std::uint8_t>(accent.b * 255.0f));
        }
        music.pump(dt);
        const auto feedback_done = sys::monotonic_us();

        shell.compose(renderer);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        renderer.present(0, display.width(), display.height());
        const auto render_done = sys::monotonic_us();
        auto swap_start = render_done;
        if (tour && !tour->capture().empty())
        {
            // The picture is the same frame drawn once more into a small
            // off-screen target: reading the display surface back is slow, and
            // a quarter-size picture is enough to compare with the PC render.
            if (capture.texture() == 0)
                capture.create(kCaptureWidth, kCaptureHeight, 1);
            capture.bind();
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            renderer.present(capture.framebuffer(), kCaptureWidth, kCaptureHeight);
            glBindFramebuffer(GL_FRAMEBUFFER, capture.framebuffer());
            const std::string path = std::string(kDevRoot) + "/tour/" + tour->capture() + ".bmp";
            const bool ok = save_picture(path, kCaptureWidth, kCaptureHeight);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            sys::log("[HUI] tour picture %s ok=%d", tour->capture().c_str(), ok ? 1 : 0);
            tour->capture_done();
            last_frame_start = sys::monotonic_us(); // saving is slow; the frame was not
            swap_start = last_frame_start;
        }
        if (!display.swap())
        {
            sys::log("[HUI] fatal: swap failed frame=%llu error=%s",
                     static_cast<unsigned long long>(frames),
                     ps5::egl_error_name(display.last_error()));
            park_with(hui::lang::t("Save Sync: swap EGL KO (voir app.log)", "Save Sync: EGL swap failed (see app.log)"));
        }
        ++frames;
        if (frames == 300)
        {
            const bool parsed = hui::fsx::space_info("/data").ok;
            static const char *kSpaceFiles[] = {
                "/download0/hui/space.txt",
                "/data/dark-explorer-space.txt",
                "/mnt/sandbox/PPSA99012_000/download0/hui/space.txt",
            };
            bool file_present = false;
            for (const char *candidate : kSpaceFiles)
            {
                std::FILE *probe_file = std::fopen(candidate, "r");
                if (probe_file != nullptr)
                {
                    file_present = true;
                    std::fclose(probe_file);
                }
            }
            sys::log("[EXPLORER] space check parsed=%d file=%d", parsed ? 1 : 0,
                     file_present ? 1 : 0);
            if (parsed)
                set_space_status(hui::lang::t("espace: valeurs OK", "space: values OK"));
            else
            {
                char previous[200];
                std::snprintf(previous, sizeof(previous), "%s", g_space_status);
                set_space_status("%s / %s", previous,
                                 file_present ? hui::lang::t("fichier present, parse KO", "file present, parse failed") : hui::lang::t("fichier absent", "file missing"));
            }
        }
        const std::int64_t presented = sys::monotonic_us();
        const float frame_ms = static_cast<float>(presented - previous) / 1000.0f;
        app::Telemetry &telemetry = shell.telemetry();
        telemetry.artwork_peak_bytes = artwork.peak_bytes();
        if (frames == 1)
        {
            sys::log("[HUI] first-swap ok shapes=%zu draws=%zu", renderer.last_instances(),
                     renderer.last_draw_calls());
            telemetry.first_present_ms = static_cast<float>(presented - launch_started) / 1000.0f;
            const bool hidden = sys::hide_splash_screen();
            sys::log("[HUI] ready splash_hidden=%d", hidden ? 1 : 0);
            log_heap(frames);
        }
        else
        {
            stats.add(static_cast<double>(frame_ms));
            hitches.add(
                {.number = frames,
                 .design = shell.concept_at(shell.current()).info().id,
                 .total_us = presented - previous,
                 .maintenance_us = now - previous,
                 .input_us = input_done - now,
                 .ui_us = ui_done - input_done,
                 .feedback_us = feedback_done - ui_done,
                 .render_us = render_done - feedback_done,
                 .capture_us = swap_start - render_done,
                 .swap_us = presented - swap_start,
                 .upload_us = upload_us,
                 .file_us = maintenance_file_us + telemetry.settings_write_us + music.read_us(),
                 .underruns = mixer.stream_underruns()});
            telemetry.push(frame_ms);
            if (tour)
                tour->record_frame(frame_ms, renderer.last_draw_calls(), renderer.last_instances());
        }
        previous = presented;
        maintenance_file_us = 0;
        telemetry.draw_calls = renderer.last_draw_calls();
        telemetry.instances = renderer.last_instances();
        telemetry.voices = mixer.active_voices();
        fps_seconds += static_cast<double>(frame_ms) / 1000.0;
        ++fps_frames;
        if (fps_seconds >= 0.5)
        {
            telemetry.fps = static_cast<float>(fps_frames / fps_seconds);
            telemetry.average_ms = static_cast<float>(fps_seconds * 1000.0 / fps_frames);
            fps_seconds = 0.0;
            fps_frames = 0;
        }

        if (tour && tour->finished())
        {
            std::string report;
            for (const std::string &line : tour->report())
            {
                sys::log("[HUI] %s", line.c_str());
                report += line + "\n";
            }
            const auto start = sys::monotonic_us();
            save::write_atomic(report_path, report);
            maintenance_file_us += sys::monotonic_us() - start;
            sys::log("[HUI] tour finished designs=%zu", tour->report().size());
            // The storage is unmounted when the title closes, so the app stays
            // up for a while: the PC copies the evidence, then the app closes.
            tour.reset();
            collect_wait = 0.0;
        }
        if (collect_wait >= 0.0)
            collect_wait += static_cast<double>(frame_ms) / 1000.0;
        if (frames % 60 == 0)
        {
            const auto start = sys::monotonic_us();
            poll_request();
            maintenance_file_us += sys::monotonic_us() - start;
            if (quit_requested || collect_wait > kCollectSeconds)
            {
                log_hitches(true);
                sys::log("[HUI] closing: %s",
                         quit_requested ? "quit requested" : "tour evidence window over");
                for (auto &guest : guests)
                    guest.close();
                pad.close();
                sys::quit();
            }
        }
        if (stats.count() == 600)
        {
            log_hitches(false);
            char summary[160];
            stats.format(summary, sizeof(summary));
            sys::log("[HUI] %s draws=%zu shapes=%zu", summary, renderer.last_draw_calls(),
                     renderer.last_instances());
            sys::log("[HUI] audio grains=%llu errors=%llu voices=%d music=%s underruns=%llu",
                     static_cast<unsigned long long>(audio_out.grains()),
                     static_cast<unsigned long long>(audio_out.errors()), mixer.active_voices(),
                     music.current().c_str(),
                     static_cast<unsigned long long>(mixer.stream_underruns()));
            stats.reset();
            if (frames % 3600 < 600)
                log_heap(frames);
        }
    }
}
