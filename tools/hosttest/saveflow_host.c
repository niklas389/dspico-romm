// SPDX-License-Identifier: MIT
// Host test of the save sync transfers (source/savesync.c) against a model of
// RomM 5.5's save endpoints: a slot is a history of versions, and an upload
// from a device that has not synced the newest version gets a 409 unless it
// says overwrite=true (backend/endpoints/saves.py, add_save/_slot_moved_on).
//
//   cc -DPOC_VERSION='"host"' -Itools/hosttest/shim -Isource -Isource/third_party/cjson
//      tools/hosttest/saveflow_host.c source/savesync.c source/savesync_rules.c
//      source/third_party/cjson/cJSON.c -lcrypto -o /tmp/saveflow_host && /tmp/saveflow_host
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/md5.h"
#include "savesync.h"

// --- The app's other modules -------------------------------------------------

static char g_dir[128];
static bool g_verbose;

void log_printf(const char *fmt, ...)
{
    if (!g_verbose)
        return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

volatile bool bg_hold;
void bg_yield(void) {}

void config_path(const config_t *cfg, const char *name, char *out, int out_len)
{
    snprintf(out, out_len, "%s%s", cfg->base_dir, name);
}

bool download_local(const config_t *cfg, const char *folder, const char *fs_name,
                    char *out, int out_len, uint32_t *size)
{
    (void)cfg, (void)folder, (void)size;
    snprintf(out, out_len, "%s", fs_name);
    return true;
}

void download_target(const config_t *cfg, const char *folder, const char *fs_name,
                     char *out, int out_len)
{
    (void)cfg, (void)folder;
    snprintf(out, out_len, "%s%s", g_dir, fs_name);
}

void buf_free(buf_t *b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}

char *net_escape(const char *s)
{
    return strdup(s);
}

// --- RomM model ---------------------------------------------------------------

#define ROM   7
#define DEV   "dev-ds"
#define OTHER "dev-other"

typedef struct
{
    int id;
    char hash[33];
    char data[64];
    int len;
    long updated;          // Seconds
    long sync_ds;          // last_synced_at of the DS (0: no row)
} ver_t;

static ver_t g_v[64];
static int g_nv, g_next_id = 100;
static long g_clock = 1000;
static int g_posts, g_overwrites, g_gets, g_confirms, g_keep;
static bool g_confirm_broken;
static char g_last_post[512];

static void md5s(const void *d, size_t n, char out[33])
{
    unsigned char h[16];
    mbedtls_md5(d, n, h);
    for (int i = 0; i < 16; i++)
        snprintf(out + 2 * i, 3, "%02x", h[i]);
}

static ver_t *head(void)
{
    ver_t *b = NULL;
    for (int i = 0; i < g_nv; i++)
        if (!b || g_v[i].updated > b->updated ||
            (g_v[i].updated == b->updated && g_v[i].id > b->id))
            b = &g_v[i];
    return b;
}

static ver_t *by_id(int id)
{
    for (int i = 0; i < g_nv; i++)
        if (g_v[i].id == id)
            return &g_v[i];
    return NULL;
}

// add_save with a slot; device NULL for a client without device tracking
static ver_t *srv_upload(const char *device, const void *data, int len, bool overwrite,
                         long *status)
{
    bool ds = device && strcmp(device, DEV) == 0;
    ver_t *h = head();
    if (device && !overwrite && h)
    {
        long sync = ds ? h->sync_ds : h->updated; // The other device is always current
        if (!sync || sync < h->updated)
        {
            *status = 409;
            return NULL;
        }
    }
    char hash[33];
    md5s(data, len, hash);
    g_clock += 5;
    ver_t *v = NULL;
    if (!overwrite)
        for (int i = 0; i < g_nv; i++)
            if (strcmp(g_v[i].hash, hash) == 0)
                v = &g_v[i];
    if (v)
    {
        if (v != h) // promote_to_slot_head
            v->updated = g_clock > h->updated ? g_clock : h->updated + 1;
    }
    else
    {
        v = &g_v[g_nv++];
        memset(v, 0, sizeof(*v));
        v->id = g_next_id++;
        strcpy(v->hash, hash);
        memcpy(v->data, data, len);
        v->len = len;
        v->updated = g_clock;
    }
    if (ds)
        v->sync_ds = v->updated;
    *status = 201;
    return v;
}

static void put(buf_t *out, const char *s)
{
    out->len = strlen(s);
    out->data = strdup(s);
    out->cap = out->len + 1;
}

static void save_json(const ver_t *v, char *o, int n)
{
    snprintf(o, n,
             "{\"id\":%d,\"rom_id\":%d,\"file_size_bytes\":%d,"
             "\"updated_at\":\"2026-12-20T10:%02ld:%02ld+00:00\",\"content_hash\":\"%s\","
             "\"file_name\":\"Game [x].sav\",\"slot\":\"autosave\",\"device_syncs\":["
             "{\"device_id\":\"" DEV "\",\"is_current\":%s}]}",
             v->id, ROM, v->len, v->updated / 60 % 60, v->updated % 60, v->hash,
             v->sync_ds && v->sync_ds >= v->updated ? "true" : "false");
}

bool net_get(const char *path, bool auth, buf_t *out, net_result_t *res)
{
    (void)auth;
    memset(res, 0, sizeof(*res));
    int id;
    if (sscanf(path, "/api/saves/%d/content", &id) == 1)
    {
        ver_t *v = by_id(id);
        if (!v)
        {
            res->status = 404;
            return true;
        }
        out->data = malloc(v->len + 1);
        memcpy(out->data, v->data, v->len);
        out->data[v->len] = 0;
        out->len = v->len;
        v->sync_ds = v->updated; // _record_download (optimistic)
        res->status = 200;
        return true;
    }
    g_gets++;
    char *js = malloc(64 + g_nv * 400), *p = js;
    *p++ = '[';
    for (int i = 0; i < g_nv; i++)
    {
        if (i)
            *p++ = ',';
        save_json(&g_v[i], p, 400);
        p += strlen(p);
    }
    strcpy(p, "]");
    put(out, js);
    free(js);
    res->status = 200;
    return true;
}

bool net_send_file(const char *method, const char *path, const char *field,
                   const char *filename, const void *data, size_t len, buf_t *out,
                   net_result_t *res)
{
    (void)field, (void)filename;
    memset(res, 0, sizeof(*res));
    if (strcmp(method, "POST") != 0 || strncmp(path, "/api/saves?", 11) != 0)
    {
        res->status = 405;
        return true;
    }
    g_posts++;
    snprintf(g_last_post, sizeof(g_last_post), "%s", path);
    bool ow = strstr(path, "overwrite=true") != NULL;
    g_overwrites += ow;
    const char *k = strstr(path, "autocleanup_limit=");
    g_keep = k ? atoi(k + 18) : 0;
    long status;
    ver_t *v = srv_upload(DEV, data, (int)len, ow, &status);
    res->status = status;
    if (!v)
    {
        put(out, "{\"detail\":\"Slot has a newer save since your last sync\"}");
        return true;
    }
    char js[512];
    save_json(v, js, sizeof(js));
    put(out, js);
    return true;
}

bool net_post_json(const char *path, const char *json, bool auth, buf_t *out,
                   net_result_t *res)
{
    (void)json, (void)auth;
    memset(res, 0, sizeof(*res));
    int id;
    if (sscanf(path, "/api/saves/%d/downloaded", &id) == 1)
    {
        g_confirms++;
        ver_t *v = by_id(id);
        if (g_confirm_broken || !v)
        {
            res->status = g_confirm_broken ? 500 : 404;
            return true;
        }
        v->sync_ds = v->updated;
        put(out, "{}");
        res->status = 200;
        return true;
    }
    res->status = 404;
    return true;
}

// --- Test ------------------------------------------------------------------------

static int fails;
static config_t cfg;
static rom_entry_t rom = { .id = ROM, .name = "Game", .fs_name = "Game.nds" };
static char g_sav[256];

#define CHECK(c, what)                                                              \
    do                                                                              \
    {                                                                               \
        if (!(c))                                                                   \
        {                                                                           \
            printf("FAIL %s:%d %s\n", __func__, __LINE__, what);                    \
            fails++;                                                                \
        }                                                                           \
    } while (0)

static void local_set(const char *content)
{
    FILE *f = fopen(g_sav, "wb");
    fputs(content, f);
    fclose(f);
}

static bool local_is(const char *content)
{
    char b[64] = "";
    FILE *f = fopen(g_sav, "rb");
    if (!f)
        return false;
    size_t n = fread(b, 1, sizeof(b) - 1, f);
    fclose(f);
    b[n] = 0;
    return strcmp(b, content) == 0;
}

static void other_uploads(const char *content)
{
    long st;
    srv_upload(OTHER, content, (int)strlen(content), false, &st);
}

static int status(ss_status_t *st)
{
    ss_list_t l;
    if (!ss_fetch(&cfg, 0, ROM, &l))
        return SS_ERROR;
    ss_status(&cfg, &rom, "nds", &l, st);
    ss_list_free(&l);
    return st->action;
}

static void reset(void)
{
    g_nv = 0;
    g_posts = g_overwrites = g_gets = g_confirms = 0;
    g_confirm_broken = false;
    remove(g_sav);
    char p[300];
    snprintf(p, sizeof(p), "%ssaves/%d.txt", cfg.base_dir, ROM);
    remove(p);
}

static bool head_is(const char *content)
{
    ver_t *h = head();
    return h && h->len == (int)strlen(content) && memcmp(h->data, content, h->len) == 0;
}

static void t_normal_cycle(void)
{
    reset();
    ss_status_t st;
    char err[128];
    local_set("A1");
    CHECK(status(&st) == SS_UPLOAD, "only local: upload");
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_posts == 1 && g_overwrites == 0 && g_nv == 1, "one plain POST");
    CHECK(g_keep == 10, "autocleanup_limit sent");
    CHECK(status(&st) == SS_IN_SYNC && st.srv.current, "in sync, current");

    local_set("A2");
    CHECK(status(&st) == SS_UPLOAD, "local changed: upload");
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_posts == 2 && g_overwrites == 0 && g_nv == 2, "second version, no overwrite");
    CHECK(head_is("A2"), "head is A2");

    other_uploads("B1");
    CHECK(status(&st) == SS_DOWNLOAD, "server changed: download");
    CHECK(ss_apply(&cfg, &st, SS_DOWNLOAD, err, sizeof(err)), err);
    CHECK(local_is("B1"), "local is B1");
    CHECK(status(&st) == SS_IN_SYNC && st.srv.current, "in sync after download");

    local_set("A3");
    CHECK(status(&st) == SS_UPLOAD, "local changed after download");
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_overwrites == 0 && head_is("A3") && g_nv == 4, "plain upload after download");
}

