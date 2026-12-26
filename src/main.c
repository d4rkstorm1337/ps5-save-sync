#include "app.h"
#include "http.h"
#include "version.h"
#include "web.h"
#include "util.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __PROSPERO__
#include <ps5/kernel.h>
#endif

static volatile sig_atomic_t g_running = 1;

static void boot_mark(const char *state_dir, const char *stage) {
    char path[PS5SYNC_PATH_MAX];
    path_join(path, sizeof(path), state_dir, "boot.log");
    if (mkdir_parents(path) != 0) return;
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, stage, strlen(stage));
    write(fd, "\n", 1);
    close(fd);
}

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

#ifndef NATIVE_APP
static int elevate_privileges(void) {
#ifdef __PROSPERO__
    if (geteuid() == 0) return 1;
    static const uint8_t root_caps[16] = {
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
    };
    pid_t me = getpid();
    int a = kernel_set_ucred_authid(me, 0x4800000000010003ULL);
    int b = kernel_set_ucred_caps(me, root_caps);
    if (a == 0 && b == 0) return 1;
    return geteuid() == 0;
#else
    return 1;
#endif
}
#endif /* !NATIVE_APP */

static void *sync_thread_main(void *arg) {
    app_t *app = (app_t *)arg;
    for (;;) {
        pthread_mutex_lock(&app->req_mutex);
        int stop = app->req_stop;
        int requested = app->req_sync;
        if (requested) app->req_sync = 0;
        pthread_mutex_unlock(&app->req_mutex);
        if (stop) break;
        if (!requested) {
            long long last = app->last_attempt;
            int interval = app->cfg.interval;
            if (interval < 5) interval = 5;
            long long now = now_sec();
            if (last > 0 && now < last + interval) {
                /* pas de condvar en app native : reveil simple toutes les 200 ms */
                usleep(200000);
                continue;
            }
        }
        pthread_mutex_lock(&app->mutex);
        app_run_sync_locked(app);
        pthread_mutex_unlock(&app->mutex);
    }
    return NULL;
}

