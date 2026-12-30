// PS5 Save Sync - écran de synchronisation des sauvegardes.
// Même langage visuel que PS5 File Explorer (ps5-homebrew-ui).
#include "concepts/concepts.hpp"
#include "concepts/cracktro.hpp"
#include "audio/cues.hpp"
#include "core/input.hpp"
#include "core/lang.hpp"
#include "core/tween.hpp"
#include "fs/explorer_fs.hpp"
#include "gfx/draw_list.hpp"
#include "savesync/bridge.h"
#include "ui/components/input_prompt.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"
#include "ui/motion.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace hui::concepts
{
namespace
{
using gfx::Color;
using gfx::Rect;
namespace fsx = hui::fsx;

// ---- le langage visuel (identique à l'explorateur) ------------------------
const Color kWhite = Color::rgb(0xffffff);
const Color kInk = Color::rgb(0xe8ecf3);
const Color kGraphite = Color::rgb(0x14171c);
const Color kPanel = Color::rgb(0x191d24);
const Color kAccent = Color::rgb(0x5aa9ff);
const Color kDanger = Color::rgb(0xff6f6f);
const Color kGreen = Color::rgb(0x63d68f);
const Color kWarn = Color::rgb(0xf0c463);
const Color kClear = Color::rgb(0x000000, 0.0f);
constexpr float kMargin = 96.0f;
constexpr float kRight = 1824.0f;
constexpr float kRailX = kMargin;
constexpr float kRailW = 264.0f;
constexpr float kListX = 392.0f;
constexpr float kListW = 936.0f;
constexpr float kPreviewX = 1360.0f;
constexpr float kPreviewW = 464.0f;
constexpr float kHeaderY = 203.0f;
constexpr float kListTop = 220.0f;
constexpr float kRowH = 52.0f;
constexpr int kRows = 13;
constexpr float kListH = kRowH * static_cast<float>(kRows);
constexpr float kIconX = 36.0f;
constexpr float kNameX = 66.0f;
constexpr float kNameW = 440.0f;
constexpr float kKindX = 556.0f;
constexpr float kSizeX = 756.0f;
constexpr float kDateX = 912.0f;
constexpr float kCheckShift = 30.0f;
constexpr float kNameSize = 24.0f;
constexpr float kMonoSize = 20.0f;
constexpr float kRadius = 10.0f;
constexpr float kDialogRadius = 22.0f;
constexpr float kBarY = 912.0f;
constexpr float kMenuW = 300.0f;
constexpr float kMenuHead = 46.0f;
constexpr float kMenuItemH = 50.0f;
constexpr float kMenuPad = 10.0f;
constexpr float kVerRowH = 54.0f;
constexpr int kVerRows = 7;
constexpr float kVerH = kVerRowH * static_cast<float>(kVerRows);

const char *const kTechniquesFr[] = {
    "Synchronisation des sauvegardes PS4 et PS5 vers dossier, NAS, WebDAV ou S3",
    "Historique versionné et restauration sélective d'un snapshot ou d'un fichier",
    "Résolution des conflits local / distant sans perte de sauvegarde",
    "Nettoyage des anciennes versions selon la rétention configurée",
    "Interface locale sur la PS5 et tableau de bord web intégré",
};
const char *const kTechniquesEn[] = {
    "PS4 and PS5 saves synced to a folder, NAS, WebDAV or S3 remote",
    "Versioned history with selective restore of a snapshot or a single file",
    "Local / remote conflict resolution without losing a save",
    "Old version cleanup following the configured retention",
    "Native PS5 screen and built-in web dashboard",
};

constexpr std::uint32_t kKindTints[fsx::kKinds] = {
    0x6fb2ff, 0x5fd6b0, 0xb9a2ff, 0xff9479, 0xe8c35c, 0x63d2f2, 0xb4bdca, 0xff9cc4, 0x9aa4b2};

Color tint_of(fsx::Kind kind)
{
    return Color::rgb(kKindTints[static_cast<int>(kind)]);
}

// ---- petits utilitaires ---------------------------------------------------
void format_size(std::uint64_t bytes, char *out, std::size_t capacity)
{
    const char *const units[] = {lang::t("o", "B"), lang::t("Ko", "KB"), lang::t("Mo", "MB"),
                                 lang::t("Go", "GB"), lang::t("To", "TB")};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 999.5 && unit < 4)
    {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0)
        std::snprintf(out, capacity, "%d %s", static_cast<int>(bytes), units[0]);
    else if (unit == 1)
        std::snprintf(out, capacity, "%.0f %s", value, units[1]);
    else if (value < 9.995)
        std::snprintf(out, capacity, "%.2f %s", value, units[unit]);
    else if (value < 99.95)
        std::snprintf(out, capacity, "%.1f %s", value, units[unit]);
    else
        std::snprintf(out, capacity, "%.0f %s", value, units[unit]);
}

void format_date(std::int64_t mtime, char *out, std::size_t capacity)
{
    if (mtime <= 0)
    {
        std::snprintf(out, capacity, "—");
        return;
    }
    const std::time_t t = static_cast<std::time_t>(mtime);
    const struct tm *local = std::localtime(&t);
    if (local == nullptr)
    {
        std::snprintf(out, capacity, "—");
        return;
    }
    std::strftime(out, capacity, "%Y-%m-%d", local);
}

void format_datetime(std::int64_t mtime, char *out, std::size_t capacity)
{
    if (mtime <= 0)
    {
        std::snprintf(out, capacity, "—");
        return;
    }
    const std::time_t t = static_cast<std::time_t>(mtime);
    const struct tm *local = std::localtime(&t);
    if (local == nullptr)
    {
        std::snprintf(out, capacity, "—");
        return;
    }
    std::strftime(out, capacity, "%Y-%m-%d %H:%M", local);
}

int compare_names(const std::string &a, const std::string &b)
{
    const std::size_t count = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z')
            x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = static_cast<char>(y - 'A' + 'a');
        if (x != y)
            return x < y ? -1 : 1;
    }
    if (a.size() == b.size())
        return 0;
    return a.size() < b.size() ? -1 : 1;
}

// ---- icônes, assemblées avec les primitives du kit ------------------------
void draw_icon(gfx::DrawList &list, fsx::Kind kind, float cx, float cy, float s,
               Color tint)
{
    const Color wash = tint.with_alpha(0.16f);
    const float h = s * 0.5f;
    const float stroke = std::max(1.5f, s * 0.065f);
    const Rect page{cx - s * 0.36f, cy - h, s * 0.72f, s};
    switch (kind)
    {
    case fsx::Kind::folder:
    {
        const Color back = gfx::mix(tint, kGraphite, 0.38f);
        list.rounded_rect({cx - h, cy - s * 0.42f, s * 0.46f, s * 0.3f}, s * 0.09f, back);
        list.rounded_rect({cx - h, cy - s * 0.3f, s, s * 0.72f}, s * 0.1f, back);
        list.gradient_rect({cx - h, cy - s * 0.19f, s, s * 0.61f}, s * 0.1f, tint,
                           gfx::mix(tint, kGraphite, 0.2f));
        break;
    }
    case fsx::Kind::image:
    {
        const Rect frame{cx - h, cy - s * 0.4f, s, s * 0.8f};
        list.bordered_rect(frame, s * 0.1f, wash, stroke, tint);
        list.circle(cx + s * 0.2f, cy - s * 0.15f, s * 0.085f, tint);
        const float base = frame.y + frame.h - stroke - s * 0.05f;
        list.triangle({cx - s * 0.36f, base - s * 0.32f, s * 0.46f, s * 0.32f}, tint);
        list.triangle({cx - s * 0.02f, base - s * 0.2f, s * 0.36f, s * 0.2f},
                      tint.with_alpha(0.65f));
        break;
    }
    case fsx::Kind::music:
    {
        const float r = s * 0.13f;
        const float x1 = cx - s * 0.2f + r - stroke * 0.5f;
        const float x2 = cx + s * 0.24f + r - stroke * 0.5f;
        list.circle(cx - s * 0.2f, cy + s * 0.27f, r, tint);
        list.circle(cx + s * 0.24f, cy + s * 0.17f, r, tint);
        list.line(x1, cy + s * 0.27f, x1, cy - s * 0.28f, stroke, tint);
        list.line(x2, cy + s * 0.17f, x2, cy - s * 0.38f, stroke, tint);
        list.line(x1, cy - s * 0.28f, x2, cy - s * 0.38f, stroke * 1.9f, tint);
        break;
    }
    case fsx::Kind::video:
    {
        const Rect frame{cx - h, cy - s * 0.36f, s, s * 0.72f};
        list.bordered_rect(frame, s * 0.1f, wash, stroke, tint);
        for (int i = 0; i < 4; ++i)
        {
            const float x = frame.x + s * (0.15f + 0.2f * static_cast<float>(i));
            const float hole = s * 0.07f;
            list.rounded_rect({x, frame.y + stroke + s * 0.04f, s * 0.1f, hole}, 1, tint);
            list.rounded_rect({x, frame.y + frame.h - stroke - s * 0.04f - hole, s * 0.1f, hole},
                              1, tint);
        }
        list.triangle({cx - s * 0.1f, cy - s * 0.12f, s * 0.24f, s * 0.24f}, tint, 0.0f, 1.5708f);
        break;
    }
    case fsx::Kind::archive:
    {
        list.bordered_rect(page, s * 0.1f, wash, stroke, tint);
        for (int i = 0; i < 5; ++i)
        {
            const float x = cx - s * 0.08f + static_cast<float>(i % 2) * s * 0.08f;
            list.rounded_rect({x, page.y + stroke + s * 0.05f + static_cast<float>(i) * s * 0.1f,
                               s * 0.08f, s * 0.08f},
                              1, tint);
        }
        list.bordered_rect({cx - s * 0.1f, cy + s * 0.16f, s * 0.2f, s * 0.2f}, s * 0.05f, kClear,
                           stroke * 0.8f, tint);
        break;
    }
    case fsx::Kind::save:
    {
        const Rect card{cx - s * 0.4f, cy - s * 0.44f, s * 0.8f, s * 0.88f};
        list.bordered_rect(card, s * 0.1f, wash, stroke, tint);
        list.rounded_rect({cx - s * 0.2f, card.y + stroke, s * 0.4f, s * 0.24f}, s * 0.03f, tint);
        list.bordered_rect({cx - s * 0.24f, cy + s * 0.04f, s * 0.48f, s * 0.26f}, s * 0.04f, kClear,
                           stroke * 0.8f, tint);
        break;
    }
    case fsx::Kind::text:
    {
        list.bordered_rect(page, s * 0.1f, wash, stroke, tint);
        for (int i = 0; i < 4; ++i)
        {
            const float y = cy - s * 0.24f + static_cast<float>(i) * s * 0.16f;
            list.line(cx - s * 0.18f, y, cx + (i == 3 ? s * 0.02f : s * 0.18f), y, stroke * 0.8f,
                      tint);
        }
        break;
    }
    case fsx::Kind::app:
    {
        list.gradient_rect({cx - s * 0.42f, cy - s * 0.42f, s * 0.84f, s * 0.84f}, s * 0.24f, tint,
                           gfx::mix(tint, kGraphite, 0.32f));
        for (int i = 0; i < 4; ++i)
        {
            list.circle(cx + (i % 2 == 0 ? -1.0f : 1.0f) * s * 0.14f,
                        cy + (i < 2 ? -1.0f : 1.0f) * s * 0.14f, s * 0.075f,
                        kGraphite.with_alpha(0.82f));
        }
        break;
    }
    case fsx::Kind::other:
    {
        list.bordered_rect(page, s * 0.1f, wash, stroke, tint);
        list.line(cx - s * 0.18f, cy, cx + s * 0.18f, cy, stroke * 0.8f, tint);
        break;
    }
    }
}

void draw_drive(gfx::DrawList &list, bool removable, float cx, float cy, float s, Color tint)
{
    const float stroke = std::max(1.5f, s * 0.065f);
    if (removable)
    {
        list.rounded_rect({cx - s * 0.5f, cy - s * 0.13f, s * 0.24f, s * 0.26f}, s * 0.04f, tint);
        list.bordered_rect({cx - s * 0.3f, cy - s * 0.24f, s * 0.8f, s * 0.48f}, s * 0.1f,
                           tint.with_alpha(0.16f), stroke, tint);
        list.circle(cx + s * 0.3f, cy, s * 0.06f, tint);
        return;
    }
    list.bordered_rect({cx - s * 0.5f, cy - s * 0.32f, s, s * 0.64f}, s * 0.12f,
                       tint.with_alpha(0.16f), stroke, tint);
    list.line(cx - s * 0.3f, cy + s * 0.1f, cx + s * 0.06f, cy + s * 0.1f, stroke * 0.8f,
              tint.with_alpha(0.6f));
    list.circle(cx + s * 0.3f, cy + s * 0.1f, s * 0.06f, tint);
}

void draw_check(gfx::DrawList &list, float cx, float cy, float r, Color disc, Color ink)
{
    if (r < 0.5f)
        return;
    list.circle(cx, cy, r, disc);
    const float t = r * 0.24f;
    list.line(cx - r * 0.45f, cy + r * 0.04f, cx - r * 0.12f, cy + r * 0.38f, t, ink);
    list.line(cx - r * 0.12f, cy + r * 0.38f, cx + r * 0.46f, cy - r * 0.3f, t, ink);
}

void draw_chevron(gfx::DrawList &list, float cx, float cy, float s, Color color)
{
    list.line(cx - s * 0.3f, cy - s * 0.5f, cx + s * 0.3f, cy, 2.0f, color);
    list.line(cx + s * 0.3f, cy, cx - s * 0.3f, cy + s * 0.5f, 2.0f, color);
}

float fit_text(gfx::DrawList &list, const ui::FontRef &font, std::string_view value, float x,
               float baseline, float size, Color color, float max_width,
               gfx::Align align = gfx::Align::left)
{
    if (font.measure(value, size) <= max_width)
        return ui::text(list, font, value, x, baseline, size, color, align);
    return ui::text(list, font, font.font->fit(value, size, max_width), x, baseline, size, color,
                    align);
}

void glass_panel(gfx::DrawList &list, std::uint32_t glass, const Rect &r, float radius)
{
    list.shadow({r.x, r.y + 18, r.w, r.h}, radius, 46, Color::rgb(0x000000, 0.55f));
    list.glass(glass, r, radius, kWhite);
    list.rounded_rect(r, radius, kPanel.with_alpha(0.72f));
    list.bordered_rect(r, radius, kClear, 1.5f, kWhite.with_alpha(0.14f));
}

// ---- modèle de l'écran ----------------------------------------------------
enum class Place : std::uint8_t
{
    saves,
    conflicts,
    remotes,
};
constexpr int kPlaceCount = 3;

enum class Sort : std::uint8_t
{
    name,
    size,
    date,
    kind,
};
constexpr int kSorts = 4;

enum class Zone : std::uint8_t
{
    rail,
    list,
};

enum class Layer : std::uint8_t
{
    none,
    menu,
    versions,
    confirm,
    resolve,
    about,
    remotes,
    prompt,
};
constexpr int kLayers = 8;

enum class PromptKind : std::uint8_t
{
    none,
    remote_field,
};

enum RemoteField : int
{
    rName,
    rPath,
    rUrl,
    rPort,
    rFtpMode,
    rUser,
    rPass,
    rPrefix,
    rEndpoint,
    rBucket,
    rRegion,
    rAccess,
    rSecret,
    rPathStyle,
};

enum class RowKind : std::uint8_t
{
    save,
    conflict,
    remote,
};

struct Row
{
    RowKind kind = RowKind::save;
    std::string key;
    std::string title;
    std::string title_id;
    std::string state;
    std::string source;
    std::string app_ver;
    std::string policy;
    std::string raw_type;
    std::string error;
    std::uint64_t size = 0;
    int files = 0;
    std::int64_t updated = 0;
    bool ok = false;
    bool selected = false;
    bool ps5 = false;
};

enum class ConfirmKind : std::uint8_t
{
    restore_source,
    restore_export,
    gc,
};

enum MenuItem : int
{
    kSync,
    kVersions,
    kRestore,
    kExport,
    kRemotes,
    kResolve,
    kGC,
    kLanguage,
    kAbout,
    kMenuItems,
};

