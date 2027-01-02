/* Power-loss test of ExoFS metadata and data updates. A script of touch, write, cut and rm,
 * on small files and on one of several blocks, runs against the fs worker on an in-memory
 * disk. It is then replayed once for every sector write it performs, with power failing
 * just before that sector (optionally tearing it), and the disk is mounted again. After
 * any power loss the filesystem must mount and hold exactly the files of the state before
 * or after the interrupted operation: nothing lost, nothing duplicated, no file with a
 * mix of old and new.
 * Run: build/fs_power_loss_test <fs image from mkfs_exo.py with small files only> */
#include "fs_server_host.h"

#define MAX_TRACKED 12
#define MAX_BYTES (4 * EXOFS_BLOCK_BYTES)
#define CHUNK FS_MAX_CHUNK
#define BLOCK EXOFS_BLOCK_BYTES

struct file {
    char name[EXOFS_MAX_NAME];
    uint32_t size;
    uint8_t data[MAX_BYTES];
};

struct state {
    uint32_t count;
    struct file files[MAX_TRACKED];
};

/* A write's bytes are its step's own: none of them is what another step wrote there. */
struct step {
    uint32_t op;
    const char *name;
    uint32_t offset, size;
};

static const struct step script[] = {
    {FS_OP_WRITE_END, "a.txt", 0, 18},
    {FS_OP_TOUCH, "c.txt", 0, 0},
    {FS_OP_WRITE, "c.txt", 0, 13},
    {FS_OP_RM, "readme.txt", 0, 0}, /* first inode: every later one moves */
    {FS_OP_WRITE_END, "b.txt", 0, 1},
    {FS_OP_WRITE_END, "b.txt", 0, 700}, /* two sectors */
    {FS_OP_WRITE, "b.txt", 100, 50},    /* in the middle of them, */
    {FS_OP_WRITE, "b.txt", 512, 50},    /* and from where the second begins */
    {FS_OP_RM, "a.txt", 0, 0},
    {FS_OP_TOUCH, "h.txt", 0, 0},
    {FS_OP_WRITE, "h.txt", 0, 1},
    {FS_OP_WRITE, "n.txt", 0, 15},      /* no such file: made and written in one */
    {FS_OP_RM, "c.txt", 0, 0},
    {FS_OP_WRITE, "h.txt", 1, CHUNK},   /* h grows to four blocks, */
    {FS_OP_WRITE, "h.txt", 1 + CHUNK, CHUNK}, /* cut short at the first one's end */
    {FS_OP_WRITE, "h.txt", BLOCK, CHUNK},
    {FS_OP_WRITE, "n.txt", 15, 3000},   /* takes a block between h's */
    {FS_OP_WRITE, "h.txt", BLOCK + CHUNK, BLOCK - CHUNK},
    {FS_OP_WRITE, "h.txt", 2 * BLOCK, CHUNK},
    {FS_OP_WRITE, "h.txt", 2 * BLOCK + CHUNK, BLOCK - CHUNK},
    {FS_OP_WRITE, "h.txt", 3 * BLOCK, 10},
    {FS_OP_WRITE, "h.txt", 0, 600},     /* its first block, */
    {FS_OP_WRITE, "h.txt", BLOCK + 300, 1000}, /* one in the middle, */
    {FS_OP_WRITE, "h.txt", 3 * BLOCK + 5, 5},  /* and its last, each replaced */
    {FS_OP_WRITE_END, "h.txt", BLOCK + 20, 30}, /* and two let go behind a new end */
    {FS_OP_WRITE_END, "h.txt", 700, 0},  /* cut, with nothing written */
    {FS_OP_WRITE, "h.txt", 700, 900},    /* what was cut off does not come back */
    {FS_OP_WRITE_END, "n.txt", 0, 0},    /* to nothing */
    {FS_OP_WRITE_END, "m.txt", 0, 0},    /* made empty */
    {FS_OP_RM, "h.txt", 0, 0},
};
#define STEPS (sizeof(script) / sizeof(script[0]))

