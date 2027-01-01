/* shared_lifecycle_check.c - autodrums shared-file lifecycle (schema 1, no
 * legacy layout): default-path resolution, missing + create=0 refused and
 * not created, fresh create=1 defaults, params round-trip (grid/path/epoch),
 * short valid new-schema file extended with its preset preserved, short /
 * corrupt files backed up & reset on create=1, and create=0 on a corrupt
 * file leaving it byte-for-byte untouched.  Plus the pad-event ring:
 * FIFO ordering and full-queue behaviour (like hurusampler's). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <glob.h>
#include <sys/stat.h>
#include "autodrums_shared.h"

#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } \
    else { printf("PASS "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int count_backups(const char *path)
{
    char pat[1200];
    snprintf(pat, sizeof(pat), "%s.bak.*", path);
    glob_t g;
    int n = (glob(pat, 0, NULL, &g) == 0) ? (int)g.gl_pathc : 0;
    if (g.gl_pathc) globfree(&g);
    return n;
}

static int write_new(const char *path, double bpm, unsigned long long frames)
{
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    AdShared sh;
    memset(&sh, 0, sizeof(sh));
    sh.magic = AD_SHARED_MAGIC;
    sh.schema = AD_SCHEMA;
    sh.fs = 48000;
    sh.seq = 9;
    ad_params_default(&sh.params);
    sh.params.bpm = bpm;
    sh.pseq = 4;
    sh.frames = frames;
    if (write(fd, &sh, sizeof(sh)) != (ssize_t)sizeof(sh)) { close(fd); return -1; }
    close(fd);
    return 0;
}

static int read_file_bytes(const char *path, unsigned char *buf, int cap, long *size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return -1; }
    *size = (long)st.st_size;
    ssize_t n = read(fd, buf, (size_t)cap);
    close(fd);
    return n < 0 ? -1 : (int)n;
}

int main(void)
{
    int checks = 0, failures = 0;
    char dir[] = "/tmp/adlifeXXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char path[512], path2[512], path3[512], path4[512], path5[512], miss[512];
    snprintf(path, sizeof(path), "%s/shared", dir);
    snprintf(path2, sizeof(path2), "%s/short.shared", dir);
    snprintf(path3, sizeof(path3), "%s/shortbad.shared", dir);
    snprintf(path4, sizeof(path4), "%s/corrupt.shared", dir);
    snprintf(path5, sizeof(path5), "%s/badmagic.shared", dir);
    snprintf(miss, sizeof(miss), "%s/missing.shared", dir);

    /* default path: $AUTODRUMS_SHARED, else $XDG_RUNTIME_DIR/autodrums-<uid>.shared */
    {
        char buf[512], expect[512];
        setenv("AUTODRUMS_SHARED", path, 1);
        CHECK(ad_shared_default_path(buf, sizeof(buf)) == 0 && !strcmp(buf, path),
              "default path honours AUTODRUMS_SHARED");
        unsetenv("AUTODRUMS_SHARED");
        setenv("XDG_RUNTIME_DIR", dir, 1);
        snprintf(expect, sizeof(expect), "%s/autodrums-%ld.shared", dir, (long)getuid());
        CHECK(ad_shared_default_path(buf, sizeof(buf)) == 0 && !strcmp(buf, expect),
              "default path falls back to XDG_RUNTIME_DIR/autodrums-<uid>.shared");
        unsetenv("XDG_RUNTIME_DIR");
        CHECK(ad_shared_default_path(buf, sizeof(buf)) == -1,
              "default path fails with neither env set");
    }

    /* 1. missing + create=0: refused, not created */
    CHECK(ad_shared_open(miss, 0) == NULL, "create=0 on missing returns NULL");
    CHECK(access(miss, F_OK) != 0, "create=0 did not create the file");

    /* 2. fresh create=1: defaults, magic ADM1, schema 1; params round-trip */
    AdShared *sh = ad_shared_open(path, 1);
    CHECK(sh != NULL, "fresh create=1 opens");
    if (sh) {
        AdParams def;
        ad_params_default(&def);
        CHECK(sh->magic == AD_SHARED_MAGIC && sh->magic == 0x41444D31u,
              "fresh magic ADM1 (%x)", sh->magic);
        CHECK(sh->schema == AD_SCHEMA && sh->schema == 1u, "fresh schema 1 (%u)", sh->schema);
        CHECK(sh->params.bpm == def.bpm && sh->params.bpm == 500.0 &&
              sh->params.skip_amount == def.skip_amount &&
              memcmp(sh->params.grid[0], def.grid[0], 16) == 0,
              "fresh params are the autodrums defaults (bpm %g)", sh->params.bpm);
        CHECK(ad_shared_initialised(sh) == 0, "fresh file not initialised before first write");

        AdParams p = def;
        p.bpm = 640.0;
        p.swing = 0.25;
        p.skip_amount = 0.3f;
        p.silence_amount = 0.02f;
        p.samples_amount = 0.4f;
        p.master = 0.75f;
        p.ceiling = -3.0f;
        p.playing = 1;
        p.seed = 1234;
        p.lane_vol[2] = 0.42f;
        memcpy(p.grid[1], "  S           s ", 16);
        snprintf(p.sample_path[5], sizeof(p.sample_path[5]), "%s", "/tmp/some-ride.wav");
        p.reload_epoch[5] = 9;
        ad_shared_write_params(sh, &p);
        CHECK(ad_shared_initialised(sh) == 1, "initialised after write_params");
        AdParams got;
        int ok = ad_shared_read_params(sh, &got);
        CHECK(ok == 1 && got.bpm == 640.0 && got.swing == 0.25 &&
              got.skip_amount == 0.3f && got.silence_amount == 0.02f &&
              got.samples_amount == 0.4f && got.master == 0.75f &&
              got.ceiling == -3.0f && got.playing == 1 && got.seed == 1234u &&
              got.lane_vol[2] == 0.42f &&
              memcmp(got.grid[1], "  S           s ", 16) == 0 &&
              !strcmp(got.sample_path[5], "/tmp/some-ride.wav") &&
              got.reload_epoch[5] == 9,
              "params round-trip (bpm %g seed %u epoch %llu)", got.bpm, (unsigned)got.seed,
              got.reload_epoch[5]);

        /* event ring: FIFO order, types/fields */
        AdEvent e1 = { AD_EV_PAD, 3, 0 }, e2 = { AD_EV_KICK, 64, 0 };
        AdEvent e3 = { AD_EV_SAW, 110, 0 }, e4 = { AD_EV_ALL_OFF, 0, 0 };
        CHECK(ad_shared_push_event(sh, &e1) && ad_shared_push_event(sh, &e2) &&
              ad_shared_push_event(sh, &e3) && ad_shared_push_event(sh, &e4),
              "event ring accepts pad/kick/saw/all-off");
        AdEvent o;
        CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_PAD && o.a == 3, "ring FIFO 1 (pad 3)");
        CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_KICK && o.a == 64, "ring FIFO 2 (kick 64)");
        CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_SAW && o.a == 110, "ring FIFO 3 (saw 110)");
        CHECK(ad_shared_pop_event(sh, &o) && o.type == AD_EV_ALL_OFF, "ring FIFO 4 (all-off)");
        CHECK(!ad_shared_pop_event(sh, &o), "ring empty after drain");

        /* full ring: 64 accepted, the 65th dropped */
        int queued = 0;
        AdEvent fill = { AD_EV_PAD, 0, 0 };
        while (queued < AD_EVENT_RING && ad_shared_push_event(sh, &fill)) queued++;
        CHECK(queued == AD_EVENT_RING, "full ring accepted %d events", queued);
        CHECK(!ad_shared_push_event(sh, &fill), "65th push on a full ring returns 0");
        while (ad_shared_pop_event(sh, &o)) { }
        CHECK(!ad_shared_pop_event(sh, &o), "ring drained clean after overflow");

        ad_shared_close(sh);

        sh = ad_shared_open(path, 0);
        CHECK(sh != NULL, "reopen create=0 on a valid file opens");
        if (sh) {
            AdParams got2;
            CHECK(ad_shared_read_params(sh, &got2) == 1 && got2.bpm == 640.0 &&
                  got2.reload_epoch[5] == 9, "reopen preserves the written params");
            ad_shared_close(sh);
        }
    }

    /* 3. short new-schema (valid) file: extended to mapping size, preset
     * preserved, no backup. */
    CHECK(write_new(path2, 777.0, 4242) == 0, "write short new-schema file");
    {
        AdShared *sh2 = ad_shared_open(path2, 1);
        CHECK(sh2 != NULL, "open short valid file returned non-NULL");
        if (sh2) {
            CHECK(sh2->params.bpm == 777.0, "short params preserved (bpm %.0f)", sh2->params.bpm);
            CHECK(sh2->frames == 4242, "short frames preserved (%llu)", sh2->frames);
            struct stat st;
            CHECK(stat(path2, &st) == 0 && st.st_size == (off_t)AD_SHARED_SIZE,
                  "short file extended to mapping size (%ld)", (long)st.st_size);
            ad_shared_close(sh2);
        }
        CHECK(count_backups(path2) == 0, "valid short file was not backed up");
    }

    /* 4. short corrupt file: backed up & reset to defaults on create=1 */
    {
        int fd = open(path3, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create short corrupt file");
        if (fd >= 0) {
            const char *bad = "XXXXBAD!";
            if (write(fd, bad, 8) != 8) { }
            close(fd);
        }
        AdShared *sh3 = ad_shared_open(path3, 1);
        CHECK(sh3 != NULL, "open short corrupt file returned non-NULL");
        if (sh3) {
            AdParams def;
            ad_params_default(&def);
            CHECK(sh3->magic == AD_SHARED_MAGIC && sh3->schema == AD_SCHEMA &&
                  sh3->params.bpm == def.bpm,
                  "short corrupt file reset to defaults");
            ad_shared_close(sh3);
        }
        CHECK(count_backups(path3) == 1, "short corrupt file backed up (%d)",
              count_backups(path3));
    }

    /* 5. corrupt magic: backed up & reset on create=1 */
    {
        int fd = open(path5, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create corrupt-magic file");
        if (fd >= 0) {
            AdShared bad;
            memset(&bad, 0, sizeof(bad));
            bad.magic = 0xDEADBEEFu;
            bad.schema = AD_SCHEMA;
            ad_params_default(&bad.params);
            bad.params.bpm = 111.0;
            if (write(fd, &bad, sizeof(bad)) != (ssize_t)sizeof(bad)) { }
            close(fd);
        }
        AdShared *sh5 = ad_shared_open(path5, 1);
        CHECK(sh5 != NULL, "open corrupt-magic file returned non-NULL");
        if (sh5) {
            AdParams def;
            ad_params_default(&def);
            CHECK(sh5->magic == AD_SHARED_MAGIC && sh5->schema == AD_SCHEMA &&
                  sh5->params.bpm == def.bpm,
                  "corrupt magic reset to defaults (bpm %.0f)", sh5->params.bpm);
            ad_shared_close(sh5);
        }
        CHECK(count_backups(path5) == 1, "corrupt-magic file backed up (%d)",
              count_backups(path5));
    }

    /* 6. create=0 on a corrupt file: NULL, file byte-for-byte untouched */
    {
        int fd = open(path4, O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(fd >= 0, "create corrupt file for create=0 test");
        if (fd >= 0) {
            const char *bad = "XXXXBAD!XXXXBAD!";
            if (write(fd, bad, 16) != 16) { }
            close(fd);
        }
        unsigned char before[64], after[64];
        long sz_before = 0, sz_after = 0;
        int nb_before = read_file_bytes(path4, before, sizeof(before), &sz_before);
        CHECK(nb_before == 16, "corrupt fixture readable (%d bytes)", nb_before);
        CHECK(ad_shared_open(path4, 0) == NULL, "create=0 on corrupt returns NULL");
        int nb_after = read_file_bytes(path4, after, sizeof(after), &sz_after);
        CHECK(nb_after == 16 && sz_after == sz_before &&
              memcmp(before, after, 16) == 0,
              "create=0 left the corrupt file untouched (size unchanged)");
        CHECK(count_backups(path4) == 0, "create=0 made no backup of the corrupt file");
        AdShared *sh4 = ad_shared_open(path4, 1);
        CHECK(sh4 != NULL && sh4->schema == AD_SCHEMA,
              "create=1 recovers the corrupt file");
        CHECK(count_backups(path4) == 1, "create=1 backed up the corrupt file");
        if (sh4) ad_shared_close(sh4);
    }

    {
        char rm[600];
        snprintf(rm, sizeof(rm), "rm -rf '%s'", dir);
        if (system(rm) != 0) { /* best effort */ }
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
