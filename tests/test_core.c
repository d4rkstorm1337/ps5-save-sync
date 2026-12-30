#include "config.h"
#include "crypto.h"
#include "repo.h"
#include "sfo.h"
#include "source.h"
#include "titles_db.h"
#include "state.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

static void test_crypto(void) {
    char hex[65];
    sha256_hex("abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    sha256_hex("", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    /* HMAC-SHA256 RFC 4231 test case 1 */
    unsigned char key[20];
    memset(key, 0x0b, sizeof(key));
    hmac_sha256_hex(key, sizeof(key), "Hi There", 8, hex);
    CHECK(strcmp(hex, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7") == 0);
    char b64[64];
    base64_encode((const unsigned char *)"alice:secret", 12, b64, sizeof(b64));
    CHECK(strcmp(b64, "YWxpY2U6c2VjcmV0") == 0);
    CHECK(title_id_valid("PPSA01234"));
    CHECK(title_id_valid("cusa12345"));
    CHECK(!title_id_valid("PPSA1234"));
    CHECK(!title_id_valid("XXXX12345"));
    char norm[16];
    title_id_normalize("ppsa01234", norm, sizeof(norm));
    CHECK(strcmp(norm, "PPSA01234") == 0);
    char dec[128];
    sb_t enc; sb_init(&enc);
    percent_encode("salut l'etat|a/b", &enc);
    percent_decode(enc.data, dec, sizeof(dec));
    CHECK(strcmp(dec, "salut l'etat|a/b") == 0);
    sb_free(&enc);
}

static void test_sfo(void) {
    sfo_meta_t meta, out;
    memset(&meta, 0, sizeof(meta));
    snprintf(meta.title, sizeof(meta.title), "Mon Jeu");
    snprintf(meta.title_id, sizeof(meta.title_id), "PPSA01234");
    snprintf(meta.app_ver, sizeof(meta.app_ver), "01.23");
    snprintf(meta.category, sizeof(meta.category), "gd");
    snprintf(meta.content_id, sizeof(meta.content_id), "UP0000-PPSA01234_00-ABCD");
    meta.attribute = 32;
    char path[512];
    snprintf(path, sizeof(path), "/tmp/opencode/ps5sync-test-%d.sfo", (int)getpid());
    CHECK(sfo_write_file(path, &meta) == 0);
    CHECK(sfo_read_file(path, &out) == 0);
    CHECK(strcmp(out.title, "Mon Jeu") == 0);
    CHECK(strcmp(out.title_id, "PPSA01234") == 0);
    CHECK(strcmp(out.app_ver, "01.23") == 0);
    CHECK(strcmp(out.content_id, "UP0000-PPSA01234_00-ABCD") == 0);
    CHECK(strcmp(out.category, "gd") == 0);
    CHECK(out.attribute == 32);
    unlink(path);
    unsigned char bad[24] = {0};
    CHECK(sfo_parse_buffer(bad, sizeof(bad), &out) != 0);
}

static void test_config(void) {
    app_config_t cfg;
    char err[256] = "";
    const char *text =
        "[general]\n"
        "port=8099\n"
        "interval=2\n"
        "policy=manual\n"
        "retention=5\n"
        "notify=0\n"
        "saves_root=/tmp/saves\n"
        "device_id=ps5-test\n"
        "[remote:nas]\n"
        "type=folder\n"
        "path=/tmp/nas\n"
        "[remote:cloud]\n"
        "type=webdav\n"
        "url=http://localhost:8080/dav\n"
        "username=moi\n"
        "password=a=b#c\n"
        "prefix=ps5sync\n"
        "[remote:s3]\n"
        "type=s3\n"
        "endpoint=http://127.0.0.1:9000\n"
        "bucket=saves\n"
        "access_key=AK\n"
        "secret_key=SK\n"
        "region=fr-par\n"
        "[remote:ftpnas]\n"
        "type=ftp\n"
        "url=192.168.1.20\n"
        "port=2121\n"
        "ftp_mode=active\n"
        "username=user\n"
        "password=secret\n"
        "prefix=ps5sync\n"
        "[remote:ssh]\n"
        "type=sftp\n"
        "url=192.168.1.21\n"
        "port=2222\n"
        "username=user\n"
        "password=secret2\n"
        "prefix=saves\n";
    CHECK(config_parse_text(text, &cfg, err, sizeof(err)) == 0);
    CHECK(cfg.port == 8099);
    CHECK(cfg.interval == 5); /* borne min */
    CHECK(strcmp(cfg.policy, "manual") == 0);
    CHECK(cfg.retention == 5);
    CHECK(cfg.notify == 0);
    CHECK(strcmp(cfg.saves_root, "/tmp/saves") == 0);
    CHECK(cfg.n_remotes == 5);
    CHECK(cfg.remotes[0].kind == REMOTE_FOLDER && strcmp(cfg.remotes[0].path, "/tmp/nas") == 0);
    CHECK(cfg.remotes[1].kind == REMOTE_WEBDAV);
    CHECK(strcmp(cfg.remotes[1].password, "a=b#c") == 0);
    CHECK(cfg.remotes[2].kind == REMOTE_S3 && strcmp(cfg.remotes[2].region, "fr-par") == 0);
    CHECK(cfg.remotes[3].kind == REMOTE_FTP && strcmp(cfg.remotes[3].url, "192.168.1.20") == 0);
    CHECK(cfg.remotes[3].port == 2121 && cfg.remotes[3].ftp_active == 1);
    CHECK(strcmp(cfg.remotes[3].username, "user") == 0);
    CHECK(cfg.remotes[4].kind == REMOTE_SFTP && strcmp(cfg.remotes[4].prefix, "saves") == 0);
    CHECK(cfg.remotes[4].port == 2222);
    CHECK(config_parse_text("[general]\nport=99999\n", &cfg, err, sizeof(err)) != 0);
    CHECK(config_parse_text("[general]\npolicy=bad\n", &cfg, err, sizeof(err)) != 0);
    CHECK(config_parse_text("[remote:x]\ntype=s3\nendpoint=http://x\n", &cfg, err, sizeof(err)) != 0);
}

static void test_param_json_title(void) {
    char name[160];
    const char *en = "{\"localizedParameters\":{\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\"Astro's Playroom\"}}}";
    CHECK(source_param_json_title(en, name, sizeof(name)) == 0);
    CHECK(strcmp(name, "Astro's Playroom") == 0);
    const char *esc = "{\"titleName\":\"Jeu \\u00e9t\\u00e9 \\\"test\\\"\"}";
    CHECK(source_param_json_title(esc, name, sizeof(name)) == 0);
    CHECK(strcmp(name, "Jeu \xc3\xa9t\xc3\xa9 \"test\"") == 0);
    CHECK(source_param_json_title("{\"x\":1}", name, sizeof(name)) != 0);
    CHECK(titles_db_lookup("PPSA03016", name, sizeof(name)) == 0);
    CHECK(strcmp(name, "Marvel\xe2\x80\x99s Spider-Man 2") == 0);
    CHECK(source_lookup_title_name("PPSA08260", name, sizeof(name)) == 0);
    CHECK(strcmp(name, "Star Wars Outlaws") == 0);
    CHECK(titles_db_lookup("PPSA99998", name, sizeof(name)) != 0);
}

static void test_repo_state(void) {
    char tmp[] = "/tmp/opencode/ps5sync-repo-XXXXXX";
    CHECK(mkdtemp(tmp) != NULL);
    char save[512], sfo_path[512], data_path[512];
    snprintf(save, sizeof(save), "%s/PPSA00001", tmp);
    mkdir(save, 0755);
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/sce_sys", save); mkdir(dir, 0755);
    snprintf(dir, sizeof(dir), "%s/data", save); mkdir(dir, 0755);
    sfo_meta_t meta; memset(&meta, 0, sizeof(meta));
    snprintf(meta.title, sizeof(meta.title), "Test");
    snprintf(meta.title_id, sizeof(meta.title_id), "PPSA00001");
    snprintf(sfo_path, sizeof(sfo_path), "%s/sce_sys/param.sfo", save);
    CHECK(sfo_write_file(sfo_path, &meta) == 0);
    snprintf(data_path, sizeof(data_path), "%s/data/slot.bin", save);
    CHECK(write_file_atomic(data_path, "hello", 5, 0644) == 0);
    tree_t tree;
    CHECK(tree_build(save, &tree) == 0);
    CHECK(tree.n_files == 2);
    CHECK(tree.total_size > 5);
    tree_t tree2;
    CHECK(tree_build(save, &tree2) == 0);
    CHECK(strcmp(tree.tree_hash, tree2.tree_hash) == 0);
    tree_free(&tree2);

    repo_t repo;
    char repo_path[512];
    snprintf(repo_path, sizeof(repo_path), "%s/repo", tmp);
    CHECK(repo_init(&repo, repo_path) == 0);
    manifest_t m;
    manifest_init(&m);
    snprintf(m.title_id, sizeof(m.title_id), "PPSA00001");
    snprintf(m.tree_hash, sizeof(m.tree_hash), "%s", tree.tree_hash);
    m.created_at = 1000;
    snprintf(m.origin, sizeof(m.origin), "ps5:test");
    snprintf(m.label, sizeof(m.label), "auto");
    m.content_mtime_ns = tree.content_mtime_ns;
    m.total_size = tree.total_size;
    snprintf(m.meta_title, sizeof(m.meta_title), "Test");
    for (int i = 0; i < tree.n_files; i++) {
        manifest_add_file(&m, &tree.files[i]);
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", save, tree.files[i].path);
        CHECK(repo_put_object_file(&repo, full, tree.files[i].sha256) == 0);
    }
    for (int i = 0; i < tree.n_dirs; i++) manifest_add_dir(&m, tree.dirs[i]);
    CHECK(repo_write_manifest(&repo, &m) == 0);
    CHECK(strlen(m.snapshot_id) == 64);
    manifest_t loaded;
    CHECK(repo_load_manifest_exact(&repo, "PPSA00001", m.snapshot_id, &loaded) == 0);
    CHECK(strcmp(loaded.meta_title, "Test") == 0);
    CHECK(loaded.n_files == 2);
    /* texte manifeste avec id recalcule */
    sb_t body; sb_init(&body);
    manifest_body_text(&loaded, &body);
    CHECK(strstr(body.data, "PS5SYNC1") == body.data);
    sb_free(&body);
    /* export */
    char outdir[512];
    snprintf(outdir, sizeof(outdir), "%s/out", tmp);
    int created = 0, skipped = 0;
    CHECK(repo_export_manifest_to_dir(&repo, &loaded, outdir, NULL, NULL, &created, &skipped) == 0);
    CHECK(created == 2);
    char outfile[512];
    snprintf(outfile, sizeof(outfile), "%s/data/slot.bin", outdir);
    bytebuf_t b; bytebuf_init(&b);
    CHECK(read_file(outfile, &b) == 0);
    CHECK(b.len == 5 && memcmp(b.data, "hello", 5) == 0);
    bytebuf_free(&b);
    /* corruption detectee */
    char opath[512];
    repo_object_path(&repo, loaded.files[0].sha256, opath, sizeof(opath));
    CHECK(chmod(opath, 0644) == 0);
    CHECK(write_file_atomic(opath, "corrupt", 7, 0644) == 0);
    CHECK(!repo_verify_object(&repo, loaded.files[0].sha256));
    manifest_free(&loaded);

    state_t st;
    state_init(&st);
    state_set_base(&st, "ps5", "PPSA00001", m.snapshot_id);
    CHECK(strcmp(state_get_base(&st, "ps5", "PPSA00001"), m.snapshot_id) == 0);
    state_mark_local_only(&st, "deadbeef", "conflict-local");
    CHECK(state_is_local_only(&st, "deadbeef"));
    int cid = state_upsert_conflict(&st, "ps5", "PPSA00001", "abc", "def", "manual");
    CHECK(cid == 1 && st.n_conflicts == 1);
    state_add_logf(&st, "test", "ps5", "PPSA00001", "detail %d", 42);
    char stpath[512];
    snprintf(stpath, sizeof(stpath), "%s/state.txt", tmp);
    CHECK(state_save(&st, stpath) == 0);
    state_free(&st);
    state_t st2;
    CHECK(state_load(&st2, stpath) == 0);
    CHECK(strcmp(state_get_base(&st2, "ps5", "PPSA00001"), m.snapshot_id) == 0);
    CHECK(st2.n_conflicts == 1 && strcmp(st2.conflicts[0].policy, "manual") == 0);
    CHECK(st2.n_logs == 1 && strstr(st2.logs[0].detail, "detail 42") != NULL);
    state_free(&st2);

    /* manifeste malveillant rejete */
    manifest_t evil;
    manifest_init(&evil);
    snprintf(evil.title_id, sizeof(evil.title_id), "PPSA00001");
    memset(evil.tree_hash, '0', 64); evil.tree_hash[64] = 0;
    evil.created_at = 1;
    tree_file_t bad = { .path = "../../etc/passwd", .size = 1, .sha256 = "0000000000000000000000000000000000000000000000000000000000000000", .mtime_ns = 0, .mode = 0644 };
    manifest_add_file(&evil, &bad);
    sb_t evil_body; sb_init(&evil_body);
    manifest_body_text(&evil, &evil_body);
    manifest_t parsed;
    CHECK(manifest_parse_text(evil_body.data, evil_body.len, &parsed) != 0);
    sb_free(&evil_body);
    manifest_free(&evil);

    manifest_free(&m);
    tree_free(&tree);
    rm_rf(tmp);
}

int main(void) {
    test_crypto();
    test_sfo();
    test_config();
    test_param_json_title();
    test_repo_state();
    printf("test_core: %d checks, %d echecs\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