const char *sort_hint(int sort)
{
    switch (sort)
    {
    case 0:
        return lang::t("Tri : Nom", "Sort: Name");
    case 1:
        return lang::t("Tri : Taille", "Sort: Size");
    case 2:
        return lang::t("Tri : Date", "Sort: Date");
    default:
        return lang::t("Tri : Type", "Sort: Type");
    }
}

const char *sort_word(int sort)
{
    switch (sort)
    {
    case 0:
        return lang::t("par nom", "by name");
    case 1:
        return lang::t("plus lourdes d'abord", "largest first");
    case 2:
        return lang::t("plus récentes d'abord", "newest first");
    default:
        return lang::t("par type", "by type");
    }
}

const char *place_name(Place place)
{
    switch (place)
    {
    case Place::saves:
        return lang::t("Sauvegardes", "Saves");
    case Place::conflicts:
        return lang::t("Conflits", "Conflicts");
    case Place::remotes:
    default:
        return lang::t("Distants", "Remotes");
    }
}

const char *place_item_word(Place place, int count)
{
    if (place == Place::conflicts)
        return count == 1 ? lang::t("conflit", "conflict") : lang::t("conflits", "conflicts");
    if (place == Place::remotes)
        return count == 1 ? lang::t("distant", "remote") : lang::t("distants", "remotes");
    return count == 1 ? lang::t("sauvegarde", "save") : lang::t("sauvegardes", "saves");
}

std::string state_label(const std::string &state)
{
    if (state == "synced")
        return lang::t("Synchronisée", "Synced");
    if (state == "pending")
        return lang::t("En attente", "Pending");
    if (state == "conflict")
        return lang::t("Conflit", "Conflict");
    if (state == "error")
        return lang::t("Erreur", "Error");
    if (state == "ok")
        return lang::t("Connecté", "Online");
    if (state == "remote_error")
        return lang::t("Injoignable", "Unreachable");
    return state.empty() ? "—" : state;
}

Color state_color(const std::string &state)
{
    if (state == "conflict" || state == "error" || state == "remote_error")
        return kDanger;
    if (state == "synced" || state == "ok")
        return kGreen;
    if (state == "pending")
        return kWarn;
    return kInk.with_alpha(0.92f);
}

std::string remote_type_label(const std::string &type)
{
    if (type == "folder")
        return lang::t("Dossier", "Folder");
    if (type == "webdav")
        return "WebDAV";
    if (type == "s3")
        return "S3";
    if (type == "ftp")
        return "FTP";
    if (type == "sftp")
        return "SFTP";
    return type.empty() ? "—" : type;
}

// ---- l'écran --------------------------------------------------------------
class SaveSync final : public app::Concept
{
  public:
    explicit SaveSync(app::Context &context) : context_(context)
    {
        if (context_.settings.language.empty())
            i18n::current().select("fr");
        refresh_info();
        menu_pos_.snap(0.0f);
        confirm_pos_.snap(0.0f);
        version_pos_.snap(0.0f);
        bar_.snap(0.0f);
        toast_.snap(0.0f);
        dim_.snap(0.0f);
        gauge_fx_.snap(0.0f);
        arrow_x_spring_.snap(arrow_x());
        configure_prompt();
        ps5sync_ui_start();
        refresh_snapshot(true);
    }

    const app::ConceptInfo &info() const override
    {
        return info_;
    }

    void enter() override
    {
        age_ = 0.0f;
        layer_ = Layer::none;
        zone_ = Zone::list;
        remote_form_ = false;
        if (prompt_.is_open() || prompt_.visible())
            prompt_.dismiss();
        refresh_snapshot(true);
    }

    std::span<const app::TourStep> tour() const override
    {
#ifdef __PROSPERO__
        return {};
#else
        return kTour;
#endif
    }

    void update(const InputFrame &input, float dt, app::Feedback &feedback) override
    {
        age_ += dt;
        clock_ += dt;
        refresh_timer_ -= dt;
        if (refresh_timer_ <= 0.0f)
        {
            refresh_timer_ = 1.5f;
            refresh_snapshot(false);
        }
        switch (layer_)
        {
        case Layer::none:
            if (zone_ == Zone::rail)
                update_rail(input, feedback);
            else
                update_list(input, dt, feedback);
            break;
        case Layer::menu:
            update_menu(input, feedback);
            break;
        case Layer::versions:
            update_versions(input, feedback);
            break;
        case Layer::confirm:
            update_confirm(input, feedback);
            break;
        case Layer::resolve:
            update_resolve(input, feedback);
            break;
        case Layer::about:
            update_about(input, dt, feedback);
            break;
        case Layer::remotes:
            update_remotes(input, feedback);
            break;
        case Layer::prompt:
            update_prompt(input, feedback);
            break;
        }
        advance(dt);
    }

    void draw(app::Frame &frame) const override
    {
        frame.backdrop.mode = gfx::BackdropMode::gradient;
        frame.backdrop.colors[0] = Color::rgb(0x191d24);
        frame.backdrop.colors[1] = Color::rgb(0x0e1014);
        frame.backdrop.colors[2] = Color::rgb(0x21405f);
        frame.backdrop.params[0] = 0.78f;
        frame.backdrop.params[1] = 0.0f;
        frame.backdrop.params[2] = 0.45f;
        frame.backdrop.time = context_.settings.reduced_motion ? 0.0f : clock_;

        gfx::DrawList &list = frame.scene;
        const float back = dim_.value;
        list.push_transform(1.0f - 0.02f * back, 960, 540, 0, 0);
        draw_top(list);
        draw_rail(list);
        draw_list(list);
        draw_preview(list);
        draw_selection_bar(list);
        list.pop_transform();
        if (back > 0.01f)
            list.rounded_rect({0, 0, gfx::kVirtualWidth, gfx::kVirtualHeight}, 0,
                              Color::rgb(0x06080b, 0.5f * back));

        gfx::DrawList &overlay = frame.overlay;
        bool glass = prompt_.visible();
        for (int i = 1; i < kLayers; ++i)
            glass = glass || fx_[i].value > 0.01f;
        if (glass)
        {
            frame.glass = true;
            if (fx_[static_cast<int>(Layer::menu)].value > 0.01f)
                draw_menu(overlay, frame.glass_texture);
            if (fx_[static_cast<int>(Layer::versions)].value > 0.01f)
                draw_versions(overlay, frame.glass_texture);
            if (fx_[static_cast<int>(Layer::confirm)].value > 0.01f)
                draw_confirm(overlay, frame.glass_texture);
            if (fx_[static_cast<int>(Layer::resolve)].value > 0.01f)
                draw_resolve(overlay, frame.glass_texture);
            if (fx_[static_cast<int>(Layer::about)].value > 0.01f)
                draw_about(overlay, frame.glass_texture);
            if (fx_[static_cast<int>(Layer::remotes)].value > 0.01f)
                draw_remotes(overlay, frame.glass_texture);
        }
        if (prompt_.visible())
        {
            ui::Canvas canvas{overlay, context_.fonts, frame.glass_texture, clock_};
            prompt_.draw(canvas);
        }
        draw_toast(overlay);
        draw_hints(layer_ == Layer::none ? frame.scene : overlay);
    }

  private:
    // ---- préparation ------------------------------------------------------
    void refresh_info()
    {
        if (lang::french())
            info_ = app::ConceptInfo{"savesync", "PS5 Save Sync",
                                     "Synchronisation versionnée des sauvegardes PS4/PS5",
                                     "src/concepts/savesync.cpp", audio::SoundSet::paper, kAccent,
                                     std::span<const char *const>(kTechniquesFr,
                                                                  std::size(kTechniquesFr))};
        else
            info_ = app::ConceptInfo{"savesync", "PS5 Save Sync",
                                     "Versioned PS4/PS5 save synchronization",
                                     "src/concepts/savesync.cpp", audio::SoundSet::paper, kAccent,
                                     std::span<const char *const>(kTechniquesEn,
                                                                  std::size(kTechniquesEn))};
    }

    Place place_enum() const
    {
        return static_cast<Place>(std::clamp(static_cast<int>(place_), 0, kPlaceCount - 1));
    }

    const Row *focused_row() const
    {
        if (rows_.empty())
            return nullptr;
        return &rows_[static_cast<std::size_t>(std::clamp(focus_, 0, static_cast<int>(rows_.size()) - 1))];
    }

    Row *focused_row_mut()
    {
        if (rows_.empty())
            return nullptr;
        return &rows_[static_cast<std::size_t>(std::clamp(focus_, 0, static_cast<int>(rows_.size()) - 1))];
    }

    static fsx::Kind icon_kind(const Row &row)
    {
        if (row.kind == RowKind::save)
            return fsx::Kind::save;
        if (row.kind == RowKind::conflict)
            return fsx::Kind::save;
        return fsx::Kind::save;
    }

    static Color row_tint(const Row &row)
    {
        if (row.kind == RowKind::save)
        {
            if (row.state == "conflict" || row.state == "error")
                return kDanger;
            return tint_of(fsx::Kind::save);
        }
        if (row.kind == RowKind::conflict)
            return kDanger;
        return row.ok ? kGreen : kDanger;
    }

    std::string row_type_label(const Row &row) const
    {
        if (row.kind == RowKind::save)
            return row.ps5 ? "PS5" : "PS4";
        if (row.kind == RowKind::conflict)
            return lang::t("Conflit", "Conflict");
        return remote_type_label(row.raw_type);
    }

    std::string row_preview_label(const Row &row) const
    {
        if (row.kind == RowKind::save)
            return row.ps5 ? lang::t("SAUVEGARDE PS5", "PS5 SAVE")
                           : lang::t("SAUVEGARDE PS4", "PS4 SAVE");
        if (row.kind == RowKind::conflict)
            return lang::t("CONFLIT", "CONFLICT");
        return lang::t("DISTANT", "REMOTE");
    }

    void refresh_snapshot(bool reset_focus)
    {
        const std::string keep_key = focused_row() ? focused_row()->key : std::string();
        const bool had_selection = !selected_keys_.empty();
        if (!had_selection)
            selected_keys_.clear();
        ps5sync_ui_snapshot(&snap_);
        rows_.clear();
        total_save_bytes_ = 0;
        for (int i = 0; i < snap_.n_saves; ++i)
            total_save_bytes_ += snap_.saves[i].size;

        if (place_enum() == Place::saves)
        {
            for (int i = 0; i < snap_.n_saves; ++i)
            {
                const dash_save_t &s = snap_.saves[i];
                Row row;
                row.kind = RowKind::save;
                row.key = s.title_id;
                row.title = s.name[0] ? s.name : s.title_id;
                row.title_id = s.title_id;
                row.state = s.state;
                row.source = s.source;
                row.app_ver = s.app_ver;
                row.size = s.size;
                row.files = s.files;
                row.updated = s.updated_at;
                row.error = s.error;
                row.ps5 = std::strncmp(s.title_id, "PPSA", 4) == 0;
                row.selected = std::find(selected_keys_.begin(), selected_keys_.end(), row.key) !=
                               selected_keys_.end();
                rows_.push_back(std::move(row));
            }
        }
        else if (place_enum() == Place::conflicts)
        {
            for (int i = 0; i < snap_.n_conflicts; ++i)
            {
                const dash_conflict_t &c = snap_.conflict_list[i];
                Row row;
                row.kind = RowKind::conflict;
                row.key = std::string(c.title_id) + "|" + c.source;
                row.title = c.name[0] ? c.name : c.title_id;
                row.title_id = c.title_id;
                row.source = c.source;
                row.policy = c.policy;
                row.state = "conflict";
                row.ps5 = std::strncmp(c.title_id, "PPSA", 4) == 0;
                row.selected = std::find(selected_keys_.begin(), selected_keys_.end(), row.key) !=
                               selected_keys_.end();
                rows_.push_back(std::move(row));
            }
        }
        else
        {
            for (int i = 0; i < snap_.n_remotes; ++i)
            {
                const dash_remote_t &r = snap_.remotes[i];
                Row row;
                row.kind = RowKind::remote;
                row.key = r.name;
                row.title = r.name;
                row.raw_type = r.type;
                row.ok = r.ok != 0;
                row.state = row.ok ? "ok" : "remote_error";
                row.error = r.error;
                row.selected = std::find(selected_keys_.begin(), selected_keys_.end(), row.key) !=
                               selected_keys_.end();
                rows_.push_back(std::move(row));
            }
        }
        sort_rows(reset_focus ? std::string() : keep_key);
        if (reset_focus)
        {
            focus_ = 0;
            highlight_y_.snap(0.0f);
            scroll_.position.target = 0.0f;
            scroll_.position.value = 0.0f;
        }
        else
        {
            highlight_y_.snap(static_cast<float>(focus_));
        }
        if (rows_.empty())
            focus_ = 0;
        reveal_focus();

        const int saves = std::max(snap_.n_saves, 1);
        const int keep = std::max(snap_.retention, 1);
        gauge_target_ = std::clamp(static_cast<float>(snap_.versions_count) /
                                       static_cast<float>(saves * keep),
                                   0.05f, 1.0f);
        if (snap_.versions_count == 0)
            gauge_target_ = 0.0f;
        refresh_timer_ = 1.5f;
    }

    void sort_rows(const std::string &keep_key)
    {
        std::sort(rows_.begin(), rows_.end(),
                  [this](const Row &a, const Row &b)
                  {
                      if (sort_ == Sort::size && a.size != b.size)
                          return a.size > b.size;
                      if (sort_ == Sort::date && a.updated != b.updated)
                          return a.updated > b.updated;
                      if (sort_ == Sort::kind)
                      {
                          const std::string ta = row_type_label(a);
                          const std::string tb = row_type_label(b);
                          const int k = compare_names(ta, tb);
                          if (k != 0)
                              return k < 0;
                      }
                      const int names = compare_names(a.title, b.title);
                      return names != 0 ? names < 0 : a.title < b.title;
                  });
        if (!keep_key.empty())
        {
            for (std::size_t i = 0; i < rows_.size(); ++i)
            {
                if (rows_[i].key == keep_key)
                {
                    focus_ = static_cast<int>(i);
                    return;
                }
            }
        }
        focus_ = rows_.empty() ? 0
                               : std::clamp(focus_, 0, static_cast<int>(rows_.size()) - 1);
    }

    void reveal_focus()
    {
        if (rows_.empty())
        {
            scroll_.position.target = 0.0f;
            return;
        }
        const float start = static_cast<float>(focus_) * kRowH;
        scroll_.reveal(start, start + kRowH, kListH, kRowH,
                       static_cast<float>(rows_.size()) * kRowH);
    }

