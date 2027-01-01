/* tools/cli_push_check.c - the CLI's live pad injection, end to end.
 *
 *   tools/cli_push_check [PATH-TO-autodrums]
 *
 * `autodrums --push-pad N` / `--push-kick` / `--push-saw` / `--push-all-off`
 * are how a private-host or scripted run drives the drum machine without a
 * window: they queue into the same shared-file ring the plugin drains at
 * the start of every audio chunk.  This check runs the real binary against
 * a throwaway $AUTODRUMS_SHARED and pops the ring through the shared API,
 * so the shared path resolution and the event encoding are exercised
 * together.  Hermetic: nothing here opens the session's shared file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../src/autodrums_shared.h"

static int checks = 0, failures = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } \
    else { printf("PASS "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* Run the CLI with the scratch shared file in its environment.  `args` is
 * the argument tail ("" for none), e.g. "--push-pad 3". */
static int run_cli(const char *bin, const char *shared, const char *args)
{
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "AUTODRUMS_SHARED='%s' '%s' %s >/dev/null 2>&1",
             shared, bin, args);
    const int st = system(cmd);
    if (st == -1) return -1;
    if (!WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

int main(int argc, char **argv)
{
    const char *bin = (argc > 1) ? argv[1] : "./autodrums";

    char tmp[] = "/tmp/ad-push-XXXXXX";
    if (!mkdtemp(tmp)) { perror("mkdtemp"); return 1; }
    char shared[512], lock[600];
    snprintf(shared, sizeof(shared), "%s/autodrums.shared", tmp);
    snprintf(lock, sizeof(lock), "%s.lock", shared);
    setenv("AUTODRUMS_SHARED", shared, 1);

    /* Before anything is pushed the ring must be empty: a "pass" here cannot
     * come from a stale file, because the file is ours and new. */
    AdShared *sh = ad_shared_open(shared, 1);
    CHECK(sh != NULL, "opened the scratch shared file %s", shared);
    if (!sh) return 1;
    AdEvent ev;
    CHECK(ad_shared_pop_event(sh, &ev) == 0, "the fresh ring is not empty");
    ad_shared_close(sh);

    /* Inline pop helper macro would hide the event; do it explicitly. */
    CHECK(run_cli(bin, shared, "--push-pad 3") == 0,
          "--push-pad 3 exits 0 (%s)", bin);
    sh = ad_shared_open(shared, 0);
    CHECK(sh != NULL, "reopened %s", shared);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0, "the ring holds no event after --push-pad 3");
    CHECK(ev.type == AD_EV_PAD, "queued event type %u (want PAD %d)", (unsigned)ev.type, (int)AD_EV_PAD);
    CHECK(ev.a == 3u, "queued pad %u (want 3)", (unsigned)ev.a);
    CHECK(ad_shared_pop_event(sh, &ev) == 0, "exactly one event queued by --push-pad 3");
    ad_shared_close(sh);
    printf("ok  --push-pad 3 queued one PAD (a=%u)\n", (unsigned)ev.a);

    CHECK(run_cli(bin, shared, "--push-kick") == 0, "--push-kick exits 0 (%s)", bin);
    sh = ad_shared_open(shared, 0);
    CHECK(sh != NULL, "reopened %s after kick", shared);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0, "the ring holds no event after --push-kick");
    CHECK(ev.type == AD_EV_KICK && ev.a == 0u,
          "queued kick type %u a %u (want KICK %d a 0)", (unsigned)ev.type, (unsigned)ev.a, (int)AD_EV_KICK);
    CHECK(ad_shared_pop_event(sh, &ev) == 0, "exactly one event queued by --push-kick");
    ad_shared_close(sh);
    printf("ok  --push-kick queued one KICK (a=0 => full velocity)\n");

    CHECK(run_cli(bin, shared, "--push-kick 64") == 0, "--push-kick 64 exits 0");
    sh = ad_shared_open(shared, 0);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0 && ev.type == AD_EV_KICK && ev.a == 64u,
          "--push-kick 64 queued KICK a=64 (got type %u a %u)", (unsigned)ev.type, (unsigned)ev.a);
    ad_shared_close(sh);

    CHECK(run_cli(bin, shared, "--push-saw") == 0, "--push-saw exits 0");
    sh = ad_shared_open(shared, 0);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0 && ev.type == AD_EV_SAW && ev.a == 0u,
          "--push-saw queued SAW a=0 (got type %u a %u)", (unsigned)ev.type, (unsigned)ev.a);
    ad_shared_close(sh);

    CHECK(run_cli(bin, shared, "--push-saw 110") == 0, "--push-saw 110 exits 0");
    sh = ad_shared_open(shared, 0);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0 && ev.type == AD_EV_SAW && ev.a == 110u,
          "--push-saw 110 queued SAW a=110 (got type %u a %u)", (unsigned)ev.type, (unsigned)ev.a);
    ad_shared_close(sh);
    printf("ok  --push-saw [HZ] queued SAW events\n");

    CHECK(run_cli(bin, shared, "--push-all-off") == 0, "--push-all-off exits 0 (%s)", bin);
    sh = ad_shared_open(shared, 0);
    CHECK(sh != NULL, "reopened %s after all-off", shared);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(ad_shared_pop_event(sh, &ev) != 0, "the ring holds no event after --push-all-off");
    CHECK(ev.type == AD_EV_ALL_OFF, "queued event type %u (want ALL_OFF %d)",
          (unsigned)ev.type, (int)AD_EV_ALL_OFF);
    CHECK(ad_shared_pop_event(sh, &ev) == 0, "exactly one event queued by --push-all-off");
    ad_shared_close(sh);
    printf("ok  --push-all-off queued one ALL_OFF\n");

    /* Out-of-range pad/velocity are refused and queue nothing. */
    CHECK(run_cli(bin, shared, "--push-pad 9") != 0, "--push-pad 9 was accepted");
    CHECK(run_cli(bin, shared, "--push-kick 200") != 0, "--push-kick 200 was accepted");
    sh = ad_shared_open(shared, 0);
    CHECK(sh != NULL, "reopened %s after refused pushes", shared);
    if (sh) {
        CHECK(ad_shared_pop_event(sh, &ev) == 0, "a refused push still queued an event");
        ad_shared_close(sh);
    }
    printf("ok  --push-pad 9 / --push-kick 200 are refused and queue nothing\n");

    unlink(shared); unlink(lock); rmdir(tmp);

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