static void terminate_previous(void) {
    /* comme input-bridge : fichier stop puis PID enregistre */
    char probe[PS5SYNC_PATH_MAX];
    (void)probe;
    for (int k = 0; k < 3; k++) {
        const char *stop = NULL;
#ifndef NATIVE_APP
        stop = getenv("PS5SYNC_STATE_DIR");
#endif
        char stop_path[PS5SYNC_PATH_MAX];
        if (stop && stop[0]) path_join(stop_path, sizeof(stop_path), stop, "stop");
        else snprintf(stop_path, sizeof(stop_path), "%s", PS5SYNC_STOP_FLAG);
        int fd = open(stop_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0) close(fd);
        usleep(100000);
    }
    char base[PS5SYNC_PATH_MAX];
#ifndef NATIVE_APP
    const char *state_env = getenv("PS5SYNC_STATE_DIR");
    if (state_env && state_env[0]) snprintf(base, sizeof(base), "%s", state_env);
    else
#endif
    snprintf(base, sizeof(base), "%s", PS5SYNC_STATE_DIR);
    char stop_path[PS5SYNC_PATH_MAX];
    path_join(stop_path, sizeof(stop_path), base, "stop");
    unlink(stop_path);
    char pid_path[PS5SYNC_PATH_MAX];
    path_join(pid_path, sizeof(pid_path), base, "ps5sync.pid");
    int pfd = open(pid_path, O_RDONLY);
    if (pfd >= 0) {
        char pbuf[32];
        ssize_t pr = read(pfd, pbuf, sizeof(pbuf) - 1);
        close(pfd);
        if (pr > 0) {
            pbuf[pr] = 0;
            pid_t old = (pid_t)atoi(pbuf);
            if (old > 1 && old != getpid()) {
                log_line("main: arret de l'instance precedente (PID %d)", (int)old);
                kill(old, SIGTERM);
                usleep(200000);
            }
        }
    }
    usleep(50000);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

#ifdef NATIVE_APP
    const char *state_dir = PS5SYNC_STATE_DIR;
#else
    const char *env_dir = getenv("PS5SYNC_STATE_DIR");
    const char *state_dir = env_dir && env_dir[0] ? env_dir : PS5SYNC_STATE_DIR;
#endif
    static app_t app;
    memset(&app, 0, sizeof(app));
#ifdef NATIVE_APP
    mkdir("/download0", 0755);
    mkdir_p(state_dir, 0755);
    boot_mark(state_dir, "01 native: /download0 pret");
    log_init(NULL);
    {
        extern int native_elevate_request(void);
        int elev = native_elevate_request();
        boot_mark(state_dir, elev ? "02 elevation Lapy OK" : "02 elevation Lapy indisponible (sandbox)");
        if (!elev) {
            log_line("main: elevation Lapy indisponible (mode sandbox /download0)");
        }
    }
#else
    mkdir("/data", 0755);
    mkdir("/user/data", 0755);
    mkdir_p(state_dir, 0755);
    boot_mark(state_dir, "01 payload: /data pret");
    log_init(NULL);
    if (!elevate_privileges()) {
        /* on continue : les sauvegardes seront peut-etre inaccessibles */
    }
    boot_mark(state_dir, "02 payload: elevation kernel tentee");
#endif
    /* app_init ne doit jamais faire sortir de main (retour = crash natif) */
    (void)app_init(&app, state_dir);
    boot_mark(state_dir, "03 app_init OK");
    log_line("==================================================");
    log_line("%s v%s (Build %d)", PS5SYNC_NAME, PS5SYNC_VERSION, PS5SYNC_BUILD);
    log_line("%s", PS5SYNC_DESCRIPTION);
#ifdef PS5_FW4XX
    log_line("Environnement : build FW 4.xx");
#elif defined(__PROSPERO__)
    {
        uint32_t fw = kernel_get_fw_version();
        log_line("PS5 detectee, firmware 0x%08x (%u.%02u)", fw, (fw >> 24) & 0xff, (fw >> 16) & 0xff);
        if (fw > PS5SYNC_MAX_FW) log_line("main: WARNING firmware hors plage testee");
    }
#else
    log_line("Mode hote (tests/simulation)");
#endif
    log_line("Etat : %s | Depot : %s | Saves : %s", app.state_dir, app.repo_path, app.cfg.saves_root);
    log_line("==================================================");

    terminate_previous();

    {
        char pbuf[32];
        int plen = snprintf(pbuf, sizeof(pbuf), "%d\n", (int)getpid());
        if (write_file_atomic(app.pid_path, pbuf, (size_t)plen, 0644) != 0) {
            log_line("main: ecriture PID impossible");
        }
    }

    if (http_global_init() == 0) app.http_ready = 1;
    else log_line("main: initialisation HTTP impossible — sync distante degradee");
    boot_mark(state_dir, "04 HTTP pret");

    if (web_init(&app, app.port) != 0) {
        log_line("main: WARNING web_init failed (dashboard indisponible)");
    }
    boot_mark(state_dir, "05 web_init OK");
    pthread_mutex_lock(&app.mutex);
    app_refresh_cache_locked(&app);
    pthread_mutex_unlock(&app.mutex);

#ifdef NATIVE_APP
    {
        extern int dashboard_start(void *app_ptr);
        if (dashboard_start(&app)) log_line("main: dashboard TV natif demarre");
        else log_line("main: WARNING dashboard TV natif indisponible");
    }
    boot_mark(state_dir, "06 dashboard TV lance");
#endif

    pthread_t sync_tid;
    pthread_attr_t sync_attr;
    int have_attr = (pthread_attr_init(&sync_attr) == 0);
    if (have_attr) pthread_attr_setstacksize(&sync_attr, 512 * 1024);
    int sync_rc = pthread_create(&sync_tid, have_attr ? &sync_attr : NULL, sync_thread_main, &app);
    if (have_attr) pthread_attr_destroy(&sync_attr);
    int sync_started = (sync_rc == 0);
    if (!sync_started) {
        log_line("main: WARNING impossible de demarrer le thread de sync");
        boot_mark(state_dir, "07 ERREUR pthread_create sync (continue sans sync)");
    } else {
        boot_mark(state_dir, "07 boucle principale active");
    }

    ps5_notify("%s v%s actif — Web UI: port %d", PS5SYNC_NAME, PS5SYNC_VERSION, app.port);
    log_line("main: pret. Dashboard http://<IP_PS5>:%d/", app.port);

    while (g_running) {
        web_poll(now_ms());
        if (access(app.stop_path, F_OK) == 0) {
            unlink(app.stop_path);
            log_line("main: fichier stop detecte");
            g_running = 0;
            break;
        }
        usleep(20000);
    }

    log_line("main: arret en cours...");
    app_request_stop(&app);
    if (sync_started) pthread_join(sync_tid, NULL);
    web_cleanup();
    http_global_shutdown();
    unlink(app.pid_path);
    app_free(&app);
    log_line("main: termine");
    log_close();
#ifdef NATIVE_APP
    /* Ne jamais retourner de main dans une app native PS5. */
    {
        extern int sceSystemServiceLoadExec(const char *, const char **);
        (void)sceSystemServiceLoadExec("exit", NULL);
    }
    for (;;) sleep(1);
#endif
    return 0;
}
