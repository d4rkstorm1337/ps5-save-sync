// Dashboard TV natif PS5 de PS5 Save Sync — VideoOut + bitmap font (thread dedie).
#include "demo_renderer.hpp"
#include "frame_submission.hpp"
#include "version.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>

extern "C" {
#include "app.h"
#include "util.h"
}

namespace {
using ps5::demo::Canvas;
using ps5::demo::Color;

constexpr Color rgba(unsigned r, unsigned g, unsigned b, unsigned a = 255) noexcept
{
    return static_cast<Color>((a << 24) | (b << 16) | (g << 8) | r);
}

constexpr Color col_bg_top   = rgba(9, 14, 34);
constexpr Color col_bg_bot   = rgba(12, 7, 28);
constexpr Color col_panel_t  = rgba(18, 27, 55);
constexpr Color col_panel_b  = rgba(10, 16, 38);
constexpr Color col_panel_hi = rgba(28, 40, 78);
constexpr Color col_border   = rgba(54, 84, 138);
constexpr Color col_border_soft = rgba(38, 58, 100);
constexpr Color col_text     = rgba(232, 241, 255);
constexpr Color col_muted    = rgba(132, 156, 198);
constexpr Color col_dim      = rgba(84, 104, 146);
constexpr Color col_cyan     = rgba(72, 226, 255);
constexpr Color col_purple   = rgba(183, 108, 255);
constexpr Color col_green    = rgba(74, 222, 128);
constexpr Color col_amber    = rgba(251, 191, 36);
constexpr Color col_red      = rgba(248, 113, 113);
constexpr Color col_dark     = rgba(4, 8, 18);
constexpr Color col_shadow   = rgba(2, 5, 14);

app_t *g_app = nullptr;

void upper_to(const char *s, char *out, size_t out_size)
{
    size_t i = 0;
    if (!out_size) return;
    if (!s) { out[0] = '\0'; return; }
    for (; *s && i + 1 < out_size; ++s) {
        char c = *s;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (static_cast<unsigned char>(c) >= 0x80) c = '?';
        out[i++] = c;
    }
    out[i] = '\0';
}

unsigned text_width(const char *s, unsigned scale)
{
    return static_cast<unsigned>(strlen(s)) * 6u * scale;
}

unsigned fit_scale(const char *s, unsigned max_width, unsigned max_scale, unsigned min_scale = 2)
{
    unsigned scale = max_scale;
    while (scale > min_scale && text_width(s, scale) > max_width) --scale;
    return scale;
}

void text_shadow(Canvas &c, int x, int y, const char *s, unsigned scale, Color col, int offset = 2)
{
    if (offset > 0 && x >= 0 && y >= 0)
        c.text(static_cast<unsigned>(x + offset), static_cast<unsigned>(y + offset), s, scale, col_shadow);
    if (x >= 0 && y >= 0) c.text(static_cast<unsigned>(x), static_cast<unsigned>(y), s, scale, col);
}

void text_right(Canvas &c, int right_x, int y, const char *s, unsigned scale, Color col)
{
    const int w = static_cast<int>(text_width(s, scale));
    text_shadow(c, right_x - w, y, s, scale, col, 2);
}

void card(Canvas &c, int x, int y, int w, int h, Color border = col_border, int radius = 24)
{
    c.rounded_rect_gradient(x, y, w, h, radius, col_panel_t, col_panel_b, border, 2);
}

void format_size(uint64_t bytes, char *out, size_t outsz)
{
    static const char *units[] = { "O", "KO", "MO", "GO", "TO" };
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    if (u == 0) std::snprintf(out, outsz, "%llu O", static_cast<unsigned long long>(bytes));
    else std::snprintf(out, outsz, "%.1f %s", v, units[u]);
}

Color state_color(const char *st)
{
    if (std::strcmp(st, "synced") == 0) return col_green;
    if (std::strcmp(st, "conflict") == 0 || std::strcmp(st, "error") == 0) return col_red;
    if (std::strcmp(st, "pending") == 0) return col_amber;
    return col_dim;
}

const char *state_label(const char *st)
{
    if (std::strcmp(st, "synced") == 0) return "A JOUR";
    if (std::strcmp(st, "conflict") == 0) return "CONFLIT";
    if (std::strcmp(st, "pending") == 0) return "EN ATTENTE";
    if (std::strcmp(st, "error") == 0) return "ERREUR";
    return "INCONNU";
}

void draw_background(Canvas &c)
{
    c.vertical_gradient(0, 0, 1920, 1080, col_bg_top, col_bg_bot);
    c.soft_circle(1560, 130, 560, col_cyan, 22);
    c.soft_circle(220, 900, 600, col_purple, 30);
    c.soft_circle(1740, 1000, 460, col_purple, 20);
    for (unsigned y = 44; y < 1080; y += 64)
        for (unsigned x = 44; x < 1920; x += 64)
            c.blend_rect(static_cast<int>(x), static_cast<int>(y), 2, 2, col_cyan, 13);
    c.vertical_gradient(80, 32, 1760, 3, col_cyan, col_purple);
    c.vertical_gradient(80, 1048, 1760, 3, col_purple, col_cyan);
}

void draw_header(Canvas &c, const dashboard_snapshot_t &s)
{
    c.rounded_rect_gradient(80, 58, 84, 84, 22, rgba(30, 190, 235), rgba(140, 80, 255), col_cyan, 2);
    c.text(87, 79, "SS", 6, col_dark);
    c.text(190, 56, "PS5", 10, col_cyan);
    c.text(190 + 3 * 6 * 10 + 18, 56, "SAVE SYNC", 10, col_text);
    c.text(194, 142, "CLOUD LOCAL VERSIONNE POUR SAUVEGARDES PS4 / PS5 (CUSA / PPSA)", 3, col_muted);

    const bool online = s.web_ok != 0;
    const Color dot = online ? col_green : col_red;
    c.rounded_rect_gradient(1460, 62, 380, 54, 27, rgba(14, 45, 42), rgba(8, 26, 28),
                            online ? rgba(50, 160, 110) : rgba(160, 60, 60), 2);
    c.circle(1492, 89, 8, dot);
    c.circle(1492, 89, 3, rgba(220, 255, 235));
    c.text(1514, 78, online ? "WEB UI EN LIGNE" : "WEB UI HORS LIGNE", 4, dot);

    char fw[96];
    std::snprintf(fw, sizeof(fw), "FW 4.XX  V%s  %s", PS5SYNC_VERSION, s.device_id[0] ? s.device_id : "PS5");
    upper_to(fw, fw, sizeof(fw));
    const unsigned fw_w = text_width(fw, 3) + 34;
    const int fw_x = static_cast<int>(1840 - fw_w);
    c.rounded_rect_gradient(fw_x, 132, static_cast<int>(fw_w), 42, 21, rgba(26, 30, 66),
                            rgba(15, 18, 42), col_border, 2);
    c.text(static_cast<unsigned>(fw_x + 17), 146, fw, 3, col_muted);
}

void draw_sync_card(Canvas &c, const dashboard_snapshot_t &s)
{
    const int x = 80, y = 214, w = 860, h = 286;
    card(c, x, y, w, h);
    c.rounded_rect_gradient(x + 28, y + 24, 5, 44, 2, col_cyan, col_purple, col_cyan, 1);
    c.text(x + 48, y + 24, "DERNIERE SYNCHRONISATION", 3, col_muted);

    const bool ok = s.ok != 0 && s.errors == 0 && s.unresolved_conflicts == 0;
    const Color scol = (s.last_attempt == 0) ? col_dim : (ok ? col_green : (s.errors ? col_red : col_amber));
    const char *status = (s.last_attempt == 0) ? "EN ATTENTE..." : (ok ? "SYNCHRO OK" : (s.errors ? "ERREUR SYNCHRO" : "CONFLIT MANUEL"));
    text_shadow(c, x + 32, y + 74, status, 7, scol, 3);

    // date / heure
    char when[64] = "JAMAIS";
    if (s.last_sync > 0) {
        time_t t = static_cast<time_t>(s.last_sync);
        struct tm tm;
        std::memset(&tm, 0, sizeof(tm));
        struct tm *tmp = localtime(&t);
        if (tmp) tm = *tmp;
        std::snprintf(when, sizeof(when), "%02d/%02d %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
    }
    char right[96];
    std::snprintf(right, sizeof(right), "DERNIERE %s", when);
    text_right(c, x + w - 32, y + 92, right, 2, col_muted);

    const int box_y = y + 152;
    const int gap = 14;
    const int box_w = (w - 64 - gap * 3) / 4;
    const int box_h = 92;
    const char *labels[4] = { "PUSH", "PULL", "A JOUR", "CONFLITS" };
    char vals[4][32];
    std::snprintf(vals[0], sizeof(vals[0]), "%d", s.pushed);
    std::snprintf(vals[1], sizeof(vals[1]), "%d", s.pulled);
    std::snprintf(vals[2], sizeof(vals[2]), "%d", s.up_to_date);
    std::snprintf(vals[3], sizeof(vals[3]), "%d", s.unresolved_conflicts);
    const Color vcol[4] = { col_cyan, col_purple, col_green, s.unresolved_conflicts ? col_red : col_dim };
    for (int i = 0; i < 4; i++) {
        const int bx = x + 32 + i * (box_w + gap);
        c.rounded_rect_gradient(bx, box_y, box_w, box_h, 16, col_panel_hi, col_panel_b, col_border_soft, 1);
        c.text(static_cast<unsigned>(bx + 14), static_cast<unsigned>(box_y + 12), labels[i], 2, col_muted);
        c.text(static_cast<unsigned>(bx + 14), static_cast<unsigned>(box_y + 42), vals[i], 5, vcol[i]);
    }
    char foot[180];
    char pol[32];
    upper_to(s.policy, pol, sizeof(pol));
    std::snprintf(foot, sizeof(foot), "AUTO %dS  -  POLITIQUE %s  -  %d VERSION(S)", s.interval, pol, s.versions_count);
    c.text(x + 34, y + 254, foot, 2, col_dim);
    if (s.errors > 0 && s.last_error[0]) {
        char err[160];
        upper_to(s.last_error, err, sizeof(err));
        c.text(x + 34, y + 274, err, 2, col_red);
    }
}

void draw_web_card(Canvas &c, const dashboard_snapshot_t &s)
{
    const int x = 980, y = 214, w = 860, h = 286;
    card(c, x, y, w, h);
    c.rounded_rect_gradient(x + 28, y + 24, 5, 44, 2, col_green, col_cyan, col_green, 1);
    c.text(x + 48, y + 24, "DASHBOARD WEB & RESTAURATION", 3, col_muted);

    char url[96];
    std::snprintf(url, sizeof(url), "HTTP://IP-PS5:%d/", s.port);
    text_shadow(c, x + 32, y + 76, url, 6, col_green, 3);
    c.blend_rect(x + 32, y + 132, w - 64, 1, col_border, 120);

    c.circle(x + 42, y + 164, 4, col_cyan);
    c.text(x + 60, y + 150, "GET   /API/STATUS  /API/VERSIONS  /API/FILES", 2, col_text);
    c.circle(x + 42, y + 198, 4, col_purple);
    c.text(x + 60, y + 184, "POST  /API/SYNC  /API/RESTORE  /API/RESOLVE", 2, col_text);
    c.circle(x + 42, y + 232, 4, col_amber);
    c.text(x + 60, y + 218, "POST  /API/CONFIG  /API/GC  -  EXPORT & DOWNLOAD", 2, col_text);

    // resume des remotes
    char rem[220] = "AUCUN REMOTE - VERSIONING LOCAL SEUL";
    if (s.n_remotes > 0) {
        size_t used = 0;
        int okc = 0;
        for (int i = 0; i < s.n_remotes; i++) if (s.remotes[i].ok) okc++;
        used += static_cast<size_t>(std::snprintf(rem + used, sizeof(rem) - used, "REMOTES %d/%d OK  ", okc, s.n_remotes));
        for (int i = 0; i < s.n_remotes && used + 32 < sizeof(rem); i++) {
            char rn[48];
            upper_to(s.remotes[i].name, rn, sizeof(rn));
            used += static_cast<size_t>(std::snprintf(rem + used, sizeof(rem) - used, "%s%s:%s",
                     i ? "  " : "", rn, s.remotes[i].ok ? "OK" : "KO"));
        }
    }
    c.text(x + 32, y + 256, rem, 2, col_dim);

    c.text(x + w - 268, y + 76, "MEME WI-FI /", 2, col_muted);
    c.text(x + w - 268, y + 100, "MEME RESEAU LOCAL", 2, col_muted);
    char port[64];
    std::snprintf(port, sizeof(port), "PORT %d TCP", s.port);
    c.text(x + w - 268, y + 124, port, 2, col_cyan);
}

void draw_save_card(Canvas &c, int index, int x, int y, int w, int h, const dashboard_snapshot_t &s)
{
    const dash_save_t &g = s.saves[index];
    const Color sc = state_color(g.state);
    const Color border = sc == col_green ? rgba(45, 140, 105)
                       : sc == col_red ? rgba(150, 60, 70)
                       : sc == col_amber ? rgba(145, 110, 45) : col_border_soft;
    card(c, x, y, w, h, border, 20);

    char title[160];
    upper_to(g.name[0] ? g.name : g.title_id, title, sizeof(title));
    const unsigned tscale = fit_scale(title, static_cast<unsigned>(w - 190), 4, 2);
    text_shadow(c, x + 22, y + 20, title, tscale, col_text, 2);

    // pastille etat
    const char *st = state_label(g.state);
    const unsigned st_w = text_width(st, 2) + 30;
    const int st_x = x + w - 18 - static_cast<int>(st_w);
    c.rounded_rect_gradient(st_x, y + 16, static_cast<int>(st_w), 34, 17,
                            rgba(16, 24, 48), rgba(9, 14, 30), sc, 2);
    c.circle(st_x + 13, y + 33, 4, sc);
    c.text(static_cast<unsigned>(st_x + 24), y + 27, st, 2, sc);

    char id[64];
    std::snprintf(id, sizeof(id), "%s", g.title_id);
    if (g.app_ver[0]) {
        char v[32]; upper_to(g.app_ver, v, sizeof(v));
        size_t l = strlen(id);
        std::snprintf(id + l, sizeof(id) - l, "  V%s", v);
    }
    const Color idc = (strncmp(g.title_id, "CUSA", 4) == 0) ? rgba(249, 168, 212) : rgba(147, 197, 253);
    c.text(x + 22, y + 74, id, 2, idc);

    c.blend_rect(x + 22, y + 106, w - 44, 1, col_border, 100);
    char info[128], sz[32], src[64];
    format_size(g.size, sz, sizeof(sz));
    upper_to(g.source, src, sizeof(src));
    std::snprintf(info, sizeof(info), "%s  -  %d FICHIER(S)  -  %s", sz, g.files, src);
    c.text(x + 22, y + 122, info, 2, col_muted);
}

void draw_footer(Canvas &c, const dashboard_snapshot_t &s)
{
    const int x = 80, y = 948, w = 1760, h = 88;
    card(c, x, y, w, h, col_border_soft, 20);
    c.circle(x + 34, y + 24, 4, col_cyan);
    c.text(x + 50, y + 15, "CONFIG", 2, col_cyan);
    c.text(x + 30, y + 44, "/DOWNLOAD0/PS5SYNC/CONFIG.INI", 2, col_text);

    c.circle(x + 632, y + 24, 4, col_purple);
    c.text(x + 648, y + 15, "LOGS", 2, col_purple);
    c.text(x + 606, y + 44, "/DOWNLOAD0/PS5SYNC/PS5SYNC.LOG", 2, col_text);

    c.circle(x + 1180, y + 24, 4, col_green);
    c.text(x + 1196, y + 15, "A SAVOIR", 2, col_green);
    c.text(x + 1154, y + 42, "FERMER LE JEU AVANT RESTAURATION - WEB UI: FICHIERS & VERSIONS", 2, col_text);

    char left[128];
    std::snprintf(left, sizeof(left), "PS5 SAVE SYNC %s - APP NATIVE 4.XX - VERSIONING + CONFLITS", PS5SYNC_VERSION);
    upper_to(left, left, sizeof(left));
    c.text(80, 1050, left, 2, col_dim);
    if (s.n_conflicts > 0) {
        char warn[192];
        std::snprintf(warn, sizeof(warn), "CONFLIT: %s (%s) - RESOUDRE VIA WEB UI", s.conflict_list[0].title_id, s.conflict_list[0].source);
        upper_to(warn, warn, sizeof(warn));
        text_right(c, 1840, 1050, warn, 2, col_amber);
    } else {
        text_right(c, 1840, 1050, "DASHBOARD TEMPS REEL", 2, col_dim);
    }
}

void draw_scene(Canvas &c) noexcept
{
    static long last_draw = 0;
    static int redraw_left = 3;
    const long now = now_ms();
    if (now - last_draw >= 400) {
        last_draw = now;
        redraw_left = 2;
    }
    if (redraw_left <= 0) return;
    redraw_left--;

    dashboard_snapshot_t s;
    std::memset(&s, 0, sizeof(s));
    if (g_app) app_get_snapshot(g_app, &s);

    draw_background(c);
    draw_header(c, s);
    draw_sync_card(c, s);
    draw_web_card(c, s);

    // Section sauvegardes
    c.text(80, 526, "SAUVEGARDES DE LA CONSOLE", 3, col_muted);
    char count[128];
    if (s.n_conflicts > 0)
        std::snprintf(count, sizeof(count), "CONFLITS NON RESOLUS: %d / %d", s.unresolved_conflicts, s.conflicts);
    else
        std::snprintf(count, sizeof(count), "%d JEU(X) - %d VERSION(S) - %d LOCAL-ONLY",
                      s.n_saves, s.versions_count, s.local_only_count);
    upper_to(count, count, sizeof(count));
    text_right(c, 1840, 532, count, 2, s.n_conflicts > 0 ? col_red : col_dim);

    if (s.n_saves == 0) {
        card(c, 80, 570, 1760, 330, col_border_soft, 24);
        text_shadow(c, 510, 680, "AUCUNE SAUVEGARDE CUSA / PPSA DETECTEE", 5, col_muted, 2);
        c.text(510, 750, "LANCEZ UNE SYNCHRO DEPUIS LE WEB UI OU VERIFIEZ SAVES_ROOT", 2, col_dim);
        c.text(510, 786, "HTTP://IP-PS5:8096/", 3, col_green);
    } else {
        const int grid_x = 80, grid_y = 570, gap = 20;
        const int cols = 4, rows = 2;
        const int cw = (1760 - gap * (cols - 1)) / cols;
        const int ch = 174;
        for (int i = 0; i < s.n_saves && i < 8; i++) {
            const int col = i % cols, row = i / cols;
            if (row >= rows) break;
            draw_save_card(c, i, grid_x + col * (cw + gap), grid_y + row * (ch + gap), cw, ch, s);
        }
    }
    draw_footer(c, s);
}

void *dashboard_thread(void *)
{
    ps5::demo::run_frames(draw_scene, "PS5 Save Sync Dashboard");
    return nullptr;
}

} // namespace

extern "C" int dashboard_start(void *app_ptr)
{
    g_app = static_cast<app_t *>(app_ptr);
    pthread_t thread;
    if (pthread_create(&thread, nullptr, dashboard_thread, nullptr) != 0)
        return 0;
    pthread_detach(thread);
    return 1;
}
