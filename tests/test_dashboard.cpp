// Test hote du dashboard TV : stub Canvas + ASan pour verifier draw_scene.
#include "demo_renderer.hpp"
#include "frame_submission.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>

extern "C" {
#include "app.h"
#include "util.h"
}

static uint32_t g_pixels[1920 * 1080];
static int g_frames = 0;
static app_t g_fake_app;

void format_local_hhmm(long long epoch, char *out, size_t outsz) {
    (void)epoch;
    snprintf(out, outsz, "26/12 10:00");
}
int app_get_snapshot(app_t *app, dashboard_snapshot_t *out) {
    (void)app;
    *out = g_fake_app.snapshot;
    return 0;
}
long long now_ms(void) { return 1000; }

namespace ps5::demo {
void Canvas::clear(Color c) noexcept { (void)c; }
void Canvas::rectangle(unsigned x, unsigned y, unsigned w, unsigned h, Color c) noexcept { (void)x;(void)y;(void)w;(void)h;(void)c; }
void Canvas::circle(unsigned cx, unsigned cy, unsigned r, Color c) noexcept { (void)cx;(void)cy;(void)r;(void)c; }
void Canvas::triangle(unsigned cx, unsigned t, unsigned hw, unsigned h, Color c) noexcept { (void)cx;(void)t;(void)hw;(void)h;(void)c; }
void Canvas::text(unsigned x, unsigned y, std::string_view v, unsigned s, Color c) noexcept {
    // verifie que les coordonnees ne sont pas absurdes (depassement massif)
    if (x > 4096 || y > 4096) { fprintf(stderr, "BAD TEXT POS %u,%u len=%zu\n", x, y, v.size()); abort(); }
    (void)s;(void)c;
}
void Canvas::vertical_gradient(unsigned x, unsigned y, unsigned w, unsigned h, Color a, Color b) noexcept { (void)x;(void)y;(void)w;(void)h;(void)a;(void)b; }
void Canvas::blend_rect(int x, int y, int w, int h, Color c, unsigned a) noexcept { (void)x;(void)y;(void)w;(void)h;(void)c;(void)a; }
void Canvas::soft_circle(int cx, int cy, int r, Color c, unsigned a) noexcept { (void)cx;(void)cy;(void)r;(void)c;(void)a; }
void Canvas::rounded_rect_gradient(int x, int y, int w, int h, int r, Color a, Color b, Color br, int bw) noexcept { (void)x;(void)y;(void)w;(void)h;(void)r;(void)a;(void)b;(void)br;(void)bw; }
bool Canvas::save_ppm(const char *) const noexcept { return false; }
void read_asset_text(const char *, std::span<char>, std::string_view) noexcept {}
namespace detail {
[[noreturn]] void present(DrawScene draw, std::string_view, bool) noexcept {
    Canvas c(g_pixels);
    draw(c);
    g_frames++;
    syscall(SYS_exit, 0);
}
}
[[noreturn]] void run(DrawScene draw, std::string_view msg) noexcept { detail::present(draw, msg, false); }
[[noreturn]] void run_frames(DrawScene draw, std::string_view msg) noexcept { detail::present(draw, msg, true); }
}

extern "C" int dashboard_start(void *app_ptr);

static void render_case(void) {
    int before = g_frames;
    if (!dashboard_start(&g_fake_app)) { fprintf(stderr, "dashboard_start failed\n"); abort(); }
    for (int i = 0; i < 100 && g_frames == before; i++) usleep(10000);
    if (g_frames == before) { fprintf(stderr, "dashboard frame not rendered\n"); abort(); }
}

int main() {
    memset(&g_fake_app, 0, sizeof(g_fake_app));
    dashboard_snapshot_t &s = g_fake_app.snapshot;
    // cas 1 : vide, web ok
    s.ok = 1; s.web_ok = 1; s.http_ready = 0; s.port = 8096; s.interval = 300; s.retention = 30;
    snprintf(s.device_id, sizeof(s.device_id), "ps5");
    snprintf(s.policy, sizeof(s.policy), "keep-both");
    s.last_sync = 1798276000; s.last_attempt = 1798276000;
    render_case();

    // cas 2 : complet, conflits, 8 saves, 4 remotes, noms longs
    s.ok = 0; s.errors = 2; s.warnings = 3; s.pushed = 12; s.pulled = 4; s.up_to_date = 7;
    s.conflicts = 3; s.unresolved_conflicts = 2; s.versions_count = 123; s.local_only_count = 5;
    snprintf(s.last_error, sizeof(s.last_error), "remote nextcloud injoignable : HTTP 401 sur un message tres long pour verifier la troncature du bandeau erreur %s", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX");
    s.n_saves = 8;
    for (int i = 0; i < 8; i++) {
        dash_save_t &d = s.saves[i];
        snprintf(d.title_id, sizeof(d.title_id), i % 2 ? "PPSA01234" : "CUSA54321");
        snprintf(d.name, sizeof(d.name), "UN JEU AU NOM TRES LONG POUR TESTER LA TRONCATURE %d AVEC DES CARACTERES SPECIAUX", i);
        snprintf(d.app_ver, sizeof(d.app_ver), "01.23");
        snprintf(d.source, sizeof(d.source), "ps5-1000000001");
        snprintf(d.state, sizeof(d.state), i == 0 ? "conflict" : (i == 1 ? "pending" : (i == 2 ? "error" : "synced")));
        d.size = 987654321ULL; d.files = 42;
    }
    s.n_remotes = 4;
    for (int i = 0; i < 4; i++) {
        snprintf(s.remotes[i].name, sizeof(s.remotes[i].name), "REMOTE-TRES-LONG-NOM-%d", i);
        snprintf(s.remotes[i].type, sizeof(s.remotes[i].type), "webdav");
        s.remotes[i].ok = i % 2;
        snprintf(s.remotes[i].error, sizeof(s.remotes[i].error), "erreur %d", i);
    }
    s.n_conflicts = 2;
    for (int i = 0; i < 2; i++) {
        snprintf(s.conflict_list[i].title_id, sizeof(s.conflict_list[i].title_id), "PPSA01234");
        snprintf(s.conflict_list[i].name, sizeof(s.conflict_list[i].name), "JEU CONFLIT %d", i);
        snprintf(s.conflict_list[i].source, sizeof(s.conflict_list[i].source), "ps5-1000000001");
        snprintf(s.conflict_list[i].policy, sizeof(s.conflict_list[i].policy), "manual");
    }
    render_case();
    // cas 3 : remotes 0, saves 1, pas de conflit
    s.n_remotes = 0; s.n_saves = 1; s.n_conflicts = 0; s.unresolved_conflicts = 0; s.errors = 0; s.ok = 1;
    render_case();
    printf("test_dashboard: %d rendus OK\n", g_frames);
    return 0;
}
