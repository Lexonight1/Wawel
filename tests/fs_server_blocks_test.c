/* Host test of what the fs worker does to files: writes at any offset, cuts, files of many
 * blocks, a full shard and a full table, who may do what. Forty thousand requests chosen at
 * random go to the worker and to a model here that keeps each file as plain bytes, and
 * every answer must be the one the model gives. The disk fails now and then, and the
 * worker is started again now and then, and neither may change a file. Then a disk of an
 * older format, which may be read and nothing else.
 * Run: build/fs_server_blocks_test <EXOFS004 image, 8 shards> <EXOFS003 image> <a file in it> */
#include "fs_server_host.h"

#define BLOCK EXOFS_BLOCK_BYTES
#define SHARDS 8U
#define SHARD_BLOCKS (EXOFS_BLOCKS / SHARDS)
#define SHARD_FILES (EXOFS_MAX_FILES / SHARDS)
#define NAMES (SHARD_FILES + 2) /* more than there is room for */

static struct model_file {
    char name[EXOFS_MAX_NAME];
    bool exists;
    uint64_t owner;
    uint32_t size;
    uint8_t *bytes; /* room for the whole shard */
} files[NAMES];

static uint64_t random_state = 88172645463325252ULL;
static uint32_t pick(uint32_t below) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)((random_state >> 20) % below);
}

static uint32_t blocks_used(void) {
    uint32_t used = 0;
    for (uint32_t i = 0; i < NAMES; i++)
        if (files[i].exists) used += (files[i].size + BLOCK - 1) / BLOCK;
    return used;
}
static uint32_t files_there(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < NAMES; i++) count += files[i].exists;
    return count;
}

/* One request from beginning to end, by either way through the worker; the answer. A disk
 * that fails does so for the data if `data_fails`, and for the table if `table_fails`. */
static const struct exo_fs_desc *ask(uint32_t op, const char *name, uint64_t uid, uint32_t offset,
                                     const void *data, uint32_t length, bool data_fails, bool table_fails) {
    uint32_t slot = pick(EXO_FS_POOL_SLOTS);
    memset(pool[slot], 0xEE, sizeof(pool[slot])); /* what an earlier request left */
    fill_slot(slot, op, name, uid, offset, data, length);
    fail_sync_write = table_fails;
    if (!data_fails && pick(3) == 0) {
        assert(process_routed_slot(slot));
    } else {
        assert(process_async_slot(slot) == ROUTED_DONE);
        if (outstanding[slot]) complete(slot, data_fails ? BLOCK_ASYNC_EIO : 0);
    }
    fail_sync_write = false;
    const struct exo_fs_desc *answer = reply(slot);
    assert(async_count == 0 && !async_write_pending);
    return answer;
}

static uint32_t slot_of(const struct exo_fs_desc *answer) { return (uint32_t)(answer - channel.slots); }

static bool may(const struct model_file *file, uint64_t uid) { return uid == 0 || uid == file->owner; }

/* Read a file through the worker, from `from` on, and compare. An answer may be shorter
 * than it could be, never empty before the end. */
static void check_file(const struct model_file *file, uint32_t from) {
    for (uint32_t at = from; at < file->size;) {
        const struct exo_fs_desc *answer = ask(FS_OP_READ, file->name, file->owner, at, NULL, 0, false, false);
        assert(answer->status == 0 && answer->total_size == file->size);
        assert(answer->length && answer->length <= FS_MAX_CHUNK && answer->length <= file->size - at);
        assert(memcmp(pool[slot_of(answer)], file->bytes + at, answer->length) == 0);
        at += answer->length;
    }
    const struct exo_fs_desc *end = ask(FS_OP_READ, file->name, file->owner, file->size, NULL, 0, false, false);
    assert(end->status == 0 && end->length == 0 && end->total_size == file->size);
}