static void t_conflict_keep_local(void)
{
    reset();
    ss_status_t st;
    char err[128];
    local_set("A1");
    status(&st);
    ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err));
    local_set("A2");
    other_uploads("B1");
    CHECK(status(&st) == SS_CONFLICT, "both changed: conflict");
    int posts = g_posts;
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_posts == posts + 1 && g_overwrites == 1, "one POST, with overwrite");
    CHECK(head_is("A2") && g_nv == 3, "A2 is the head, B1 kept as a version");
    CHECK(status(&st) == SS_IN_SYNC && st.srv.current, "in sync afterwards");
}

static void t_race_plain(void)
{
    reset();
    ss_status_t st;
    char err[128];
    local_set("A1");
    status(&st);
    ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err));
    local_set("A2");
    CHECK(status(&st) == SS_UPLOAD, "upload decided");
    other_uploads("B1"); // Arrives after the check
    CHECK(!ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), "upload refused");
    CHECK(strstr(err, "newer save") != NULL, err);
    CHECK(g_overwrites == 0 && head_is("B1"), "B1 not superseded");
    CHECK(status(&st) == SS_CONFLICT, "now a conflict");
}

static void t_race_conflict(void)
{
    reset();
    ss_status_t st;
    char err[128];
    local_set("A1");
    status(&st);
    ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err));
    local_set("A2");
    other_uploads("B1");
    CHECK(status(&st) == SS_CONFLICT, "conflict");
    other_uploads("B2"); // While the user decides
    int posts = g_posts;
    CHECK(!ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), "upload refused");
    CHECK(g_posts == posts && head_is("B2"), "nothing sent, B2 is the head");
}

