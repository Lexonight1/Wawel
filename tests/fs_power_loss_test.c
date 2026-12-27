/* Power-loss test of ExoFS metadata and data updates. A script of touch, write and rm
 * runs against the fs worker on an in-memory disk. It is then replayed once for every
 * sector write it performs, with power failing just before that sector (optionally
 * tearing it), and the disk is mounted again. After any power loss the filesystem must
 * mount and hold exactly the files of the state before or after the interrupted
 * operation: nothing lost, nothing duplicated, no file with a mix of old and new.
 * (A write that creates its file may also stop at the new, still empty file.)
 * Run: build/fs_power_loss_test <fs image from mkfs_exo.py with small files only> */
#include "fs_server_host.h"

#define MAX_TRACKED 12

struct file {
    char name[EXOFS_MAX_NAME];
    uint32_t size;
    uint8_t data[SECTOR_SIZE];
};

struct state {
    uint32_t count;
    struct file files[MAX_TRACKED];
};

struct step {
    uint32_t op;
    const char *name;
    const char *data;
};

static const char long_text[] =
    "a longer body, so the new size differs from the old one in both directions and a "
    "reader that paired these bytes with the old length, or the old bytes with this "
    "length, would notice. a longer body, so the new size differs from the old one.";

static const struct step script[] = {
    {FS_OP_WRITE, "a.txt", "first rewrite of a"},
    {FS_OP_TOUCH, "c.txt", NULL},
    {FS_OP_WRITE, "c.txt", "contents of c"},
    {FS_OP_RM, "readme.txt", NULL}, /* first inode: every later one moves */
    {FS_OP_WRITE, "b.txt", "x"},
    {FS_OP_WRITE, "b.txt", long_text},
    {FS_OP_RM, "a.txt", NULL},
    {FS_OP_TOUCH, "h.txt", NULL},
    {FS_OP_WRITE, "h.txt", "h"},
    {FS_OP_RM, "g.txt", NULL},
    {FS_OP_WRITE, "n.txt", "made by a write"}, /* no such file: created, then written */
    {FS_OP_RM, "c.txt", NULL},
};
#define STEPS (sizeof(script) / sizeof(script[0]))

static uint8_t pristine[sizeof(disk)];
static struct state states[STEPS + 1];

static struct file *find_file(struct state *state, const char *name) {
    for (uint32_t i = 0; i < state->count; i++)
        if (strcmp(state->files[i].name, name) == 0) return &state->files[i];
    return NULL;
}

/* What the step does to a correct filesystem. */
static void apply(struct state *state, const struct step *step) {
    struct file *file = find_file(state, step->name);
    if (step->op == FS_OP_RM) {
        assert(file);
        *file = state->files[--state->count];
    } else if (step->op == FS_OP_TOUCH) {
        assert(!file && state->count < MAX_TRACKED);
        file = &state->files[state->count++];
        memset(file, 0, sizeof(*file));
        strcpy(file->name, step->name);
    } else {
        if (!file) { /* A write creates a missing file first. */
            apply(state, &(struct step){FS_OP_TOUCH, step->name, NULL});
            file = find_file(state, step->name);
        }
        file->size = (uint32_t)strlen(step->data);
        memset(file->data, 0, sizeof(file->data));
        memcpy(file->data, step->data, file->size);
    }
}

/* Mount the disk and compare it with `expected`; NULL if they are the same. */
static const char *mismatch(const struct state *expected) {
    static char reason[160];
    struct exofs_directory dir;
    if (!read_superblock(&dir)) return "does not mount";
    if (dir.file_count != expected->count) {
        snprintf(reason, sizeof(reason), "%u files, expected %u", dir.file_count,
                 expected->count);
        return reason;
    }
    for (uint32_t i = 0; i < expected->count; i++) {
        const struct file *file = &expected->files[i];
        int index = find_entry(&dir, file->name);
        if (index < 0) {
            snprintf(reason, sizeof(reason), "%s is missing", file->name);
            return reason;
        }
        const struct exofs_entry *entry = &dir.entries[index];
        if (entry->byte_size != file->size) {
            snprintf(reason, sizeof(reason), "%s has size %u, expected %u", file->name,
                     entry->byte_size, file->size);
            return reason;
        }
        if (memcmp(sectors(entry->start_lba, 1), file->data, file->size) != 0) {
            snprintf(reason, sizeof(reason), "%s has the wrong bytes for its size", file->name);
            return reason;
        }
    }
    return NULL;
}