static void step_write(struct model_file *file, uint64_t uid) {
    static uint8_t data[FS_MAX_CHUNK];
    uint32_t size = file->exists ? file->size : 0;
    uint32_t offset = pick(4) ? size : pick(8) ? pick(size + 1) : size + 1 + pick(5000);
    uint32_t length = pick(10) == 0 ? 0 : pick(3) ? FS_MAX_CHUNK : 1 + pick(FS_MAX_CHUNK);
    /* An end that cuts something off is rare, or no file would ever grow long. */
    bool ends = offset + length >= size ? pick(4) == 0 : pick(50) == 0;
    for (uint32_t i = 0; i < length; i++) data[i] = (uint8_t)pick(256);
    bool data_fails = pick(60) == 0, table_fails = pick(60) == 0;

    uint32_t room = BLOCK - offset % BLOCK, take = length < room ? length : room;
    uint32_t end = ends || offset + take > size ? offset + take : size;
    /* New bytes go to a free block, but for those that start a sector behind the end. */
    bool in_place = offset == size && size % SECTOR_SIZE == 0 && size % BLOCK != 0;
    bool changes = !file->exists || take || end != size;
    int32_t expected = file->exists && !may(file, uid) ? FS_ERR_ACCESS :
                       offset > size ? -1 :
                       !changes ? 0 :
                       !file->exists && uid == EXOFS_NOBODY_PRINCIPAL ? FS_ERR_ACCESS :
                       !file->exists && files_there() == SHARD_FILES ? -1 :
                       take && !in_place && blocks_used() == SHARD_BLOCKS ? -1 :
                       (take && data_fails) || table_fails ? -1 : 0;
    const struct exo_fs_desc *answer = ask(ends ? FS_OP_WRITE_END : FS_OP_WRITE, file->name, uid, offset,
                                           data, length, data_fails, table_fails);
    assert(answer->status == expected);
    if (expected != 0) return;
    assert(answer->length == take && answer->total_size == end);
    if (!file->exists) {
        file->exists = true;
        file->owner = uid;
    }
    memcpy(file->bytes + offset, data, take);
    file->size = end;
}

static void step_list(uint64_t uid) {
    const struct exo_fs_desc *answer = ask(FS_OP_LS, "", uid, 0, NULL, 0, false, false);
    const struct exo_fs_dir_entry *entries = (const void *)pool[slot_of(answer)];
    uint32_t count = answer->length / sizeof(*entries), expected = 0;
    assert(answer->status == 0 && answer->length % sizeof(*entries) == 0);
    for (uint32_t i = 0; i < NAMES; i++) {
        if (!files[i].exists || !may(&files[i], uid)) continue;
        expected++;
        uint32_t found = 0;
        for (uint32_t j = 0; j < count; j++)
            found += strcmp(entries[j].name, files[i].name) == 0 && entries[j].byte_size == files[i].size;
        assert(found == 1);
    }
    assert(count == expected);
}