static void t_identical_never_synced(bool confirm_broken)
{
    reset();
    g_confirm_broken = confirm_broken;
    ss_status_t st;
    char err[128];
    other_uploads("S1");
    local_set("S1");
    CHECK(status(&st) == SS_IN_SYNC && !st.srv.current, "same content, not current");
    CHECK(ss_apply(&cfg, &st, SS_IN_SYNC, err, sizeof(err)), err);
    CHECK(g_confirms == 1, "holding confirmed to RomM");
    local_set("A2");
    CHECK(status(&st) == SS_UPLOAD, "local changed: upload");
    CHECK(st.srv.current == !confirm_broken, "current flag");
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_posts == 1 && g_overwrites == (confirm_broken ? 1 : 0), "POST count/overwrite");
    CHECK(head_is("A2"), "A2 is the head");
}

static void t_same_content_reuploaded(void)
{
    reset();
    ss_status_t st;
    char err[128];
    local_set("A1");
    status(&st);
    ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err));
    other_uploads("B1");
    status(&st);
    ss_apply(&cfg, &st, SS_DOWNLOAD, err, sizeof(err));
    local_set("A1"); // Back to content the slot already holds
    CHECK(status(&st) == SS_UPLOAD, "upload");
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_nv == 2 && head_is("A1"), "old version promoted, not stored twice");
    CHECK(status(&st) == SS_IN_SYNC && st.srv.current, "in sync");
}