    // ---- entrées : liste --------------------------------------------------
    void refuse(app::Feedback &feedback, float dx, float dy)
    {
        feedback.rumble(0.25f, 0.05f);
        nudge_.trigger();
        nudge_x_ = dx;
        nudge_y_ = dy;
        feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.6f);
        feedback.play(audio::Cue::invalid, 1.0f, 0.0f, 0.7f);
    }

    void deny(app::Feedback &feedback)
    {
        feedback.rumble(0.25f, 0.05f);
        nudge_.trigger();
        nudge_x_ = 1.0f;
        nudge_y_ = 0.0f;
        feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.6f);
    }

    bool has_selection() const
    {
        for (const Row &row : rows_)
            if (row.selected)
                return true;
        return false;
    }

    void clear_selection(app::Feedback &feedback)
    {
        selected_keys_.clear();
        for (Row &row : rows_)
            row.selected = false;
        feedback.play(audio::Cue::undo);
    }

    void toggle_selected(app::Feedback &feedback)
    {
        Row *row = focused_row_mut();
        if (row == nullptr)
            return;
        row->selected = !row->selected;
        if (row->selected)
            selected_keys_.push_back(row->key);
        else
            selected_keys_.erase(
                std::remove(selected_keys_.begin(), selected_keys_.end(), row->key),
                selected_keys_.end());
        int count = 0;
        for (const Row &r : rows_)
            count += r.selected ? 1 : 0;
        feedback.play(audio::Cue::mark,
                      1.0f + 0.04f * static_cast<float>(std::min(count, 10)),
                      ui::pan_for_x(kListX + kIconX));
    }

    void cycle_sort(app::Feedback &feedback)
    {
        sort_ = static_cast<Sort>((static_cast<int>(sort_) + 1) % kSorts);
        const std::string keep = focused_row() ? focused_row()->key : std::string();
        sort_rows(keep);
        highlight_y_.snap(static_cast<float>(focus_));
        reveal_focus();
        scroll_.position.snap(scroll_.position.target);
        feedback.play(audio::Cue::tab, 1.0f + 0.05f * static_cast<float>(sort_),
                      ui::pan_for_x(kListX + 500.0f));
    }

    void step_focus(int delta, bool repeat, app::Feedback &feedback)
    {
        if (rows_.empty())
            return;
        const int next = focus_ + delta;
        if (next < 0 || next >= static_cast<int>(rows_.size()))
        {
            if (!repeat)
                refuse(feedback, 0.0f, delta > 0 ? 1.0f : -1.0f);
            return;
        }
        focus_ = next;
        feedback.play(audio::Cue::focus,
                      std::max(0.74f, 1.12f - 0.01f * static_cast<float>(next)),
                      ui::pan_for_x(kListX + kListW * 0.5f));
    }

    void update_list(const InputFrame &input, float dt, app::Feedback &feedback)
    {
#ifdef __PROSPERO__
        // Sur console : bords D-pad + propre minuterie de répétition.
        (void)nav_latched_;
        const bool press_up = input.is_pressed(Action::up);
        const bool press_down = input.is_pressed(Action::down);
        const bool held_up = input.is_held(Action::up);
        const bool held_down = input.is_held(Action::down);
        if (press_up || press_down)
        {
            step_focus(press_down ? 1 : -1, false, feedback);
            nav_repeat_left_ = 0.45f;
        }
        else if (held_up || held_down)
        {
            nav_repeat_left_ -= dt;
            if (nav_repeat_left_ <= 0.0f)
            {
                step_focus(held_down ? 1 : -1, true, feedback);
                nav_repeat_left_ = 0.12f;
            }
        }
        else
        {
            nav_repeat_left_ = 0.0f;
        }
        if (input.is_pressed(Action::left))
        {
            zone_ = Zone::rail;
            feedback.play(audio::Cue::focus, 1.0f, ui::pan_for_x(kRailX + kRailW * 0.5f));
        }
        else if (input.is_pressed(Action::right))
        {
            refuse(feedback, 1.0f, 0.0f);
        }
#else
        (void)dt;
        (void)nav_repeat_left_;
        if ((input.nav == Direction::up || input.nav == Direction::down) && !input.nav_from_stick)
        {
            const bool fresh = input.nav != nav_latched_ || input.nav_repeat;
            if (fresh)
            {
                step_focus(input.nav == Direction::down ? 1 : -1, input.nav_repeat, feedback);
                nav_latched_ = input.nav;
            }
        }
        else
        {
            nav_latched_ = Direction::none;
            if (input.nav == Direction::left && !input.nav_from_stick)
            {
                if (!input.nav_repeat)
                {
                    zone_ = Zone::rail;
                    feedback.play(audio::Cue::focus, 1.0f, ui::pan_for_x(kRailX + kRailW * 0.5f));
                }
            }
        }
#endif
        if (input.is_pressed(Action::confirm))
        {
            if (rows_.empty())
            {
                if (place_enum() == Place::remotes)
                    open_remotes(feedback, "");
                else
                    refuse(feedback, 1.0f, 0.0f);
            }
            else if (place_enum() == Place::remotes && focused_row() != nullptr &&
                     focused_row()->kind == RowKind::remote)
            {
                open_remotes(feedback, focused_row()->key);
            }
            else
            {
                open_menu(feedback);
            }
        }
        else if (input.is_pressed(Action::back))
        {
            if (has_selection())
                clear_selection(feedback);
            else
                zone_ = Zone::rail;
            feedback.play(audio::Cue::back);
        }
        else if (input.is_pressed(Action::menu))
        {
            open_menu(feedback);
        }
        else if (input.is_pressed(Action::west))
        {
            if (!rows_.empty())
                toggle_selected(feedback);
        }
        else if (input.is_pressed(Action::north))
        {
            cycle_sort(feedback);
        }
    }

    // ---- entrées : rail ---------------------------------------------------
    void update_rail(const InputFrame &input, app::Feedback &feedback)
    {
        const int current = static_cast<int>(place_);
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int next = current + (input.nav == Direction::down ? 1 : -1);
            if (next >= 0 && next < kPlaceCount)
            {
                if (next != current)
                {
                    place_ = static_cast<Place>(next);
                    selected_keys_.clear();
                    refresh_snapshot(true);
                    feedback.play(audio::Cue::focus,
                                  std::max(0.74f, 1.12f - 0.01f * static_cast<float>(next)),
                                  ui::pan_for_x(kRailX + kRailW * 0.5f));
                }
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, 0.0f, input.nav == Direction::down ? 1.0f : -1.0f);
            }
        }
        else if (input.nav == Direction::right)
        {
            zone_ = Zone::list;
            feedback.play(audio::Cue::focus, 1.0f, ui::pan_for_x(kListX + kListW * 0.5f));
        }
        else if (input.nav == Direction::left && !input.nav_repeat)
        {
            refuse(feedback, -1.0f, 0.0f);
        }
        if (input.is_pressed(Action::confirm))
        {
            zone_ = Zone::list;
            feedback.play(audio::Cue::open, 1.02f, ui::pan_for_x(kRailX + kRailW * 0.5f));
        }
        else if (input.is_pressed(Action::back))
        {
            zone_ = Zone::list;
            feedback.play(audio::Cue::back);
        }
        else if (input.is_pressed(Action::menu))
        {
            open_menu(feedback);
        }
        else if (input.is_pressed(Action::north))
        {
            cycle_sort(feedback);
        }
    }

    // ---- menu contextuel --------------------------------------------------
    Rect menu_rect() const
    {
        const float h = kMenuPad * 2 + kMenuHead + kMenuItemH * static_cast<float>(kMenuItems);
        const float y = std::clamp(menu_cy_ - kMenuPad - kMenuHead - kMenuItemH * 0.5f, 72.0f,
                                   968.0f - h);
        return {kListX + kListW - kMenuW - 8.0f, y, kMenuW, h};
    }

    bool title_selected() const
    {
        const Row *row = focused_row();
        return row != nullptr && !row->title_id.empty();
    }

    bool has_conflict_for_focus() const
    {
        const Row *row = focused_row();
        if (row == nullptr)
            return false;
        if (row->kind == RowKind::conflict)
            return true;
        for (int i = 0; i < snap_.n_conflicts; ++i)
        {
            if (std::strcmp(snap_.conflict_list[i].title_id, row->title_id.c_str()) == 0)
                return true;
        }
        return false;
    }

    bool menu_enabled(int item) const
    {
        switch (item)
        {
        case kSync:
        case kRemotes:
        case kGC:
        case kLanguage:
        case kAbout:
            return true;
        case kVersions:
        case kRestore:
        case kExport:
            return title_selected();
        case kResolve:
            return has_conflict_for_focus();
        default:
            return false;
        }
    }

    std::string menu_label(int item) const
    {
        switch (item)
        {
        case kSync:
            return lang::t("Synchroniser", "Sync now");
        case kVersions:
            return lang::t("Versions", "Versions");
        case kRestore:
            return lang::t("Restaurer", "Restore");
        case kExport:
            return lang::t("Exporter", "Export");
        case kRemotes:
            return lang::t("Configurer les distants", "Configure remotes");
        case kResolve:
            return lang::t("Résoudre", "Resolve");
        case kGC:
            return lang::t("Nettoyer", "Clean up");
        case kLanguage:
            return lang::french() ? "Passer en anglais" : "Switch to French";
        case kAbout:
            return lang::t("À propos", "About");
        default:
            return "";
        }
    }

    void open_menu(app::Feedback &feedback)
    {
        const Row *row = focused_row();
        if (row != nullptr)
            menu_title_ = row->title;
        else
            menu_title_ = place_name(place_enum());
        menu_item_ = 0;
        if (row == nullptr)
        {
            menu_cy_ = kListTop + kRowH * 0.5f;
            menu_item_ = kSync;
        }
        else
        {
            menu_cy_ = kListTop + (static_cast<float>(focus_) + 0.5f) * kRowH - scroll_.offset();
            if (row->kind == RowKind::conflict)
                menu_item_ = kResolve;
            else if (row->kind == RowKind::remote)
                menu_item_ = kSync;
        }
        menu_pos_.snap(static_cast<float>(menu_item_));
        layer_ = Layer::menu;
        feedback.play(audio::Cue::modal_open, 1.0f, ui::pan_for_x(menu_rect().cx()));
    }

    void close_layer(app::Feedback &feedback)
    {
        layer_ = Layer::none;
        feedback.play(audio::Cue::modal_close);
    }

    void update_menu(const InputFrame &input, app::Feedback &feedback)
    {
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int next = menu_item_ + (input.nav == Direction::down ? 1 : -1);
            if (next >= 0 && next < kMenuItems)
            {
                menu_item_ = next;
                feedback.play(audio::Cue::focus, 1.06f - 0.02f * static_cast<float>(next),
                              ui::pan_for_x(menu_rect().cx()));
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, 0.0f, input.nav == Direction::down ? 1.0f : -1.0f);
            }
        }
        if (input.is_pressed(Action::confirm))
        {
            if (!menu_enabled(menu_item_))
            {
                deny(feedback);
                return;
            }
            activate_menu(menu_item_, feedback);
        }
        else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
        {
            close_layer(feedback);
        }
    }

    void activate_menu(int item, app::Feedback &feedback)
    {
        const Row *row = focused_row();
        switch (item)
        {
        case kSync:
            ps5sync_ui_sync_now();
            layer_ = Layer::none;
            show_toast(lang::t("Synchronisation lancée", "Sync started"), kAccent);
            feedback.play(audio::Cue::launch);
            break;
        case kVersions:
            if (row != nullptr)
                open_versions(*row, feedback);
            break;
        case kRestore:
            if (row != nullptr)
            {
                open_confirm(ConfirmKind::restore_source, lang::t("Restaurer cette sauvegarde ?", "Restore this save?"),
                             row->title,
                             lang::t("La dernière version du dépôt sera écrite dans la sauvegarde locale.",
                                     "The latest repository version will be written to the local save."),
                             lang::t("Restaurer", "Restore"));
                layer_ = Layer::confirm;
                confirm_title_id_ = row->title_id;
                confirm_snapshot_.clear();
                feedback.play(audio::Cue::modal_open);
            }
            break;
        case kExport:
            if (row != nullptr)
            {
                open_confirm(ConfirmKind::restore_export, lang::t("Exporter cette sauvegarde ?", "Export this save?"),
                             row->title,
                             lang::t("Un dossier d'export sera créé dans le stockage de l'application.",
                                     "An export folder will be created in the application storage."),
                             lang::t("Exporter", "Export"));
                layer_ = Layer::confirm;
                confirm_title_id_ = row->title_id;
                confirm_snapshot_.clear();
                feedback.play(audio::Cue::modal_open);
            }
            break;
        case kRemotes:
            open_remotes(feedback, "");
            break;
        case kResolve:
            open_resolve(feedback);
            break;
        case kGC:
        {
            char body[160];
            std::snprintf(body, sizeof(body),
                          lang::t("Conserver les %d dernières versions par sauvegarde et nettoyer le dépôt local et distant.",
                                  "Keep the last %d versions per save and clean the local and remote repository."),
                          std::max(snap_.retention, 1));
            open_confirm(ConfirmKind::gc, lang::t("Nettoyer les anciennes versions ?", "Clean up old versions?"),
                         snap_.device_id, body, lang::t("Nettoyer", "Clean up"));
            layer_ = Layer::confirm;
            confirm_title_id_.clear();
            confirm_snapshot_.clear();
            feedback.play(audio::Cue::modal_open);
            break;
        }
        case kLanguage:
        {
            const std::string target = lang::toggle_target();
            context_.settings.language = target;
            i18n::current().select(target);
            context_.settings_changed = true;
            refresh_info();
            layer_ = Layer::none;
            show_toast(target == "en" ? "Language: English" : "Langue : Français", kGreen);
            feedback.play(audio::Cue::select);
            break;
        }
        case kAbout:
            about_time_ = 0.0f;
            layer_ = Layer::about;
            feedback.play(audio::Cue::modal_open);
            break;
        default:
            break;
        }
    }

    // ---- clavier à l'écran / configuration des distants -------------------
    void configure_prompt()
    {
        prompt_.style.theme = ui::default_theme();
        prompt_.style.width = 1000.0f;
        prompt_.style.done_label = lang::t("Valider", "Confirm");
        prompt_.style.cancel_label = lang::t("Annuler", "Cancel");
        prompt_.style.max_length = 240;
        prompt_.style.auto_capital = false;
        prompt_.style.trim = true;
        prompt_.style.empty_error = lang::t("Champ requis", "Required field");
        prompt_.keyboard.style.bindings = ui::KeyboardBindings::standard();
        prompt_.keyboard.style.space_label = lang::t("Espace", "Space");
        prompt_.keyboard.style.done_label = lang::t("Valider", "Confirm");
        prompt_.set_bounds({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight});
    }

    std::vector<int> remote_fields() const
    {
        if (std::strcmp(remote_draft_.kind, "folder") == 0)
            return {rName, rPath};
        if (std::strcmp(remote_draft_.kind, "ftp") == 0)
            return {rName, rUrl, rPort, rFtpMode, rUser, rPass, rPrefix};
        if (std::strcmp(remote_draft_.kind, "sftp") == 0)
            return {rName, rUrl, rPort, rUser, rPass, rPrefix};
        if (std::strcmp(remote_draft_.kind, "webdav") == 0)
            return {rName, rUrl, rUser, rPass, rPrefix};
        return {rName, rEndpoint, rBucket, rRegion, rAccess, rSecret, rPrefix, rPathStyle};
    }

    std::string remote_kind_label(const char *kind) const
    {
        if (std::strcmp(kind, "folder") == 0)
            return lang::t("Dossier", "Folder");
        if (std::strcmp(kind, "webdav") == 0)
            return "WebDAV";
        if (std::strcmp(kind, "ftp") == 0)
            return "FTP";
        if (std::strcmp(kind, "sftp") == 0)
            return "SFTP";
        return "S3";
    }

    const char *remote_field_label(int id) const
    {
        switch (id)
        {
        case rName:
            return lang::t("Nom", "Name");
        case rPath:
            return lang::t("Chemin", "Path");
        case rUrl:
            if (std::strcmp(remote_draft_.kind, "ftp") == 0 ||
                std::strcmp(remote_draft_.kind, "sftp") == 0)
                return lang::t("Serveur", "Server");
            return "URL";
        case rPort:
            return "Port";
        case rFtpMode:
            return lang::t("Mode", "Mode");
        case rUser:
            return lang::t("Utilisateur", "Username");
        case rPass:
            return lang::t("Mot de passe", "Password");
        case rPrefix:
            if (std::strcmp(remote_draft_.kind, "ftp") == 0 ||
                std::strcmp(remote_draft_.kind, "sftp") == 0)
                return lang::t("Répertoire", "Directory");
            return lang::t("Préfixe", "Prefix");
        case rEndpoint:
            return "Endpoint";
        case rBucket:
            return "Bucket";
        case rRegion:
            return lang::t("Région", "Region");
        case rAccess:
            return "Access key";
        case rSecret:
            return "Secret key";
        case rPathStyle:
            return "Path-style (1/0)";
        default:
            return "";
        }
    }

    const char *remote_field_hint(int id) const
    {
        switch (id)
        {
        case rName:
            return lang::t("ex. nas-salon", "e.g. home-nas");
        case rPath:
            return "/mnt/nas/ps5sync";
        case rUrl:
            if (std::strcmp(remote_draft_.kind, "ftp") == 0 ||
                std::strcmp(remote_draft_.kind, "sftp") == 0)
                return "192.168.1.10";
            return "http://192.168.1.10:8080/remote.php/dav/files/moi";
        case rPort:
            return std::strcmp(remote_draft_.kind, "ftp") == 0 ? "21" : "22";
        case rFtpMode:
            return "passif";
        case rUser:
            return "utilisateur";
        case rPass:
            return "mot de passe";
        case rPrefix:
            return "ps5sync";
        case rEndpoint:
            return "http://192.168.1.10:9000";
        case rBucket:
            return "ps5sync";
        case rRegion:
            return "us-east-1";
        case rAccess:
            return "ps5sync";
        case rSecret:
            return "secret";
        case rPathStyle:
            return "1";
        default:
            return "";
        }
    }

    std::string remote_field_value(int id) const
    {
        switch (id)
        {
        case rName:
            return remote_draft_.name;
        case rPath:
            return remote_draft_.path;
        case rUrl:
            return remote_draft_.url;
        case rPort:
        {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%d",
                          remote_draft_.port > 0
                              ? remote_draft_.port
                              : (std::strcmp(remote_draft_.kind, "ftp") == 0 ? 21 : 22));
            return buf;
        }
        case rFtpMode:
            return remote_draft_.ftp_active ? lang::t("Actif", "Active")
                                           : lang::t("Passif", "Passive");
        case rUser:
            return remote_draft_.username;
        case rPass:
            return remote_draft_.password;
        case rPrefix:
            return remote_draft_.prefix;
        case rEndpoint:
            return remote_draft_.endpoint;
        case rBucket:
            return remote_draft_.bucket;
        case rRegion:
            return remote_draft_.region;
        case rAccess:
            return remote_draft_.access_key;
        case rSecret:
            return remote_draft_.secret_key;
        case rPathStyle:
            return remote_draft_.path_style ? "1" : "0";
        default:
            return "";
        }
    }

    bool remote_field_set(int id, const std::string &value)
    {
        switch (id)
        {
        case rName:
            std::snprintf(remote_draft_.name, sizeof(remote_draft_.name), "%s", value.c_str());
            return true;
        case rPath:
            std::snprintf(remote_draft_.path, sizeof(remote_draft_.path), "%s", value.c_str());
            return true;
        case rUrl:
            std::snprintf(remote_draft_.url, sizeof(remote_draft_.url), "%s", value.c_str());
            return true;
        case rPort:
        {
            if (value.empty())
            {
                remote_draft_.port = 0;
                return true;
            }
            int port = 0;
            for (char c : value)
            {
                if (c < '0' || c > '9')
                    return false;
                port = port * 10 + (c - '0');
                if (port > 65535)
                    return false;
            }
            if (port <= 0)
                return false;
            remote_draft_.port = port;
            return true;
        }
        case rFtpMode:
            if (value == "actif" || value == "active" || value == "1" || value == "oui")
                remote_draft_.ftp_active = 1;
            else if (value == "passif" || value == "passive" || value == "0" || value == "non")
                remote_draft_.ftp_active = 0;
            else
                return false;
            return true;
        case rUser:
            std::snprintf(remote_draft_.username, sizeof(remote_draft_.username), "%s", value.c_str());
            return true;
        case rPass:
            std::snprintf(remote_draft_.password, sizeof(remote_draft_.password), "%s", value.c_str());
            return true;
        case rPrefix:
            std::snprintf(remote_draft_.prefix, sizeof(remote_draft_.prefix), "%s", value.c_str());
            return true;
        case rEndpoint:
            std::snprintf(remote_draft_.endpoint, sizeof(remote_draft_.endpoint), "%s", value.c_str());
            return true;
        case rBucket:
            std::snprintf(remote_draft_.bucket, sizeof(remote_draft_.bucket), "%s", value.c_str());
            return true;
        case rRegion:
            std::snprintf(remote_draft_.region, sizeof(remote_draft_.region), "%s", value.c_str());
            return true;
        case rAccess:
            std::snprintf(remote_draft_.access_key, sizeof(remote_draft_.access_key), "%s", value.c_str());
            return true;
        case rSecret:
            std::snprintf(remote_draft_.secret_key, sizeof(remote_draft_.secret_key), "%s", value.c_str());
            return true;
        case rPathStyle:
            if (value == "1" || value == "true" || value == "yes")
                remote_draft_.path_style = 1;
            else if (value == "0" || value == "false" || value == "no")
                remote_draft_.path_style = 0;
            else
                return false;
            return true;
        default:
            return false;
        }
    }

    void start_remote_field(int field_index, app::Feedback &feedback)
    {
        const std::vector<int> fields = remote_fields();
        if (field_index < 0 || field_index >= static_cast<int>(fields.size()))
            return;
        const int id = fields[static_cast<std::size_t>(field_index)];
        remote_edit_field_ = field_index;
        prompt_.style.password = id == rPass || id == rSecret;
        prompt_.style.allow_empty = true;
        prompt_.field.set_error("");
        prompt_.set_title(lang::t("Distant ", "Remote ") + remote_kind_label(remote_draft_.kind) +
                          " - " + remote_field_label(id));
        prompt_.field.set_placeholder(remote_field_hint(id));
        prompt_kind_ = PromptKind::remote_field;
        prompt_return_ = Layer::remotes;
        prompt_.open(feedback, remote_field_value(id));
        layer_ = Layer::prompt;
    }

    void update_prompt(const InputFrame &input, app::Feedback &feedback)
    {
        if (!prompt_.is_open())
        {
            layer_ = prompt_return_;
            prompt_return_ = Layer::none;
            return;
        }
        if (input.is_pressed(Action::page_prev))
        {
            prompt_.field.clear();
            feedback.play(audio::Cue::erase);
            return;
        }
        const ui::Event event = prompt_.handle(input, feedback);
        if (event == ui::Event::cancelled)
        {
            layer_ = prompt_return_;
            prompt_return_ = Layer::none;
            return;
        }
        if (event != ui::Event::activated)
            return;
        const std::string wanted = prompt_.text();
        const std::vector<int> fields = remote_fields();
        const int id = remote_edit_field_ >= 0 && remote_edit_field_ < static_cast<int>(fields.size())
                           ? fields[static_cast<std::size_t>(remote_edit_field_)]
                           : rName;
        if (prompt_kind_ == PromptKind::remote_field && !remote_field_set(id, wanted))
        {
            prompt_.field.set_error(id == rPathStyle ? lang::t("Valeur 0 ou 1 attendue", "Expected 0 or 1")
                                    : id == rPort ? lang::t("Port invalide (1 à 65535)", "Invalid port (1-65535)")
                                                  : lang::t("Champ invalide", "Invalid field"));
            prompt_.open(feedback, wanted);
            layer_ = prompt_return_;
            return;
        }
        layer_ = prompt_return_;
        prompt_return_ = Layer::none;
        feedback.play(audio::Cue::select);
    }

    void refresh_remotes_list()
    {
        remotes_.clear();
        bridge_remote_t list[CFG_MAX_REMOTES];
        int total = 0;
        const int n = ps5sync_ui_remote_list(list, CFG_MAX_REMOTES, &total);
        remotes_.assign(list, list + std::max(0, std::min(n, static_cast<int>(CFG_MAX_REMOTES))));
    }

    void open_remotes(app::Feedback &feedback, const std::string &focus_name)
    {
        refresh_remotes_list();
        remote_form_ = false;
        remote_focus_ = 0;
        if (!focus_name.empty())
        {
            for (std::size_t i = 0; i < remotes_.size(); ++i)
            {
                if (focus_name == remotes_[i].name)
                {
                    remote_focus_ = 5 + static_cast<int>(i);
                    break;
                }
            }
        }
        layer_ = Layer::remotes;
        feedback.play(audio::Cue::modal_open);
    }

    void open_remote_form(int kind_index, const bridge_remote_t *existing, app::Feedback &feedback)
    {
        std::memset(&remote_draft_, 0, sizeof(remote_draft_));
        if (existing != nullptr)
        {
            remote_draft_ = *existing;
            remote_original_name_ = existing->name;
        }
        else
        {
            const char *kind = kind_index == 0 ? "folder"
                             : kind_index == 1 ? "webdav"
                             : kind_index == 2 ? "s3"
                             : kind_index == 3 ? "ftp"
                                               : "sftp";
            std::snprintf(remote_draft_.kind, sizeof(remote_draft_.kind), "%s", kind);
            std::snprintf(remote_draft_.prefix, sizeof(remote_draft_.prefix), "ps5sync");
            std::snprintf(remote_draft_.region, sizeof(remote_draft_.region), "us-east-1");
            remote_draft_.port = kind_index == 3 ? 21 : (kind_index == 4 ? 22 : 0);
            remote_draft_.path_style = 1;
            remote_draft_.verify_tls = 1;
            remote_original_name_.clear();
        }
        remote_form_ = true;
        remote_field_focus_ = 0;
        feedback.play(audio::Cue::select);
    }

    int remote_field_count() const
    {
        return static_cast<int>(remote_fields().size());
    }

    void save_remote_form(app::Feedback &feedback)
    {
        char result[256] = "";
        if (ps5sync_ui_remote_save(&remote_draft_,
                                   remote_original_name_.empty() ? "" : remote_original_name_.c_str(),
                                   result, sizeof(result)) == 0)
        {
            char text[160];
            std::snprintf(text, sizeof(text), lang::t("Distant « %s » enregistré", "Remote “%s” saved"),
                          result);
            show_toast(text, kGreen);
            feedback.play(audio::Cue::complete);
            refresh_remotes_list();
            refresh_snapshot(false);
            remote_form_ = false;
            remote_focus_ = std::min(remote_focus_, std::max(0, 5 + static_cast<int>(remotes_.size()) - 1));
            layer_ = Layer::remotes;
        }
        else
        {
            show_toast(result[0] ? result : lang::t("Enregistrement impossible", "Save failed"), kDanger);
            feedback.play(audio::Cue::error, 1.0f, 0.0f, 0.7f);
        }
    }

    void delete_remote(const bridge_remote_t &remote, app::Feedback &feedback)
    {
        char result[128] = "";
        if (ps5sync_ui_remote_delete(remote.name, result, sizeof(result)) == 0)
        {
            char text[160];
            std::snprintf(text, sizeof(text), lang::t("Distant « %s » supprimé", "Remote “%s” deleted"),
                          remote.name);
            show_toast(text, kGreen);
            feedback.play(audio::Cue::erase, 0.95f);
            refresh_remotes_list();
            refresh_snapshot(false);
            const int max_focus = std::max(0, 5 + static_cast<int>(remotes_.size()) - 1);
            remote_focus_ = std::min(remote_focus_, max_focus);
        }
        else
        {
            show_toast(result[0] ? result : lang::t("Suppression impossible", "Delete failed"), kDanger);
            deny(feedback);
        }
    }

    void update_remotes(const InputFrame &input, app::Feedback &feedback)
    {
        if (remote_form_)
        {
            const int count = remote_field_count();
            if (input.nav == Direction::up || input.nav == Direction::down)
            {
                const int next = remote_field_focus_ + (input.nav == Direction::down ? 1 : -1);
                if (next >= 0 && next < count)
                {
                    remote_field_focus_ = next;
                    feedback.play(audio::Cue::focus,
                                  std::max(0.74f, 1.12f - 0.01f * static_cast<float>(next)),
                                  ui::pan_for_x(960.0f));
                }
                else if (!input.nav_repeat)
                {
                    refuse(feedback, 0.0f, input.nav == Direction::down ? 1.0f : -1.0f);
                }
            }
            if (input.is_pressed(Action::confirm))
            {
                const std::vector<int> fields = remote_fields();
                if (remote_field_focus_ >= 0 &&
                    remote_field_focus_ < static_cast<int>(fields.size()) &&
                    fields[static_cast<std::size_t>(remote_field_focus_)] == rFtpMode)
                {
                    remote_draft_.ftp_active = remote_draft_.ftp_active ? 0 : 1;
                    feedback.play(audio::Cue::toggle);
                }
                else
                {
                    start_remote_field(remote_field_focus_, feedback);
                }
            }
            else if (input.is_pressed(Action::west))
            {
                save_remote_form(feedback);
            }
            else if (input.is_pressed(Action::back))
            {
                remote_form_ = false;
                feedback.play(audio::Cue::back);
            }
            else if (input.is_pressed(Action::menu))
            {
                deny(feedback);
            }
            return;
        }
        const int count = 5 + static_cast<int>(remotes_.size());
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int next = remote_focus_ + (input.nav == Direction::down ? 1 : -1);
            if (next >= 0 && next < count)
            {
                remote_focus_ = next;
                feedback.play(audio::Cue::focus,
                              std::max(0.74f, 1.12f - 0.01f * static_cast<float>(next)),
                              ui::pan_for_x(960.0f));
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, 0.0f, input.nav == Direction::down ? 1.0f : -1.0f);
            }
        }
        if (input.is_pressed(Action::confirm))
        {
            if (remote_focus_ < 5)
                open_remote_form(remote_focus_, nullptr, feedback);
            else if (remote_focus_ - 5 < static_cast<int>(remotes_.size()))
                open_remote_form(-1, &remotes_[static_cast<std::size_t>(remote_focus_ - 5)], feedback);
        }
        else if (input.is_pressed(Action::north))
        {
            if (remote_focus_ >= 5 && remote_focus_ - 5 < static_cast<int>(remotes_.size()))
                open_remote_form(-1, &remotes_[static_cast<std::size_t>(remote_focus_ - 5)], feedback);
            else
                deny(feedback);
        }
        else if (input.is_pressed(Action::west))
        {
            if (remote_focus_ >= 5 && remote_focus_ - 5 < static_cast<int>(remotes_.size()))
                delete_remote(remotes_[static_cast<std::size_t>(remote_focus_ - 5)], feedback);
            else
                deny(feedback);
        }
        else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
        {
            layer_ = Layer::none;
            feedback.play(audio::Cue::modal_close);
        }
    }

    // ---- versions ---------------------------------------------------------
    void open_versions(const Row &row, app::Feedback &feedback)
    {
        versions_.clear();
        bridge_version_t list[64];
        int total = 0;
        const int n = ps5sync_ui_versions(row.title_id.c_str(), list, 64, &total);
        versions_.assign(list, list + std::max(0, std::min(n, 64)));
        versions_total_ = total;
        version_title_ = row.title;
        version_title_id_ = row.title_id;
        version_focus_ = 0;
        version_pos_.snap(0.0f);
        version_scroll_.position.target = 0.0f;
        version_scroll_.position.value = 0.0f;
        layer_ = Layer::versions;
        feedback.play(audio::Cue::modal_open);
    }

    void reveal_version()
    {
        if (versions_.empty())
        {
            version_scroll_.position.target = 0.0f;
            return;
        }
        const float start = static_cast<float>(version_focus_) * kVerRowH;
        version_scroll_.reveal(start, start + kVerRowH, kVerH, kVerRowH,
                               static_cast<float>(versions_.size()) * kVerRowH);
    }

    void update_versions(const InputFrame &input, app::Feedback &feedback)
    {
        char body[160];
        if (input.nav == Direction::up || input.nav == Direction::down)
        {
            const int next = version_focus_ + (input.nav == Direction::down ? 1 : -1);
            if (next >= 0 && next < static_cast<int>(versions_.size()))
            {
                version_focus_ = next;
                feedback.play(audio::Cue::focus, 1.06f - 0.02f * static_cast<float>(next));
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, 0.0f, input.nav == Direction::down ? 1.0f : -1.0f);
            }
        }
        if (input.is_pressed(Action::confirm))
        {
            if (versions_.empty())
            {
                deny(feedback);
                return;
            }
            const bridge_version_t &v = versions_[static_cast<std::size_t>(version_focus_)];
            std::snprintf(body, sizeof(body),
                          lang::t("La version du %s sera restaurée dans la sauvegarde locale.",
                                  "The version from %s will be restored into the local save."),
                          v.created_iso[0] ? v.created_iso : v.label);
            open_confirm(ConfirmKind::restore_source,
                         lang::t("Restaurer cette version ?", "Restore this version?"), version_title_, body,
                         lang::t("Restaurer", "Restore"));
            confirm_title_id_ = version_title_id_;
            confirm_snapshot_ = v.snapshot_id;
            layer_ = Layer::confirm;
            feedback.play(audio::Cue::modal_open);
        }
        else if (input.is_pressed(Action::north))
        {
            if (versions_.empty())
            {
                deny(feedback);
                return;
            }
            const bridge_version_t &v = versions_[static_cast<std::size_t>(version_focus_)];
            std::snprintf(body, sizeof(body),
                          lang::t("La version du %s sera exportée dans un dossier.",
                                  "The version from %s will be exported to a folder."),
                          v.created_iso[0] ? v.created_iso : v.label);
            open_confirm(ConfirmKind::restore_export,
                         lang::t("Exporter cette version ?", "Export this version?"), version_title_, body,
                         lang::t("Exporter", "Export"));
            confirm_title_id_ = version_title_id_;
            confirm_snapshot_ = v.snapshot_id;
            layer_ = Layer::confirm;
            feedback.play(audio::Cue::modal_open);
        }
        else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
        {
            close_layer(feedback);
        }
    }

    // ---- confirmation -----------------------------------------------------
    void open_confirm(ConfirmKind kind, std::string title, std::string name, std::string body,
                      std::string action_label)
    {
        confirm_kind_ = kind;
        confirm_title_ = std::move(title);
        confirm_name_ = std::move(name);
        confirm_body_ = std::move(body);
        confirm_action_label_ = std::move(action_label);
        confirm_choice_ = 0;
        confirm_pos_.snap(0.0f);
    }

    void run_confirm_action()
    {
        char result[512] = "";
        int rc = 0;
        switch (confirm_kind_)
        {
        case ConfirmKind::restore_source:
            rc = ps5sync_ui_restore(confirm_title_id_.c_str(), confirm_snapshot_.c_str(), "source", "",
                                    result, sizeof(result));
            show_toast(rc == 0 ? lang::t("Restauration terminée", "Restore complete")
                               : (result[0] ? std::string(result) : std::string(lang::t("Échec de la restauration", "Restore failed"))),
                      rc == 0 ? kGreen : kDanger);
            break;
        case ConfirmKind::restore_export:
            rc = ps5sync_ui_restore(confirm_title_id_.c_str(), confirm_snapshot_.c_str(), "export", "",
                                    result, sizeof(result));
            show_toast(rc == 0 ? lang::t("Export terminé", "Export complete")
                               : (result[0] ? std::string(result) : std::string(lang::t("Échec de l'export", "Export failed"))),
                      rc == 0 ? kGreen : kDanger);
            break;
        case ConfirmKind::gc:
            rc = ps5sync_ui_gc(std::max(snap_.retention, 1), 1, 1, result, sizeof(result));
            show_toast(rc == 0 ? lang::t("Nettoyage terminé", "Cleanup complete")
                               : (result[0] ? std::string(result) : std::string(lang::t("Échec du nettoyage", "Cleanup failed"))),
                      rc == 0 ? kGreen : kDanger);
            break;
        }
        refresh_snapshot(false);
    }

    void update_confirm(const InputFrame &input, app::Feedback &feedback)
    {
        if (input.nav == Direction::left || input.nav == Direction::right)
        {
            const int next = input.nav == Direction::right ? 1 : 0;
            if (next != confirm_choice_)
            {
                confirm_choice_ = next;
                feedback.play(audio::Cue::focus, 1.0f, next == 1 ? 0.12f : -0.12f);
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, next == 1 ? 1.0f : -1.0f, 0.0f);
            }
        }
        if (input.is_pressed(Action::confirm))
        {
            if (confirm_choice_ == 1)
            {
                const ConfirmKind kind = confirm_kind_;
                run_confirm_action();
                layer_ = Layer::none;
                if (kind == ConfirmKind::restore_source)
                    ps5sync_ui_sync_now();
                feedback.play(audio::Cue::select);
            }
            else
            {
                close_layer(feedback);
            }
        }
        else if (input.is_pressed(Action::back))
        {
            close_layer(feedback);
        }
    }

    // ---- résolution de conflit --------------------------------------------
    void open_resolve(app::Feedback &feedback)
    {
        const Row *row = focused_row();
        resolve_title_id_ = row ? row->title_id : "";
        resolve_title_ = row ? row->title : "";
        resolve_source_ = row ? row->source : "";
        resolve_policy_ = row ? row->policy : "";
        for (int i = 0; i < snap_.n_conflicts; ++i)
        {
            const dash_conflict_t &c = snap_.conflict_list[i];
            if (std::strcmp(c.title_id, resolve_title_id_.c_str()) == 0)
            {
                if (resolve_source_.empty())
                    resolve_source_ = c.source;
                resolve_policy_ = c.policy;
                break;
            }
        }
        resolve_choice_ = 0;
        resolve_pos_.snap(0.0f);
        layer_ = Layer::resolve;
        feedback.play(audio::Cue::modal_open);
    }

    void update_resolve(const InputFrame &input, app::Feedback &feedback)
    {
        if (input.nav == Direction::up || input.nav == Direction::down ||
            input.nav == Direction::left || input.nav == Direction::right)
        {
            const bool down = input.nav == Direction::down || input.nav == Direction::right;
            const int next = down ? 1 : 0;
            if (next != resolve_choice_)
            {
                resolve_choice_ = next;
                feedback.play(audio::Cue::focus, 1.0f, next == 1 ? 0.12f : -0.12f);
            }
            else if (!input.nav_repeat)
            {
                refuse(feedback, 0.0f, down ? 1.0f : -1.0f);
            }
        }
        if (input.is_pressed(Action::confirm))
        {
            char result[512] = "";
            const char *keep = resolve_choice_ == 0 ? "local" : "remote";
            ps5sync_ui_resolve(resolve_title_id_.c_str(), keep, resolve_source_.c_str(), result,
                               sizeof(result));
            layer_ = Layer::none;
            show_toast(resolve_choice_ == 0
                           ? lang::t("Sauvegarde locale conservée", "Local save kept")
                           : lang::t("Version distante conservée", "Remote version kept"),
                       kGreen);
            feedback.play(audio::Cue::complete);
            refresh_snapshot(false);
        }
        else if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
        {
            close_layer(feedback);
        }
    }

    // ---- à propos ---------------------------------------------------------
    void update_about(const InputFrame &input, float dt, app::Feedback &feedback)
    {
        if (input.is_pressed(Action::confirm) || input.is_pressed(Action::back) ||
            input.is_pressed(Action::menu))
        {
            close_layer(feedback);
            return;
        }
        about_time_ += context_.settings.reduced_motion ? dt * 0.35f : dt;
        const int scene = static_cast<int>(about_time_ / cracktro::kSceneTime) % cracktro::kSceneCount;
        if (input.is_pressed(Action::north) || input.is_pressed(Action::right))
        {
            about_time_ = static_cast<float>((scene + 1) % cracktro::kSceneCount) *
                              cracktro::kSceneTime + 0.05f;
            feedback.play(audio::Cue::tab, 1.0f, 0.2f);
        }
        else if (input.is_pressed(Action::left))
        {
            about_time_ = static_cast<float>((scene + cracktro::kSceneCount - 1) %
                                             cracktro::kSceneCount) *
                              cracktro::kSceneTime + 0.05f;
            feedback.play(audio::Cue::tab, 1.0f, -0.2f);
        }
    }

    // ---- animations -------------------------------------------------------
    void show_toast(std::string text, Color color)
    {
        toast_text_ = std::move(text);
        toast_color_ = color;
        toast_left_ = 3.6f;
    }

    float in(int index) const
    {
        return tween::stagger(age_, index, 0.05f, 0.45f);
    }

    float breath() const
    {
        return context_.settings.reduced_motion ? 0.5f : ui::breathe(clock_);
    }

    float arrow_x() const
    {
        const ui::FontRef &font = context_.fonts.semibold;
        switch (sort_)
        {
        case Sort::name:
            return kListX + kNameX + font.measure(lang::t("NOM", "NAME"), 15, 3.0f) + 14;
        case Sort::kind:
            return kListX + kKindX + font.measure("TYPE", 15, 3.0f) + 14;
        case Sort::size:
            return kListX + kSizeX - font.measure(lang::t("TAILLE", "SIZE"), 15, 3.0f) - 16;
        case Sort::date:
            return kListX + kDateX - font.measure("DATE", 15, 3.0f) - 16;
        }
        return kListX;
    }

    void advance(float dt)
    {
        const bool calm = context_.settings.reduced_motion;
        highlight_y_.target = static_cast<float>(focus_);
        highlight_y_.update(dt, calm ? 40.0f : 18.0f);
        reveal_focus();
        scroll_.update(dt, calm ? 40.0f : 15.0f);
        nudge_.update(dt, 9.0f);

        for (int i = 1; i < kLayers; ++i)
        {
            fx_[i].target = static_cast<int>(layer_) == i ? 1.0f : 0.0f;
            fx_[i].update(dt, calm ? 40.0f : 16.0f);
        }
        dim_.target = layer_ == Layer::none ? 0.0f : (layer_ == Layer::menu ? 0.5f : 1.0f);
        dim_.update(dt, calm ? 40.0f : 13.0f);
        menu_pos_.target = static_cast<float>(menu_item_);
        menu_pos_.update(dt, 24.0f);

        version_pos_.target = static_cast<float>(version_focus_);
        version_pos_.update(dt, 22.0f);
        if (!versions_.empty())
            reveal_version();
        version_scroll_.update(dt, 15.0f);
        confirm_pos_.target = static_cast<float>(confirm_choice_);
        confirm_pos_.update(dt, 22.0f);
        resolve_pos_.target = static_cast<float>(resolve_choice_);
        resolve_pos_.update(dt, 22.0f);

        int count = 0;
        std::uint64_t bytes = 0;
        for (const Row &row : rows_)
        {
            if (!row.selected)
                continue;
            ++count;
            bytes += row.size;
        }
        if (count > 0)
        {
            bar_count_ = count;
            bar_bytes_ = bytes;
        }
        bar_.target = count > 0 ? 1.0f : 0.0f;
        bar_.update(dt, calm ? 40.0f : 14.0f);

        if (toast_left_ > 0.0f)
            toast_left_ -= dt;
        toast_.target = toast_left_ > 0.0f ? 1.0f : 0.0f;
        toast_.update(dt, calm ? 40.0f : 13.0f);

        gauge_fx_.target = gauge_target_;
        gauge_fx_.update(dt, 5.0f);
        arrow_x_spring_.target = arrow_x();
        arrow_x_spring_.update(dt, calm ? 40.0f : 16.0f);
        prompt_.update(dt);
    }

    // ---- dessin : écran ---------------------------------------------------
    void draw_top(gfx::DrawList &list) const
    {
        const ui::Fonts &fonts = context_.fonts;
        char text[200];
        const float enter = in(0);
        list.push_opacity(enter);
        list.push_transform(1.0f, 0, 0, 0, -12.0f * (1.0f - enter));

        float x = kMargin;
        const float first_w = fit_text(list, fonts.regular, "PS5 Save Sync", kMargin, 108, 28.0f,
                                       kInk.with_alpha(0.7f), 300.0f);
        x += first_w;
        draw_chevron(list, x + 20, 97, 14, kInk.with_alpha(0.35f));
        fit_text(list, fonts.semibold, place_name(place_enum()), x + 40, 108, 30.0f, kInk, 360.0f);

        std::snprintf(text, sizeof(text), "%d %s · %s", static_cast<int>(rows_.size()),
                      place_item_word(place_enum(), static_cast<int>(rows_.size())),
                      sort_word(static_cast<int>(sort_)));
        ui::text(list, fonts.regular, text, kMargin, 144, 20, kInk.with_alpha(0.5f));
        list.pop_transform();
        list.pop_opacity();

        draw_gauge(list);
        list.rounded_rect({kMargin, 164, kRight - kMargin, 1}, 0, kWhite.with_alpha(0.09f * enter));
    }

    void draw_gauge(gfx::DrawList &list) const
    {
        const ui::Fonts &fonts = context_.fonts;
        char text[160];
        char size[32];
        const float enter = in(1);
        list.push_opacity(enter);
        const std::string heading = fonts.semibold.font->fit(ui::upper(place_name(place_enum())), 15, 220.0f);
        ui::text(list, fonts.semibold, heading, kPreviewX, 98, 15, kInk.with_alpha(0.55f),
                 gfx::Align::left, 1.5f);
        format_size(total_save_bytes_, size, sizeof(size));
        std::snprintf(text, sizeof(text), lang::t("%s suivis", "%s tracked"), size);
        ui::text(list, fonts.mono, text, kRight, 98, kMonoSize, kInk.with_alpha(0.9f),
                 gfx::Align::right);
        const Rect bar{kPreviewX, 116, kPreviewW, 10};
        list.rounded_rect(bar, 5, kWhite.with_alpha(0.08f));
        const float used = tween::clamp01(gauge_fx_.value);
        if (used > 0.001f)
        {
            const Rect part{bar.x, bar.y, std::max(6.0f, bar.w * used * enter), bar.h};
            list.glow(part, 3, 10, kAccent.with_alpha(0.35f));
            list.rounded_rect(part, 3, kAccent.with_alpha(0.9f));
        }
        list.circle(kPreviewX + 6, 144, 5, kAccent);
        if (snap_.last_sync > 0)
        {
            char when[48];
            format_datetime(snap_.last_sync, when, sizeof(when));
            std::snprintf(text, sizeof(text),
                          lang::t("Dernière synchro %s · %d versions", "Last sync %s · %d versions"),
                          when, snap_.versions_count);
        }
        else
        {
            std::snprintf(text, sizeof(text),
                          lang::t("Aucune synchro · %d versions", "No sync yet · %d versions"),
                          snap_.versions_count);
        }
        fit_text(list, fonts.regular, text, kPreviewX + 20, 151, 19, kInk.with_alpha(0.65f),
                 kPreviewW - 20.0f, gfx::Align::left);
        list.pop_opacity();
    }

    void draw_rail(gfx::DrawList &list) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const float enter = in(2);
        list.push_opacity(enter);
        list.push_transform(1.0f, 0, 0, -18.0f * (1.0f - enter), 0);
        ui::text(list, fonts.semibold, lang::t("EMPLACEMENTS", "PLACES"), kRailX + 14, kHeaderY, 15,
                 kInk.with_alpha(0.5f), gfx::Align::left, 3.0f);

        const float active = zone_ == Zone::rail && layer_ == Layer::none ? 1.0f : 0.0f;
        for (int i = 0; i < kPlaceCount && i < kRows; ++i)
        {
            const Rect r{kRailX, kListTop + static_cast<float>(i) * kRowH, kRailW, kRowH};
            const bool focused = zone_ == Zone::rail && layer_ == Layer::none && i == static_cast<int>(place_);
            const bool current = i == static_cast<int>(place_);
            const float cy = r.cy();
            if (focused)
            {
                Rect ring = r.inset(3);
                ring.x += ui::shake(nudge_.value, clock_, 10.0f) * nudge_x_;
                ring.y += ui::shake(nudge_.value, clock_, 6.0f) * nudge_y_;
                list.glow(ring, kRadius, 12, kAccent.with_alpha(0.16f + 0.08f * breath()));
                list.bordered_rect(ring, kRadius, kAccent.with_alpha(0.16f), 2, kAccent);
            }
            else if (current)
            {
                list.rounded_rect({r.x + 3, cy - 11, 3, 22}, 1.5f,
                                  kAccent.with_alpha(active > 0.5f ? 1.0f : 0.45f));
            }
            const Color tint = current || focused ? kAccent : kInk.with_alpha(0.6f);
            if (i == static_cast<int>(Place::remotes))
                draw_drive(list, false, r.x + 34, cy, 26, tint);
            else
                draw_icon(list, fsx::Kind::folder, r.x + 34, cy, 26, tint_of(fsx::Kind::folder));
            fit_text(list, current || focused ? fonts.semibold : fonts.regular, place_name(static_cast<Place>(i)),
                     r.x + 62, cy + kNameSize * 0.35f, kNameSize,
                     kInk.with_alpha(current || focused ? 1.0f : 0.72f), kRailW - 72);
        }
        list.pop_transform();
        list.pop_opacity();
        list.rounded_rect({kListX - 16, kListTop - 36, 1, kListH + 36}, 0,
                          kWhite.with_alpha(0.07f * enter));
    }

    void draw_list(gfx::DrawList &list) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const float enter = in(2);
        list.push_opacity(enter);
        const auto caption = [&](const char *label, float x, gfx::Align align, Sort sort)
        {
            const bool sorted = sort_ == sort;
            ui::text(list, fonts.semibold, label, kListX + x, kHeaderY, 15,
                     sorted ? kAccent : kInk.with_alpha(0.5f), align, 3.0f);
        };
        caption(lang::t("NOM", "NAME"), kNameX, gfx::Align::left, Sort::name);
        caption("TYPE", kKindX, gfx::Align::left, Sort::kind);
        caption(lang::t("TAILLE", "SIZE"), kSizeX, gfx::Align::right, Sort::size);
        caption("DATE", kDateX, gfx::Align::right, Sort::date);
        const bool descending = sort_ == Sort::size || sort_ == Sort::date;
        list.triangle({arrow_x_spring_.value - 5, kHeaderY - 13, 10, 10}, kAccent, 0.0f,
                      descending ? 3.1415927f : 0.0f);
        list.rounded_rect({kListX, kListTop - 1, kListW, 1}, 0, kWhite.with_alpha(0.09f));
        list.pop_opacity();

        list.push_clip({kListX - 10, kListTop, kListW + 20, kListH});
        if (rows_.empty())
        {
            const float cx = kListX + kListW * 0.5f;
            const float appear = in(4);
            list.push_opacity(appear);
            list.ring(cx, kListTop + 236, 84, 1.5f, kWhite.with_alpha(0.08f));
            list.push_opacity(0.55f);
            if (place_enum() == Place::remotes)
                draw_drive(list, false, cx, kListTop + 236, 76, kAccent);
            else
                draw_icon(list, fsx::Kind::save, cx, kListTop + 236, 76, tint_of(fsx::Kind::save));
            list.pop_opacity();
            const char *empty_title = lang::t("Aucune sauvegarde", "No saves");
            const char *empty_body = lang::t("Options pour lancer une synchronisation.", "Press Options to start a sync.");
            char hint[320];
            if (place_enum() == Place::conflicts)
            {
                empty_title = lang::t("Aucun conflit", "No conflicts");
                empty_body = lang::t("Toutes les sauvegardes sont à jour.", "All saves are up to date.");
            }
            else if (place_enum() == Place::remotes)
            {
                empty_title = lang::t("Aucun distant", "No remotes");
                empty_body = lang::t("Appuyez sur X ou Options pour ajouter un distant.", "Press X or Options to add a remote.");
            }
            ui::text(list, fonts.semibold, empty_title, cx, kListTop + 380, 28, kInk,
                     gfx::Align::center);
            if (place_enum() == Place::saves && snap_.last_error[0])
                empty_body = snap_.last_error;
            else if (place_enum() == Place::saves && snap_.last_log[0])
                empty_body = snap_.last_log;
            else if (place_enum() == Place::saves && snap_.diag[0])
                empty_body = snap_.diag;
            else if (place_enum() == Place::saves && snap_.saves_root[0])
            {
                std::snprintf(hint, sizeof(hint),
                              lang::t("Racine %s : aucun dossier CUSA/PPSA dans savedata ou savedata_prospero.",
                                      "Root %s: no CUSA/PPSA folder in savedata or savedata_prospero."),
                              snap_.saves_root);
                empty_body = hint;
            }
            fit_text(list, fonts.regular, empty_body, cx, kListTop + 420, 22,
                     kInk.with_alpha(0.55f), kListW - 80, gfx::Align::center);
            list.pop_opacity();
        }
        else
        {
            const float scroll = scroll_.offset();
            const int focus = std::clamp(focus_, 0, static_cast<int>(rows_.size()) - 1);
            Rect ring{kListX, kListTop + highlight_y_.value * kRowH - scroll, kListW, kRowH};
            if (zone_ == Zone::list && layer_ == Layer::none)
            {
                ring.x += ui::shake(nudge_.value, clock_, 10.0f) * nudge_x_;
                ring.y += ui::shake(nudge_.value, clock_, 6.0f) * nudge_y_;
            }
            ring = ring.inset(3);
            list.shadow({ring.x, ring.y + 6, ring.w, ring.h}, kRadius, 18,
                        Color::rgb(0x000000, 0.35f));
            list.glow(ring, kRadius, 12, kAccent.with_alpha(0.14f + 0.08f * breath()));
            list.bordered_rect(ring, kRadius,
                               gfx::mix(kWhite.with_alpha(0.05f), kAccent.with_alpha(0.17f), 1.0f),
                               2, kAccent);

            for (std::size_t i = 0; i < rows_.size(); ++i)
            {
                const Row &row = rows_[i];
                const float y = kListTop + static_cast<float>(i) * kRowH - scroll;
                if (y > kListTop + kListH || y + kRowH < kListTop)
                    continue;
                const float cy = y + kRowH * 0.5f;
                const bool focused = static_cast<int>(i) == focus;
                const float shift = row.selected ? kCheckShift : 0.0f;
                const Rect body{kListX + 3, y + 3, kListW - 6, kRowH - 6};
                if (row.selected)
                    list.rounded_rect(body, kRadius, kAccent.with_alpha(0.11f));
                if (!focused)
                    list.rounded_rect({kListX + 14, y + kRowH - 0.5f, kListW - 28, 1}, 0,
                                      kWhite.with_alpha(0.045f));
                if (row.selected)
                    draw_check(list, kListX + 24, cy, 11.0f, kAccent, kGraphite);
                const Color tint = row_tint(row);
                if (row.kind == RowKind::remote)
                    draw_drive(list, false, kListX + kIconX + shift, cy, 30, tint);
                else
                    draw_icon(list, icon_kind(row), kListX + kIconX + shift, cy, 30, tint);
                const float strength = focused ? 1.0f : 0.86f;
                fit_text(list, fonts.regular, row.title, kListX + kNameX + shift,
                         cy + kNameSize * 0.35f, kNameSize,
                         gfx::mix(kInk, kAccent, row.selected ? 0.35f : 0.0f)
                             .with_alpha(strength),
                         kNameW - shift - 12.0f);
                fit_text(list, fonts.regular, row_type_label(row), kListX + kKindX, cy + 7, 20,
                         kInk.with_alpha(0.5f * strength), 180.0f);
                char value[48];
                if (row.kind == RowKind::save)
                    format_size(row.size, value, sizeof(value));
                else
                    std::snprintf(value, sizeof(value), "—");
                ui::text(list, fonts.mono, value, kListX + kSizeX, cy + 7, kMonoSize,
                         kInk.with_alpha((row.kind == RowKind::save ? 0.86f : 0.35f) * strength),
                         gfx::Align::right);
                if (row.updated > 0)
                    format_date(row.updated, value, sizeof(value));
                else
                    std::snprintf(value, sizeof(value), "—");
                ui::text(list, fonts.mono, value, kListX + kDateX, cy + 7, kMonoSize,
                         kInk.with_alpha((row.updated > 0 ? 0.62f : 0.3f) * strength),
                         gfx::Align::right);
            }
        }
        list.pop_clip();

        const float content = static_cast<float>(rows_.size()) * kRowH;
        if (content > kListH)
        {
            const Rect track{kListX + kListW + 6, kListTop + 4, 3, kListH - 8};
            const float size = std::max(40.0f, track.h * kListH / content);
            const float at = scroll_.offset() / (content - kListH);
            list.rounded_rect(track, 1.5f, kWhite.with_alpha(0.07f * enter));
            list.rounded_rect({track.x, track.y + (track.h - size) * tween::clamp01(at), 3, size},
                              1.5f, kInk.with_alpha(0.4f * enter));
        }
    }

    void draw_art(gfx::DrawList &list, const Row &row, const Rect &r) const
    {
        const Color tint = row_tint(row);
        list.gradient_rect(r, 14, tint.with_alpha(0.12f), tint.with_alpha(0.03f));
        if (row.kind == RowKind::remote)
            draw_drive(list, false, r.cx(), r.cy(), std::min(120.0f, r.h * 0.5f), tint);
        else
            draw_icon(list, icon_kind(row), r.cx(), r.cy(), std::min(120.0f, r.h * 0.5f), tint);
        list.bordered_rect(r, 14, kClear, 1.5f, kWhite.with_alpha(0.12f));
    }

    void draw_preview_item(gfx::DrawList &list, const Row &row, float alpha) const
    {
        if (alpha <= 0.01f)
            return;
        const ui::Fonts &fonts = context_.fonts;
        const float x = kPreviewX;
        char value[128];
        list.push_opacity(alpha);
        const Rect art{x, kListTop - 36, kPreviewW, 261};
        draw_art(list, row, art);
        ui::text(list, fonts.semibold, row_preview_label(row), x, 488, 15, row_tint(row),
                 gfx::Align::left, 3.0f);
        const float after =
            ui::paragraph(list, fonts.semibold, row.title, x, 528, 28, kPreviewW, 36, kInk, 2);
        float y = after - 20.0f;
        const float w = kPreviewW;
        const auto fact = [&](const char *label, const std::string &text, const ui::FontRef &font,
                              Color color)
        {
            ui::text(list, fonts.regular, label, x, y + 30, 20, kInk.with_alpha(0.5f));
            fit_text(list, font, text, x + w, y + 30, kMonoSize, color, w - 120,
                     gfx::Align::right);
            list.rounded_rect({x, y + 45.5f, w, 1}, 0, kWhite.with_alpha(0.07f));
            y += 46.0f;
        };
        const Color ink = kInk.with_alpha(0.92f);
        if (row.kind == RowKind::save)
        {
            format_size(row.size, value, sizeof(value));
            fact(lang::t("Taille", "Size"), value, fonts.mono, ink);
            std::snprintf(value, sizeof(value), lang::t("%d fichiers", "%d files"), row.files);
            fact(lang::t("Fichiers", "Files"), value, fonts.mono, ink);
            fact(lang::t("État", "State"), state_label(row.state), fonts.regular,
                 state_color(row.state));
            if (row.error[0])
            {
                ui::text(list, fonts.regular, lang::t("Détail", "Detail"), x, y + 30, 20,
                         kInk.with_alpha(0.5f));
                fit_text(list, fonts.regular, row.error, x + w, y + 30, 18, kDanger, w - 70,
                         gfx::Align::right);
                list.rounded_rect({x, y + 45.5f, w, 1}, 0, kWhite.with_alpha(0.07f));
                y += 46.0f;
            }
            fact(lang::t("Source", "Source"), row.source[0] ? row.source : "—", fonts.regular, ink);
            format_datetime(row.updated, value, sizeof(value));
            fact(lang::t("Modifié", "Modified"), value, fonts.mono, ink);
        }
        else if (row.kind == RowKind::conflict)
        {
            fact(lang::t("État", "State"), lang::t("Conflit non résolu", "Unresolved conflict"),
                 fonts.regular, kDanger);
            fact(lang::t("Politique", "Policy"), row.policy[0] ? row.policy : "—", fonts.mono, ink);
            fact(lang::t("Source", "Source"), row.source[0] ? row.source : "—", fonts.regular, ink);
            fact(lang::t("Titre", "Title ID"), row.title_id, fonts.mono, ink);
            fact(lang::t("Version", "Version"), row.app_ver[0] ? row.app_ver : "—", fonts.mono, ink);
        }
        else
        {
            fact("Type", remote_type_label(row.raw_type), fonts.regular, ink);
            fact(lang::t("État", "State"), state_label(row.state), fonts.regular,
                 state_color(row.state));
            fact(lang::t("Erreur", "Error"), row.error[0] ? row.error : lang::t("Aucune", "None"),
                 fonts.regular, row.error[0] ? kDanger : kInk.with_alpha(0.55f));
            fact(lang::t("Appareil", "Device"), snap_.device_id[0] ? snap_.device_id : "—",
                 fonts.mono, ink);
        }
        list.pop_opacity();
    }

    void draw_preview(gfx::DrawList &list) const
    {
        const float enter = in(4);
        list.rounded_rect({kPreviewX - 16, kListTop - 36, 1, kListH + 36}, 0,
                          kWhite.with_alpha(0.07f * enter));
        list.push_opacity(enter);
        if (const Row *row = focused_row())
            draw_preview_item(list, *row, 1.0f);
        list.pop_opacity();
    }

    void draw_selection_bar(gfx::DrawList &list) const
    {
        const float t = bar_.value;
        if (t <= 0.01f)
            return;
        const ui::Fonts &fonts = context_.fonts;
        char text[64];
        char size[32];
        const Rect bar{kListX, kBarY + 90.0f * (1.0f - t), kListW, 60};
        list.push_opacity(tween::clamp01(t * 1.5f));
        list.shadow({bar.x, bar.y + 10, bar.w, bar.h}, 16, 26, Color::rgb(0x000000, 0.5f));
        list.rounded_rect(bar, 16, Color::rgb(0x202a38));
        list.bordered_rect(bar, 16, kClear, 1.5f, kAccent.with_alpha(0.55f));
        draw_check(list, bar.x + 34, bar.cy(), 13, kAccent, kGraphite);
        if (lang::french())
            std::snprintf(text, sizeof(text), "%d sélectionné%s", bar_count_, bar_count_ > 1 ? "s" : "");
        else
            std::snprintf(text, sizeof(text), "%d selected", bar_count_);
        float x = bar.x + 60;
        x += ui::text(list, fonts.semibold, text, x, bar.cy() + 9, 24, kInk);
        if (bar_bytes_ > 0)
        {
            list.rounded_rect({x + 16, bar.cy() - 11, 1, 22}, 0, kWhite.with_alpha(0.2f));
            format_size(bar_bytes_, size, sizeof(size));
            ui::text(list, fonts.mono, size, x + 34, bar.cy() + 8, 22, kInk.with_alpha(0.9f));
        }
        ui::HintLayout layout;
        layout.size = 32;
        layout.text_size = 22;
        layout.cy = bar.cy();
        layout.item_gap = 30;
        const ui::Hint hints[] = {{ui::Button::options, lang::t("Actions", "Actions")},
                                  {ui::Button::back, lang::t("Effacer", "Clear")}};
        ui::draw_hints(list, fonts, ui::GlyphStyle::dark(context_.settings.swap_confirm), hints, 2,
                       bar.x + bar.w - 24, true, layout);
        list.pop_opacity();
    }

    // ---- dessin : calques -------------------------------------------------
    void push_layer(gfx::DrawList &list, Layer layer, const Rect &panel) const
    {
        const float t = fx_[static_cast<int>(layer)].value;
        const bool calm = context_.settings.reduced_motion;
        list.push_opacity(tween::clamp01(t * 1.5f));
        list.push_transform(calm ? 1.0f : 0.95f + 0.05f * t, panel.cx(), panel.cy(), 0,
                            calm ? 0.0f : 16.0f * (1.0f - t));
    }

    static void pop_layer(gfx::DrawList &list)
    {
        list.pop_transform();
        list.pop_opacity();
    }

    float layer_nudge(Layer layer, bool horizontal) const
    {
        if (layer_ != layer)
            return 0.0f;
        return ui::shake(nudge_.value, clock_, horizontal ? 10.0f : 6.0f) *
               (horizontal ? nudge_x_ : nudge_y_);
    }

    void draw_menu(gfx::DrawList &list, std::uint32_t glass) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const Rect panel = menu_rect();
        const float t = fx_[static_cast<int>(Layer::menu)].value;
        const bool calm = context_.settings.reduced_motion;
        const float tip_y = std::clamp(menu_cy_, panel.y + 26, panel.y + panel.h - 26);
        list.push_opacity(tween::clamp01(t * 1.6f));
        list.push_transform(calm ? 1.0f : 0.9f + 0.1f * t, panel.x - 10, tip_y, 0, 0);
        glass_panel(list, glass, panel, 16);
        list.triangle({panel.x - 16, tip_y - 11, 22, 22}, Color::rgb(0x1e232b), 0.0f, -1.5708f);
        list.rounded_rect({panel.x - 1, tip_y - 10, 3, 20}, 0, Color::rgb(0x1e232b));
        list.line(panel.x - 15, tip_y, panel.x, tip_y - 10.5f, 1.5f, kWhite.with_alpha(0.16f));
        list.line(panel.x - 15, tip_y, panel.x, tip_y + 10.5f, 1.5f, kWhite.with_alpha(0.16f));

        const bool blocked = !menu_enabled(menu_item_);
        if (blocked)
            ui::text(list, fonts.regular, lang::t("Indisponible ici", "Not available here"), panel.x + 20,
                     panel.y + kMenuPad + 28, 20, kWarn);
        else
            fit_text(list, fonts.regular, menu_title_, panel.x + 20, panel.y + kMenuPad + 28, 20,
                     kInk.with_alpha(0.55f), kMenuW - 40);
        list.rounded_rect({panel.x + 12, panel.y + kMenuPad + kMenuHead - 6, panel.w - 24, 1}, 0,
                          kWhite.with_alpha(0.1f));

        const float top = panel.y + kMenuPad + kMenuHead;
        Rect ring{panel.x + 8, top + menu_pos_.value * kMenuItemH + 2, panel.w - 16,
                  kMenuItemH - 4};
        ring.x += layer_nudge(Layer::menu, true);
        ring.y += layer_nudge(Layer::menu, false);
        list.rounded_rect(ring, kRadius, blocked ? kWhite.with_alpha(0.1f) : kAccent);
        for (int i = 0; i < kMenuItems; ++i)
        {
            const float cy = top + (static_cast<float>(i) + 0.5f) * kMenuItemH;
            const bool focused = i == menu_item_;
            const bool enabled = menu_enabled(i);
            Color ink = i == kGC || i == kResolve ? kDanger : kInk;
            if (focused && enabled)
                ink = Color::rgb(0x0b1220);
            ui::text(list, focused ? fonts.semibold : fonts.regular, menu_label(i), panel.x + 24,
                     cy + 24 * 0.35f, 23, ink.with_alpha(enabled ? 1.0f : 0.32f));
        }
        list.pop_transform();
        list.pop_opacity();
    }

    void draw_versions(gfx::DrawList &list, std::uint32_t glass) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const Rect panel{560, 180, 800, 680};
        char text[160];
        char size[32];
        push_layer(list, Layer::versions, panel);
        glass_panel(list, glass, panel, kDialogRadius);
        ui::text(list, fonts.semibold, lang::t("VERSIONS", "VERSIONS"), panel.x + 40, panel.y + 54, 15,
                 kAccent, gfx::Align::left, 3.0f);
        fit_text(list, fonts.semibold, version_title_, panel.x + 40, panel.y + 94, 26, kInk, 520);
        std::snprintf(text, sizeof(text), "%d %s", versions_total_,
                      versions_total_ == 1 ? lang::t("version", "version")
                                           : lang::t("versions", "versions"));
        ui::text(list, fonts.mono, text, panel.x + panel.w - 40, panel.y + 94, kMonoSize,
                 kInk.with_alpha(0.6f), gfx::Align::right);
        fit_text(list, fonts.regular, version_title_id_, panel.x + 40, panel.y + 132, 21,
                 kInk.with_alpha(0.6f), panel.w - 80);
        const float top = panel.y + 154;
        list.rounded_rect({panel.x + 24, top - 1, panel.w - 48, 1}, 0, kWhite.with_alpha(0.1f));
        list.rounded_rect({panel.x + 24, top + kVerH, panel.w - 48, 1}, 0, kWhite.with_alpha(0.1f));

        list.push_clip({panel.x + 16, top, panel.w - 32, kVerH});
        if (versions_.empty())
        {
            ui::text(list, fonts.regular, lang::t("Aucune version dans le dépôt", "No version in repository"),
                     panel.x + panel.w * 0.5f, top + kVerH * 0.5f, 24, kInk.with_alpha(0.5f),
                     gfx::Align::center);
        }
        else
        {
            const float scroll = version_scroll_.offset();
            Rect ring{panel.x + 24, top + version_pos_.value * kVerRowH - scroll + 2, panel.w - 48,
                      kVerRowH - 4};
            ring.x += layer_nudge(Layer::versions, true);
            ring.y += layer_nudge(Layer::versions, false);
            list.bordered_rect(ring, kRadius, kAccent.with_alpha(0.16f), 2, kAccent);
            for (std::size_t i = 0; i < versions_.size(); ++i)
            {
                const float y = top + static_cast<float>(i) * kVerRowH - scroll;
                if (y > top + kVerH || y + kVerRowH < top)
                    continue;
                const bridge_version_t &v = versions_[i];
                const float cy = y + kVerRowH * 0.5f;
                const bool focused = static_cast<int>(i) == version_focus_;
                char when[32];
                if (std::strlen(v.created_iso) >= 16)
                    std::snprintf(when, sizeof(when), "%.10s %.5s", v.created_iso, v.created_iso + 11);
                else if (v.created_iso[0])
                    std::snprintf(when, sizeof(when), "%s", v.created_iso);
                else
                    std::snprintf(when, sizeof(when), "—");
                ui::text(list, fonts.mono, when, panel.x + 42, cy + kMonoSize * 0.35f, kMonoSize,
                         kInk.with_alpha(0.72f));
                std::string label = v.label[0] ? v.label : "auto";
                if (v.local_only)
                    label += lang::t(" · local", " · local");
                fit_text(list, focused ? fonts.semibold : fonts.regular, label, panel.x + 248,
                         cy + 24 * 0.35f, 23, kInk, 360);
                format_size(v.total_size, size, sizeof(size));
                ui::text(list, fonts.mono, size, panel.x + panel.w - 42, cy + kMonoSize * 0.35f,
                         kMonoSize, kInk.with_alpha(0.8f), gfx::Align::right);
            }
        }
        list.pop_clip();
        const float content = kVerRowH * static_cast<float>(versions_.size());
        if (content > kVerH)
        {
            const Rect track{panel.x + panel.w - 14, top + 4, 3, kVerH - 8};
            const float size_px = std::max(40.0f, track.h * kVerH / content);
            const float at = tween::clamp01(version_scroll_.offset() / (content - kVerH));
            list.rounded_rect(track, 1.5f, kWhite.with_alpha(0.07f));
            list.rounded_rect({track.x, track.y + (track.h - size_px) * at, 3, size_px}, 1.5f,
                              kInk.with_alpha(0.4f));
        }
        const float foot = top + kVerH + 46.0f;
        if (!versions_.empty())
        {
            const bridge_version_t &v = versions_[static_cast<std::size_t>(version_focus_)];
            std::snprintf(text, sizeof(text), "%d %s · %s", v.files,
                          lang::t("fichiers", "files"),
                          v.origin[0] ? v.origin : lang::t("origine inconnue", "unknown origin"));
            fit_text(list, fonts.regular, text, panel.x + 40, foot, 21, kInk.with_alpha(0.55f),
                     panel.w - 80);
        }
        pop_layer(list);
    }

    void draw_confirm(gfx::DrawList &list, std::uint32_t glass) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const Rect panel{580, 390, 760, 300};
        push_layer(list, Layer::confirm, panel);
        glass_panel(list, glass, panel, kDialogRadius);
        const float cx = panel.x + 78;
        const float cy = panel.y + 100;
        list.circle(cx, cy, 34, kDanger.with_alpha(0.14f));
        list.bordered_rect({cx - 12, cy - 9, 24, 26}, 4, kClear, 2.5f, kDanger);
        list.line(cx - 17, cy - 13, cx + 17, cy - 13, 2.5f, kDanger);
        list.line(cx - 5, cy - 18, cx + 5, cy - 18, 2.5f, kDanger);
        list.line(cx - 4, cy - 2, cx - 4, cy + 10, 2.0f, kDanger);
        list.line(cx + 4, cy - 2, cx + 4, cy + 10, 2.0f, kDanger);

        const float x = panel.x + 132;
        const float w = panel.w - 132 - 44;
        ui::text(list, fonts.semibold, confirm_title_, x, panel.y + 74, 30, kInk);
        fit_text(list, fonts.regular, confirm_name_, x, panel.y + 114, 24, kInk.with_alpha(0.9f), w);
        fit_text(list, fonts.regular, confirm_body_, x, panel.y + 150, 22, kInk.with_alpha(0.55f),
                 w);

        const float bw = (panel.w - 88 - 20) * 0.5f;
        const Rect left{panel.x + 44, panel.y + 196, bw, 60};
        const Rect right{left.x + bw + 20, left.y, bw, 60};
        const float at = confirm_pos_.value;
        Rect ring{left.x + (right.x - left.x) * at, left.y, bw, 60};
        ring.x += layer_nudge(Layer::confirm, true);
        const Color hot = gfx::mix(kAccent, kDanger, tween::clamp01(at));
        list.bordered_rect(left, kRadius + 4, kWhite.with_alpha(0.05f), 1.5f,
                           kWhite.with_alpha(0.16f));
        list.bordered_rect(right, kRadius + 4, kWhite.with_alpha(0.05f), 1.5f,
                           kWhite.with_alpha(0.16f));
        list.glow(ring, kRadius + 4, 14, hot.with_alpha(0.3f));
        list.rounded_rect(ring, kRadius + 4, hot);
        const Color dark = Color::rgb(0x0b1220);
        ui::text(list, fonts.semibold, lang::t("Annuler", "Cancel"), left.cx(), left.cy() + 9, 26,
                 confirm_choice_ == 0 ? dark : kInk, gfx::Align::center);
        ui::text(list, fonts.semibold, confirm_action_label_, right.cx(), right.cy() + 9, 26,
                 confirm_choice_ == 1 ? dark : kDanger, gfx::Align::center);
        pop_layer(list);
    }

    void draw_resolve(gfx::DrawList &list, std::uint32_t glass) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const Rect panel{560, 280, 800, 460};
        char text[200];
        push_layer(list, Layer::resolve, panel);
        glass_panel(list, glass, panel, kDialogRadius);
        ui::text(list, fonts.semibold, lang::t("RÉSOUDRE LE CONFLIT", "RESOLVE CONFLICT"),
                 panel.x + 40, panel.y + 54, 15, kAccent, gfx::Align::left, 3.0f);
        fit_text(list, fonts.semibold, resolve_title_, panel.x + 40, panel.y + 92, 28, kInk,
                 panel.w - 80);
        std::snprintf(text, sizeof(text), "%s · %s · %s", resolve_title_id_.c_str(),
                      resolve_source_.empty() ? "—" : resolve_source_.c_str(),
                      resolve_policy_.empty() ? "—" : resolve_policy_.c_str());
        fit_text(list, fonts.regular, text, panel.x + 40, panel.y + 126, 20, kInk.with_alpha(0.55f),
                 panel.w - 80);
        const int options = 2;
        const Rect list_rect{panel.x + 24, panel.y + 156, panel.w - 48, 2 * 72.0f};
        const float at = resolve_pos_.value;
        Rect ring{list_rect.x, list_rect.y + at * 72.0f + 3, list_rect.w, 66};
        ring.x += layer_nudge(Layer::resolve, true);
        list.bordered_rect(ring, kRadius, kAccent.with_alpha(0.16f), 2, kAccent);
        const char *labels[options] = {lang::t("Conserver la sauvegarde locale", "Keep the local save"),
                                       lang::t("Conserver la version distante", "Keep the remote version")};
        const char *details[options] = {
            lang::t("La version locale devient la nouvelle référence et sera envoyée aux distants.",
                    "The local version becomes the new reference and is pushed to remotes."),
            lang::t("La version distante écrase la sauvegarde locale.", "The remote version overwrites the local save.")};
        for (int i = 0; i < options; ++i)
        {
            const float cy = list_rect.y + static_cast<float>(i) * 72.0f + 36.0f;
            const bool focused = i == resolve_choice_;
            list.circle(panel.x + 54, cy, 10, focused ? kAccent : kInk.with_alpha(0.22f));
            if (!focused)
                list.circle(panel.x + 54, cy, 4, kGraphite);
            ui::text(list, focused ? fonts.semibold : fonts.regular, labels[i], panel.x + 82, cy - 3,
                     24, kInk);
            fit_text(list, fonts.regular, details[i], panel.x + 82, cy + 21, 18,
                     kInk.with_alpha(0.55f), panel.w - 140);
        }
        list.rounded_rect({panel.x + 24, list_rect.y + 156, panel.w - 48, 1}, 0,
                          kWhite.with_alpha(0.08f));
        pop_layer(list);
    }

    void draw_remotes(gfx::DrawList &list, std::uint32_t glass) const
    {
        const ui::Fonts &fonts = context_.fonts;
        if (remote_form_)
        {
            const std::vector<int> fields = remote_fields();
            const int n = static_cast<int>(fields.size());
            const float row_h = 70.0f;
            const float panel_h = 190.0f + row_h * static_cast<float>(n);
            const Rect panel{460, (1080.0f - panel_h) * 0.5f, 1000, panel_h};
            push_layer(list, Layer::remotes, panel);
            glass_panel(list, glass, panel, kDialogRadius);
            const float x = panel.x + 40;
            const float w = panel.w - 80;
            const std::string heading =
                (remote_original_name_.empty() ? lang::t("NOUVEAU DISTANT ", "NEW REMOTE ")
                                               : lang::t("MODIFIER LE DISTANT ", "EDIT REMOTE ")) +
                ui::upper(remote_kind_label(remote_draft_.kind));
            ui::text(list, fonts.semibold, heading, x, panel.y + 56, 15, kAccent,
                     gfx::Align::left, 3.0f);
            const char *subtitle = lang::t("Distant de sauvegarde enregistré sur la PS5.",
                                           "Save remote stored on the PS5.");
            if (std::strcmp(remote_draft_.kind, "folder") == 0)
                subtitle = lang::t("Dossier local, NAS ou USB monté accessible depuis la PS5.",
                                   "Local folder, mounted NAS or USB accessible from the PS5.");
            else if (std::strcmp(remote_draft_.kind, "webdav") == 0)
                subtitle = lang::t("Serveur WebDAV/Nextcloud (HTTP en app native 4.xx).",
                                   "WebDAV/Nextcloud server (HTTP in native 4.xx app).");
            else if (std::strcmp(remote_draft_.kind, "ftp") == 0)
                subtitle = lang::t("Serveur FTP (port 21 par défaut, mode passif).",
                                   "FTP server (port 21 by default, passive mode).");
            else if (std::strcmp(remote_draft_.kind, "sftp") == 0)
                subtitle = lang::t("Serveur SFTP/SSH (port 22 par défaut, mot de passe).",
                                   "SFTP/SSH server (port 22 by default, password auth).");
            else
                subtitle = lang::t("Compatible S3 : MinIO, Ceph, Backblaze, Scaleway…",
                                   "S3 compatible: MinIO, Ceph, Backblaze, Scaleway…");
            fit_text(list, fonts.regular, subtitle, x, panel.y + 94, 20, kInk.with_alpha(0.62f), w);
            list.rounded_rect({panel.x + 24, panel.y + 118, panel.w - 48, 1}, 0,
                              kWhite.with_alpha(0.1f));
            for (int i = 0; i < n; ++i)
            {
                const int id = fields[static_cast<std::size_t>(i)];
                const float y = panel.y + 140 + static_cast<float>(i) * row_h;
                const float cy = y + row_h * 0.5f;
                const bool focused = i == remote_field_focus_;
                ui::text(list, focused ? fonts.semibold : fonts.regular, remote_field_label(id), x,
                         cy + 7.0f, 21, kInk.with_alpha(focused ? 1.0f : 0.62f), gfx::Align::left);
                const Rect box{x + 290, y + 10, w - 290, 50};
                if (focused)
                {
                    Rect ring = box;
                    ring.x += layer_nudge(Layer::remotes, true);
                    ring.y += layer_nudge(Layer::remotes, false);
                    list.glow(ring, kRadius + 2, 12, kAccent.with_alpha(0.16f));
                    list.bordered_rect(ring, kRadius + 2, kAccent.with_alpha(0.14f), 2, kAccent);
                }
                else
                {
                    list.rounded_rect(box, kRadius + 2, kWhite.with_alpha(0.04f));
                    list.bordered_rect(box, kRadius + 2, kClear, 1.5f, kWhite.with_alpha(0.1f));
                }
                const std::string value = remote_field_value(id);
                const bool empty = value.empty();
                const bool secret = id == rPass || id == rSecret;
                const std::string shown = empty ? std::string(remote_field_hint(id))
                                                : (secret ? std::string("********") : value);
                const Color ink = empty ? kInk.with_alpha(0.34f)
                                        : kInk.with_alpha(focused ? 1.0f : 0.86f);
                fit_text(list, empty ? fonts.regular : fonts.mono, shown, box.x + 18,
                         box.cy() + 7.5f, 22, ink, box.w - 36);
            }
            fit_text(list, fonts.regular,
                     lang::t("Square enregistre · Confirmer modifie le champ · Croix annule.",
                             "Square saves · Confirm edits the field · Cross cancels."),
                     x, panel.y + panel.h - 32, 19, kInk.with_alpha(0.45f), w);
            pop_layer(list);
            return;
        }
        const Rect panel{460, 170, 1000, 580};
        push_layer(list, Layer::remotes, panel);
        glass_panel(list, glass, panel, kDialogRadius);
        const float x = panel.x + 40;
        const float w = panel.w - 80;
        ui::text(list, fonts.semibold, lang::t("DISTANTS DE SAUVEGARDE", "SAVE REMOTES"), x,
                 panel.y + 56, 15, kAccent, gfx::Align::left, 3.0f);
        fit_text(list, fonts.regular,
                 lang::t("Dossier, WebDAV, S3, FTP ou SFTP — synchronisez vos sauvegardes.",
                         "Folder, WebDAV, S3, FTP or SFTP — sync your saves."),
                 x, panel.y + 94, 21, kInk.with_alpha(0.65f), w);
        list.rounded_rect({panel.x + 24, panel.y + 124, panel.w - 48, 1}, 0,
                          kWhite.with_alpha(0.1f));
        const int total = 5 + static_cast<int>(remotes_.size());
        constexpr int kRemoteRows = 6;
        const int first =
            std::clamp(remote_focus_ - (kRemoteRows - 1), 0, std::max(0, total - kRemoteRows));
        const float row_h = 64.0f;
        const float top = panel.y + 140;
        for (int r = 0; r < kRemoteRows; ++r)
        {
            const int i = first + r;
            if (i >= total)
                break;
            const float y = top + static_cast<float>(r) * row_h;
            const bool focused = i == remote_focus_;
            const Rect row{panel.x + 24, y + 2, panel.w - 48, row_h - 6};
            if (focused)
            {
                Rect ring = row;
                ring.x += layer_nudge(Layer::remotes, true);
                ring.y += layer_nudge(Layer::remotes, false);
                list.glow(ring, kRadius + 2, 12, kAccent.with_alpha(0.14f));
                list.bordered_rect(ring, kRadius + 2, kAccent.with_alpha(0.12f), 2, kAccent);
            }
            else
            {
                list.rounded_rect(row, kRadius + 2, kWhite.with_alpha(0.03f));
            }
            const float cy = row.cy();
            const Color tint = focused ? kAccent : kInk.with_alpha(0.7f);
            if (i < 5)
                draw_icon(list, fsx::Kind::folder, panel.x + 62, cy, 30,
                          tint_of(fsx::Kind::folder));
            else
                draw_drive(list, false, panel.x + 62, cy, 30, tint);
            std::string title;
            std::string detail;
            if (i == 0)
            {
                title = lang::t("Nouveau distant dossier", "New folder remote");
                detail = lang::t("Dossier local, NAS ou USB monté", "Local folder, mounted NAS or USB");
            }
            else if (i == 1)
            {
                title = lang::t("Nouveau distant WebDAV", "New WebDAV remote");
                detail = lang::t("Nextcloud, ownCloud, serveur WebDAV", "Nextcloud, ownCloud, WebDAV server");
            }
            else if (i == 2)
            {
                title = lang::t("Nouveau distant S3", "New S3 remote");
                detail = lang::t("MinIO, Ceph, Backblaze, Scaleway…", "MinIO, Ceph, Backblaze, Scaleway…");
            }
            else if (i == 3)
            {
                title = lang::t("Nouveau distant FTP", "New FTP remote");
                detail = lang::t("Serveur FTP passif (port 21 ou personnalisé)", "Passive FTP server (port 21 or custom)");
            }
            else if (i == 4)
            {
                title = lang::t("Nouveau distant SFTP", "New SFTP remote");
                detail = lang::t("Serveur SFTP/SSH (port 22 ou personnalisé)", "SFTP/SSH server (port 22 or custom)");
            }
            else
            {
                const bridge_remote_t &remote = remotes_[static_cast<std::size_t>(i - 5)];
                title = remote.name;
                if (std::strcmp(remote.kind, "folder") == 0)
                    detail = remote.path;
                else if (std::strcmp(remote.kind, "webdav") == 0)
                    detail = "WebDAV · " + std::string(remote.url);
                else if (std::strcmp(remote.kind, "ftp") == 0)
                    detail = "FTP · " + std::string(remote.url);
                else if (std::strcmp(remote.kind, "sftp") == 0)
                    detail = "SFTP · " + std::string(remote.url);
                else
                    detail = "S3 · " + std::string(remote.endpoint) + " / " + std::string(remote.bucket);
            }
            fit_text(list, focused ? fonts.semibold : fonts.regular, title, panel.x + 98,
                     cy - 2.0f, 24, kInk.with_alpha(focused ? 1.0f : 0.86f), w - 60);
            fit_text(list, fonts.regular, detail, panel.x + 98, cy + 23.0f, 18,
                     kInk.with_alpha(0.5f), w - 60);
        }
        fit_text(list, fonts.regular,
                 lang::t("Les distants sont enregistrés dans /download0/ps5sync/config.ini.",
                         "Remotes are stored in /download0/ps5sync/config.ini."),
                 x, panel.y + panel.h - 30, 18, kInk.with_alpha(0.4f), w);
        pop_layer(list);
    }

    void draw_about(gfx::DrawList &list, std::uint32_t glass) const
    {
        (void)glass;
        const float t = fx_[static_cast<int>(Layer::about)].value;
        list.push_opacity(tween::clamp01(t * 1.6f));
        cracktro::draw(list, context_.fonts, about_time_, kRight - 320.0f);
        list.pop_opacity();
    }

    void draw_toast(gfx::DrawList &list) const
    {
        const float t = toast_.value;
        if (t <= 0.01f)
            return;
        const ui::Fonts &fonts = context_.fonts;
        const float w = std::min(660.0f, fonts.regular.measure(toast_text_, 24)) + 76.0f;
        const Rect pill{kMargin, 986 + 60.0f * (1.0f - t), w, 48};
        list.push_opacity(tween::clamp01(t * 1.5f));
        list.shadow({pill.x, pill.y + 8, pill.w, pill.h}, 24, 24, Color::rgb(0x000000, 0.5f));
        list.rounded_rect(pill, 24, Color::rgb(0x222a36));
        list.bordered_rect(pill, 24, kClear, 1.5f, toast_color_.with_alpha(0.6f));
        list.circle(pill.x + 28, pill.cy(), 6, toast_color_);
        fit_text(list, fonts.regular, toast_text_, pill.x + 48, pill.cy() + 8.5f, 24, kInk, 660);
        list.pop_opacity();
    }

    // Petit bandeau défilant en bas, même style que l'explorateur.
    void draw_ticker(gfx::DrawList &list, float right_edge) const
    {
        constexpr std::string_view kText =
            "ps5-save-sync - sauvegardes versionnees - dossier - nas - webdav - s3 - restauration selective -";
        const ui::FontRef &font = context_.fonts.mono;
        constexpr float kSize = 23.0f;
        constexpr float kTracking = 0.9f;
        const float left_edge = kMargin;
        const float room = right_edge - left_edge;
        if (room < 140.0f)
            return;
        float text_width = 0.0f;
        for (char c : kText)
        {
            const char one[2] = {c, '\0'};
            text_width += font.measure(one, kSize) + kTracking;
        }
        const float cycle = text_width + 150.0f;
        const float travel = std::fmod(clock_ * 78.0f, cycle);
        const Color purple = Color::rgb(0xb76cff);
        list.push_clip({left_edge, 958.0f, room, 96.0f});
        list.push_opacity(in(8));
        for (int copy = -1; copy <= 1; ++copy)
        {
            float x = right_edge - travel + static_cast<float>(copy) * cycle;
            if (x > right_edge || x + text_width < left_edge)
                continue;
            for (char c : kText)
            {
                const char one[2] = {c, '\0'};
                const float advance = font.measure(one, kSize) + kTracking;
                if (x + advance >= left_edge && x <= right_edge)
                {
                    const float phase = x * 0.022f + clock_ * 3.1f;
                    const float wave = std::sin(phase);
                    const float baseline = 1016.0f + wave * 8.0f;
                    const float tint = 0.5f + 0.5f * std::sin(x * 0.014f - clock_ * 2.2f);
                    ui::text(list, font, std::string_view(one, 1), x, baseline, kSize,
                             gfx::mix(kAccent, purple, tint).with_alpha(0.9f), gfx::Align::left,
                             kTracking);
                }
                x += advance;
            }
        }
        list.pop_opacity();
        list.pop_clip();
    }

    void draw_hints(gfx::DrawList &list) const
    {
        const ui::Fonts &fonts = context_.fonts;
        const ui::GlyphStyle style = ui::GlyphStyle::dark(context_.settings.swap_confirm);
        switch (layer_)
        {
        case Layer::none:
        {
            list.push_opacity(in(8) * (1.0f - tween::clamp01(dim_.value * 2.0f)));
            if (zone_ == Zone::rail)
            {
                const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Ouvrir", "Open")},
                                          {ui::Button::options, "Menu"},
                                          {ui::Button::back, lang::t("Retour", "Back")}};
                ui::draw_hints(list, fonts, style, hints, 3, kRight, true);
                draw_ticker(list, kRight - ui::measure_hints(fonts, hints, 3) - 26.0f);
            }
            else if (rows_.empty())
            {
                if (place_enum() == Place::remotes)
                {
                    const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Configurer", "Configure")},
                                              {ui::Button::options, "Menu"},
                                              {ui::Button::back, lang::t("Retour", "Back")}};
                    ui::draw_hints(list, fonts, style, hints, 3, kRight, true);
                    draw_ticker(list, kRight - ui::measure_hints(fonts, hints, 3) - 26.0f);
                }
                else
                {
                    const ui::Hint hints[] = {{ui::Button::options, "Menu"},
                                              {ui::Button::back, lang::t("Retour", "Back")},
                                              {ui::Button::dpad, lang::t("Lieux", "Places")}};
                    ui::draw_hints(list, fonts, style, hints, 3, kRight, true);
                    draw_ticker(list, kRight - ui::measure_hints(fonts, hints, 3) - 26.0f);
                }
            }
            else
            {
                const bool marking = bar_.target > 0.5f;
                const ui::Hint hints[] = {
                    {ui::Button::confirm, lang::t("Ouvrir", "Open")},
                    {ui::Button::back, marking ? lang::t("Effacer", "Clear") : lang::t("Lieux", "Places")},
                    {ui::Button::square, lang::t("Sélection", "Select")},
                    {ui::Button::triangle, sort_hint(static_cast<int>(sort_))},
                    {ui::Button::options, "Menu"},
                };
                ui::draw_hints(list, fonts, style, hints, 5, kRight, true);
                draw_ticker(list, kRight - ui::measure_hints(fonts, hints, 5) - 26.0f);
            }
            list.pop_opacity();
            break;
        }
        case Layer::menu:
        case Layer::confirm:
        case Layer::resolve:
        case Layer::about:
        {
            const ui::Hint hints[] = {{ui::Button::dpad, lang::t("Effet", "Effect")},
                                      {ui::Button::back, lang::t("Fermer", "Close")}};
            ui::draw_hints(list, fonts, style, hints, 2, kRight, true);
            break;
        }
        case Layer::versions:
        {
            const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Restaurer", "Restore")},
                                      {ui::Button::triangle, lang::t("Exporter", "Export")},
                                      {ui::Button::back, lang::t("Fermer", "Close")}};
            ui::draw_hints(list, fonts, style, hints, 3, kRight, true);
            break;
        }
        case Layer::remotes:
        {
            if (remote_form_)
            {
                const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Modifier", "Edit")},
                                          {ui::Button::square, lang::t("Enregistrer", "Save")},
                                          {ui::Button::back, lang::t("Annuler", "Cancel")}};
                ui::draw_hints(list, fonts, style, hints, 3, kRight, true);
            }
            else
            {
                const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Choisir", "Choose")},
                                          {ui::Button::triangle, lang::t("Modifier", "Edit")},
                                          {ui::Button::square, lang::t("Supprimer", "Delete")},
                                          {ui::Button::back, lang::t("Fermer", "Close")}};
                ui::draw_hints(list, fonts, style, hints, 4, kRight, true);
            }
            break;
        }
        case Layer::prompt:
        {
            const ui::Hint hints[] = {{ui::Button::confirm, lang::t("Valider", "Confirm")},
                                      {ui::Button::square, lang::t("Effacer", "Clear")},
                                      {ui::Button::triangle, lang::t("Espace", "Space")},
                                      {ui::Button::l1, lang::t("Tout effacer", "Clear all")},
                                      {ui::Button::back, lang::t("Annuler", "Cancel")}};
            ui::draw_hints(list, fonts, style, hints, 5, kRight, true);
            break;
        }
        }
    }

    // ---- état -------------------------------------------------------------
    app::Context &context_;
    app::ConceptInfo info_{};
    dashboard_snapshot_t snap_{};
    std::vector<Row> rows_;
    std::vector<std::string> selected_keys_;
    Place place_ = Place::saves;
    int focus_ = 0;
    Sort sort_ = Sort::name;
    Zone zone_ = Zone::list;
    std::uint64_t total_save_bytes_ = 0;
    float gauge_target_ = 0.0f;
    float refresh_timer_ = 0.0f;

    float age_ = 0.0f;
    float clock_ = 0.0f;
    float about_time_ = 0.0f;
    tween::Spring highlight_y_;
    Direction nav_latched_ = Direction::none;
    float nav_repeat_left_ = 0.0f;
    ui::Scroller scroll_;
    tween::Spring gauge_fx_;
    tween::Spring arrow_x_spring_;
    ui::Pulse nudge_;
    float nudge_x_ = 0.0f;
    float nudge_y_ = 0.0f;

    Layer layer_ = Layer::none;
    tween::Spring fx_[kLayers];
    tween::Spring dim_;

    int menu_item_ = 0;
    float menu_cy_ = 0.0f;
    std::string menu_title_;
    tween::Spring menu_pos_;

    std::vector<bridge_version_t> versions_;
    int versions_total_ = 0;
    int version_focus_ = 0;
    std::string version_title_;
    std::string version_title_id_;
    tween::Spring version_pos_;
    ui::Scroller version_scroll_;

    ConfirmKind confirm_kind_ = ConfirmKind::restore_source;
    std::string confirm_title_;
    std::string confirm_name_;
    std::string confirm_body_;
    std::string confirm_action_label_;
    std::string confirm_title_id_;
    std::string confirm_snapshot_;
    int confirm_choice_ = 0;
    tween::Spring confirm_pos_;

    std::string resolve_title_id_;
    std::string resolve_title_;
    std::string resolve_source_;
    std::string resolve_policy_;
    int resolve_choice_ = 0;
    tween::Spring resolve_pos_;

    ui::InputPrompt prompt_;
    PromptKind prompt_kind_ = PromptKind::none;
    Layer prompt_return_ = Layer::none;
    std::vector<bridge_remote_t> remotes_;
    bool remote_form_ = false;
    int remote_focus_ = 0;
    int remote_field_focus_ = 0;
    int remote_edit_field_ = 0;
    bridge_remote_t remote_draft_{};
    std::string remote_original_name_;

    int bar_count_ = 0;
    std::uint64_t bar_bytes_ = 0;
    tween::Spring bar_;

    std::string toast_text_;
    Color toast_color_ = kAccent;
    float toast_left_ = 0.0f;
    tween::Spring toast_;

    // Parcours de démonstration pour les captures hôte.