static void random_requests(void) {
    static const uint64_t users[] = {0, 1000, 1001, EXOFS_NOBODY_PRINCIPAL};
    uint32_t full = 0, table_full = 0, longest = 0;
    for (uint32_t step = 0; step < 40000; step++) {
        struct model_file *file = &files[pick(NAMES)];
        uint64_t uid = file->exists && pick(5) ? file->owner : users[pick(4)];
        uint32_t kind = pick(1000);
        if (kind < 850) {
            step_write(file, uid);
        } else if (kind < 940) {
            if (!file->exists) {
                assert(ask(FS_OP_READ, file->name, 0, 0, NULL, 0, false, false)->status == -1);
            } else if (!may(file, uid)) {
                assert(ask(FS_OP_READ, file->name, uid, 0, NULL, 0, false, false)->status == FS_ERR_ACCESS);
            } else {
                check_file(file, pick(file->size + 1));
            }
        } else if (kind < 960) {
            bool fails = pick(10) == 0;
            int32_t expected = uid == EXOFS_NOBODY_PRINCIPAL ? FS_ERR_ACCESS :
                               file->exists || files_there() == SHARD_FILES || fails ? -1 : 0;
            assert(ask(FS_OP_TOUCH, file->name, uid, 0, NULL, 0, false, fails)->status == expected);
            if (expected == 0) {
                file->exists = true;
                file->owner = uid;
                file->size = 0;
            }
        } else if (kind < 965) {
            bool fails = pick(10) == 0;
            int32_t expected = !file->exists ? -1 : !may(file, uid) ? FS_ERR_ACCESS : fails ? -1 : 0;
            assert(ask(FS_OP_RM, file->name, uid, 0, NULL, 0, false, fails)->status == expected);
            if (expected == 0) file->exists = false;
        } else if (kind < 990) {
            step_list(uid);
        } else {
            if (kind == 999) start_worker();
            if (!directory_loaded) step_list(0);
            memory_is_disk(); /* and the map leaks no block: a mount checks it */
            assert(on_disk.file_count == files_there());
        }
        full += blocks_used() == SHARD_BLOCKS;
        table_full += files_there() == SHARD_FILES;
        for (uint32_t i = 0; i < NAMES; i++)
            if (files[i].exists && files[i].size > longest) longest = files[i].size;
    }
    for (uint32_t i = 0; i < NAMES; i++)
        if (files[i].exists) check_file(&files[i], 0);
    printf("random requests: the shard was full after %u of them, its table after %u, the longest file had %u bytes\n",
           full, table_full, longest);
    assert(full > 100 && table_full > 100 && longest > 100 * BLOCK);
}

/* A file that grows alone lies in one piece, and a read across two of its blocks is then
 * answered whole. One whose next block lies elsewhere is answered up to there. */
static void test_where_blocks_lie(void) {
    for (uint32_t i = 0; i < NAMES; i++)
        if (files[i].exists) assert(ask(FS_OP_RM, files[i].name, 0, 0, NULL, 0, false, false)->status == 0);
    static uint8_t data[FS_MAX_CHUNK];
    memset(data, 'x', sizeof(data));
    const char *name = files[0].name;
    for (uint32_t at = 0; at < 3 * BLOCK;)
        at += ask(FS_OP_WRITE, name, 0, at, data, sizeof(data), false, false)->length;
    assert(mount_disk());
    uint32_t first = exofs_lba_block(file_on_disk(name)->start_lba);
    for (uint32_t i = 0; i < 3; i++)
        assert(exofs_file_block(&on_disk, file_on_disk(name), i) == first + i);
    assert(ask(FS_OP_READ, name, 0, BLOCK - 200, NULL, 0, false, false)->length == FS_MAX_CHUNK);

    assert(ask(FS_OP_WRITE_END, name, 0, 0, NULL, 0, false, false)->status == 0);
    memory_is_disk(); /* an empty file has no place, or the disk would not mount */
    assert(size_on_disk(name) == 0);
    assert(ask(FS_OP_WRITE, name, 0, 0, data, FS_MAX_CHUNK, false, false)->status == 0);
    assert(ask(FS_OP_WRITE, name, 0, FS_MAX_CHUNK, data, 512, false, false)->length == 512); /* one whole block */
    assert(ask(FS_OP_WRITE, name, 0, BLOCK, data, 100, false, false)->status == 0);
    assert(ask(FS_OP_READ, name, 0, BLOCK - 200, NULL, 0, false, false)->length == 300);
    assert(ask(FS_OP_WRITE, name, 0, 0, data, 1, false, false)->status == 0); /* the first block moves away */
    const struct exo_fs_desc *answer = ask(FS_OP_READ, name, 0, BLOCK - 200, NULL, 0, false, false);
    assert(answer->status == 0 && answer->length == 200 && answer->total_size == BLOCK + 100);
}