static void t_slot_emptied(void)
{
    reset();
    ss_status_t st;
    char err[128];
    other_uploads("B1");
    local_set("A1");
    CHECK(status(&st) == SS_CONFLICT, "conflict");
    g_nv = 0; // Deleted in RomM while the user decides
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(g_overwrites == 0 && head_is("A1"), "plain upload into the empty slot");
}

static void t_no_cleanup(void)
{
    reset();
    cfg.save_keep = 0;
    ss_status_t st;
    char err[128];
    local_set("A1");
    status(&st);
    CHECK(ss_apply(&cfg, &st, SS_UPLOAD, err, sizeof(err)), err);
    CHECK(!strstr(g_last_post, "autocleanup"), "no autocleanup with save_keep=0");
    cfg.save_keep = 10;
}

int main(int argc, char **argv)
{
    (void)argv;
    g_verbose = argc > 1; // Any argument: print the app's log lines
    snprintf(g_dir, sizeof(g_dir), "/tmp/saveflow.%d/", (int)getpid());
    mkdir(g_dir, 0777);
    snprintf(cfg.base_dir, sizeof(cfg.base_dir), "%s", g_dir);
    snprintf(cfg.save_slot, sizeof(cfg.save_slot), "autosave");
    cfg.save_keep = 10;
    snprintf(g_sav, sizeof(g_sav), "%sGame.sav", g_dir);
    char p[200];
    snprintf(p, sizeof(p), "%sdevice.txt", g_dir);
    FILE *f = fopen(p, "w");
    fputs(DEV "\n", f);
    fclose(f);
    CHECK(ss_init(&cfg) && strcmp(ss_device_id(), DEV) == 0, "device id");

    t_normal_cycle();
    t_conflict_keep_local();
    t_race_plain();
    t_race_conflict();
    t_identical_never_synced(false);
    t_identical_never_synced(true);
    t_same_content_reuploaded();
    t_slot_emptied();
    t_no_cleanup();
    printf("%d failures\n", fails);
    return fails != 0;
}