static uint8_t pristine[sizeof(disk)];
static struct state states[STEPS + 1];

static const uint8_t *step_bytes(const struct step *step) {
    static uint8_t bytes[CHUNK];
    uint32_t number = (uint32_t)(step - script);
    for (uint32_t i = 0; i < step->size; i++) bytes[i] = (uint8_t)(1 + (i * 7 + number * 31 + i / 251) % 255);
    return bytes;
}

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
        if (!file) { /* A write makes a missing file. */
            apply(state, &(struct step){FS_OP_TOUCH, step->name, 0, 0});
            file = find_file(state, step->name);
        }
        uint32_t room = BLOCK - step->offset % BLOCK, take = step->size < room ? step->size : room;
        assert(step->offset <= file->size && step->offset + take <= MAX_BYTES);
        memcpy(file->data + step->offset, step_bytes(step), take);
        uint32_t end = step->offset + take;
        if (step->op == FS_OP_WRITE_END || end > file->size) file->size = end;
    }
}

/* Mount the disk and compare it with `expected`; NULL if they are the same. */
static const char *mismatch(const struct state *expected) {
    static char reason[160];
    static uint8_t bytes[MAX_BYTES];
    if (!mount_disk()) return "does not mount";
    if (on_disk.file_count != expected->count) {
        snprintf(reason, sizeof(reason), "%u files, expected %u", on_disk.file_count, expected->count);
        return reason;
    }
    for (uint32_t i = 0; i < expected->count; i++) {
        const struct file *file = &expected->files[i];
        const struct exofs_entry *entry = file_on_disk(file->name);
        if (!entry) {
            snprintf(reason, sizeof(reason), "%s is missing", file->name);
            return reason;
        }
        if (entry->byte_size != file->size) {
            snprintf(reason, sizeof(reason), "%s has size %u, expected %u", file->name,
                     entry->byte_size, file->size);
            return reason;
        }
        read_on_disk(entry, bytes);
        if (memcmp(bytes, file->data, file->size) != 0) {
            snprintf(reason, sizeof(reason), "%s has the wrong bytes for its size", file->name);
            return reason;
        }
    }
    return NULL;
}

static void capture(struct state *state) {
    assert(mount_disk() && on_disk.file_count <= MAX_TRACKED);
    state->count = on_disk.file_count;
    for (uint32_t i = 0; i < on_disk.file_count; i++) {
        struct file *file = &state->files[i];
        memset(file, 0, sizeof(*file));
        assert(on_disk.entries[i].byte_size <= MAX_BYTES);
        strcpy(file->name, on_disk.entries[i].name);
        file->size = on_disk.entries[i].byte_size;
        read_on_disk(&on_disk.entries[i], file->data);
    }
}

/* True if the step completed and reported success; false once power has failed. */
static bool run_step(const struct step *step, bool async) {
    fill_slot(0, step->op, step->name, 0, step->offset, step->size ? step_bytes(step) : NULL, step->size);
    if (async) {
        assert(process_async_slot(0) == ROUTED_DONE);
        if (outstanding[0]) complete(0, 0);
    } else {
        assert(process_routed_slot(0)); /* as on a disk without asynchronous requests: the worker blocks */
    }
    return reply(0)->status == 0 && !power_lost;
}

static void restart(uint64_t budget, bool async) {
    memcpy(disk, pristine, disk_used); /* behind it both are zero */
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
        memory_is_disk();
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
        if (failures++ < 4)
            printf("  %s%s, power lost before sector write %llu, during step %zu (%s %s):\n"
                   "    not the state before it (%s) nor the state after it (%s)\n",
                   async ? "async" : "sync", tear ? ", torn sector" : "",
                   (unsigned long long)cut, step,
                   script[step].op == FS_OP_RM ? "rm" :
                   script[step].op == FS_OP_TOUCH ? "touch" : script[step].size ? "write" : "cut",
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