#ifndef __PROSPERO__
    static constexpr app::TourStep kTour[] = {
        {0.6f, 0, Direction::none, "saves"},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "menu"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::menu), Direction::none, nullptr},
        {0.15f, 0, Direction::down},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "versions"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, 0, Direction::left},
        {0.4f, 0, Direction::none, "places"},
        {0.15f, 0, Direction::down},
        {0.3f, 0, Direction::none, "conflicts"},
        {0.15f, 0, Direction::right},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "resolve"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, 0, Direction::left},
        {0.15f, 0, Direction::up},
        {0.15f, 0, Direction::right},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "confirm"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::menu), Direction::none, nullptr},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "remotes"},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "remote_form"},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "remote_prompt"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, 0, Direction::down},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.4f, 0, Direction::none, "remote_edit"},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::back), Direction::none, nullptr},
        {0.15f, action_bit(Action::menu), Direction::none, nullptr},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.1f, 0, Direction::down},
        {0.15f, action_bit(Action::confirm), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_00"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_01"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_02"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_03"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_04"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_05"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_06"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_07"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_08"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_09"},
        {0.15f, action_bit(Action::right), Direction::none, nullptr},
        {0.5f, 0, Direction::none, "about_10"},
    };
#endif
};

#ifndef __PROSPERO__
constexpr app::TourStep SaveSync::kTour[];
#endif

} // namespace

std::unique_ptr<app::Concept> make_savesync(app::Context &context)
{
    return std::make_unique<SaveSync>(context);
}

} // namespace hui::concepts