static void capture(struct state *state) {
    struct exofs_directory dir;
    assert(read_superblock(&dir) && dir.file_count <= MAX_TRACKED);
    state->count = dir.file_count;
    for (uint32_t i = 0; i < dir.file_count; i++) {
        struct file *file = &state->files[i];
        memset(file, 0, sizeof(*file));
        assert(dir.entries[i].byte_size <= SECTOR_SIZE);
        strcpy(file->name, dir.entries[i].name);
        file->size = dir.entries[i].byte_size;
        memcpy(file->data, sectors(dir.entries[i].start_lba, 1), file->size);
    }
}

/* True if the step completed and reported success; false once power has failed. */
static bool run_step(const struct step *step, bool async) {
    if (async) {
        assert(request(0, step->op, step->name, step->data) == ROUTED_DONE);
        if (outstanding[0]) complete(0, 0);
    } else {
        assert(request_sync(0, step->op, step->name, step->data));
    }
    return reply(0)->status == 0 && !power_lost;
}

static void restart(uint64_t budget, bool async) {
    memcpy(disk, pristine, sizeof(disk));
    power_budget = budget;
    power_lost = false;
    start_worker();
    if (!async) disk_cq = NULL;
}

static unsigned check_every_power_loss(bool async, bool tear) {
    tear_on_power_loss = tear;
    restart(UINT64_MAX, async);
    for (size_t i = 0; i < STEPS; i++) {
        assert(run_step(&script[i], async));
        const char *why = mismatch(&states[i + 1]);
        if (why) {
            printf("step %zu without any power loss: %s\n", i, why);
            exit(1);
        }
    }
    uint64_t sector_writes = UINT64_MAX - power_budget;

    unsigned failures = 0;
    for (uint64_t cut = 0; cut < sector_writes; cut++) {
        restart(cut, async);
        size_t step = 0;
        while (step < STEPS && run_step(&script[step], async)) step++;
        assert(power_lost && step < STEPS);
        power_budget = UINT64_MAX;
        power_lost = false;
        start_worker();
        char before[160];
        const char *why = mismatch(&states[step]);
        if (!why) continue;
        snprintf(before, sizeof(before), "%s", why);
        why = mismatch(&states[step + 1]);
        if (!why) continue;
        if (script[step].op == FS_OP_WRITE && !find_file(&states[step], script[step].name)) {
            /* A creating write is two commits; the empty file in between is a state too. */
            struct state created = states[step];
            apply(&created, &(struct step){FS_OP_TOUCH, script[step].name, NULL});
            if (!mismatch(&created)) continue;
        }
        if (failures++ < 4)
            printf("  %s%s, power lost before sector write %llu, during step %zu (%s %s):\n"
                   "    not the state before it (%s) nor the state after it (%s)\n",
                   async ? "async" : "sync", tear ? ", torn sector" : "",
                   (unsigned long long)cut, step,
                   script[step].op == FS_OP_RM ? "rm" :
                   script[step].op == FS_OP_TOUCH ? "touch" : "write",
                   script[step].name, before, why);
    }
    printf("%-5s %-12s %3llu power-loss points, %u left the filesystem in neither state\n",
           async ? "async" : "sync", tear ? "torn sector" : "clean cut",
           (unsigned long long)sector_writes, failures);
    return failures;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    load_disk(argv[1]);
    memcpy(pristine, disk, sizeof(disk));
    start_worker();
    capture(&states[0]);
    for (size_t i = 0; i < STEPS; i++) {
        states[i + 1] = states[i];
        apply(&states[i + 1], &script[i]);
    }

    unsigned failures = 0;
    for (int async = 0; async <= 1; async++)
        for (int tear = 0; tear <= 1; tear++)
            failures += check_every_power_loss(async, tear);
    return failures ? 1 : 0;
}