/* With no block left a write makes no file, and nothing of it stays; an empty one it does. */
static void test_a_file_when_the_disk_is_full(void) {
    static uint8_t data[FS_MAX_CHUNK];
    const char *large = files[0].name, *new = files[1].name;
    assert(ask(FS_OP_WRITE_END, large, 0, 0, NULL, 0, false, false)->status == 0);
    uint32_t size = 0;
    const struct exo_fs_desc *answer;
    while ((answer = ask(FS_OP_WRITE, large, 0, size, data, sizeof(data), false, false))->status == 0)
        size += answer->length;
    assert(size == SHARD_BLOCKS * BLOCK);
    assert(ask(FS_OP_WRITE, new, 0, 0, data, 1, false, false)->status == -1);
    assert(ask(FS_OP_READ, new, 0, 0, NULL, 0, false, false)->status == -1);
    assert(ask(FS_OP_WRITE, new, 0, 0, NULL, 0, false, false)->status == 0);
    memory_is_disk();
    assert(on_disk.file_count == 2 && size_on_disk(new) == 0 && size_on_disk(large) == (int64_t)size);
}

/* The name of another shard's file is refused, with an answer that says so. */
static void test_another_shards_name(void) {
    char name[EXOFS_MAX_NAME] = "a";
    uint32_t shard;
    while (exofs_route_shard(name, SHARDS, &shard) && shard == my_shard_id) name[0]++;
    for (uint32_t op = FS_OP_READ; op <= FS_OP_RM; op++)
        assert(ask(op, name, 0, 0, "x", 1, false, false)->status == -22);
    assert(ask(FS_OP_WRITE_END, name, 0, 0, "x", 1, false, false)->status == -22);
}

static void test_an_older_disk(const char *image, const char *original) {
    static uint8_t bytes[16384], before[EXOFS_SECTORS * SECTOR_SIZE];
    FILE *file = fopen(original, "rb");
    uint32_t size = file ? (uint32_t)fread(bytes, 1, sizeof(bytes), file) : 0;
    assert(size > 2 * FS_MAX_CHUNK);
    fclose(file);
    load_disk(image);
    memcpy(before, disk, sizeof(before));
    my_shard_id = 0;
    my_shard_count = 1;
    start_worker();
    struct model_file there = {.name = "long.txt", .exists = true, .size = size, .bytes = bytes};
    check_file(&there, 0);
    check_file(&there, 777);
    assert(directory.readonly);
    for (uint32_t op = FS_OP_TOUCH; op <= FS_OP_RM; op++)
        for (int exists = 0; exists < 2; exists++)
            assert(ask(op, exists ? "long.txt" : "new.txt", 0, 0, "x", op == FS_OP_WRITE, false, false)->status ==
                   FS_ERR_READONLY);
    assert(ask(FS_OP_WRITE_END, "long.txt", 0, 0, NULL, 0, false, false)->status == FS_ERR_READONLY);
    assert(memcmp(before, disk, sizeof(before)) == 0);
}

int main(int argc, char **argv) {
    assert(argc == 4);
    load_disk(argv[1]);
    my_shard_id = 5; /* readme.txt is another's */
    my_shard_count = SHARDS;
    for (uint32_t i = 0, number = 0; i < NAMES; number++) {
        uint32_t shard;
        snprintf(files[i].name, sizeof(files[i].name), "file%u", number);
        assert(exofs_route_shard(files[i].name, SHARDS, &shard));
        if (shard != my_shard_id) continue;
        files[i].bytes = calloc(SHARD_BLOCKS + 2, BLOCK);
        assert(files[i++].bytes);
    }
    start_worker();
    assert(size_on_disk("readme.txt") == -1 && on_disk.file_count == 0);
    test_another_shards_name();
    random_requests();
    test_where_blocks_lie();
    test_a_file_when_the_disk_is_full();
    for (uint32_t i = 0; i < NAMES; i++) free(files[i].bytes);
    test_an_older_disk(argv[2], argv[3]);
    return 0;
}
