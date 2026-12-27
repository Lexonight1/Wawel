/* Host test of the fs worker's async read/write overlap rules (process_async_slot and
 * drain_block_cq in fs_server.c). The disk is an ExoFS image in memory; async requests
 * are recorded by a fake sys_block_submit and completed by hand, so every interleaving
 * here is deterministic. Run: build/fs_server_async_test <fs image from mkfs_exo.py> */
#include "fs_server_host.h"

/* A read that begins inside a sector gets its bytes at the start of its buffer, and a
 * write shorter than a sector leaves nothing of what was in the router's page before on
 * the disk behind it. */
static void test_offsets_and_tails(void) {
    channel.slots[0] = (struct exo_fs_desc){.sequence = 1, .op = FS_OP_READ, .status = -1, .offset = 2};
    strcpy(channel.slots[0].name, "a.txt");
    assert(process_async_slot(0) == ROUTED_DONE);
    complete(0, 0);
    assert(reply(0)->status == 0 && channel.slots[0].length == 3 &&
           channel.slots[0].total_size == 5 && memcmp(pool[0], "pha", 3) == 0);

    memset(pool[1], 'J', SECTOR_SIZE); /* what an earlier request left in the page */
    assert(request(1, FS_OP_WRITE, "a.txt", "alpha") == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0 && size_on_disk("a.txt") == 5);
    struct exofs_directory dir;
    assert(read_superblock(&dir));
    const uint8_t *sector = sectors(dir.entries[find_entry(&dir, "a.txt")].start_lba, 1);
    assert(memcmp(sector, "alpha", 5) == 0);
    for (uint32_t i = 5; i < SECTOR_SIZE; i++) assert(sector[i] == 0);
}

static void test_overlap_and_exclusion(void) {
    char fresh[301];
    memset(fresh, 'w', 300);
    fresh[300] = '\0';

    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE && outstanding[0]);
    /* A file in use is not written. */
    assert(request(1, FS_OP_WRITE, "a.txt", "clash") == ROUTED_DEFER && !outstanding[1]);
    /* Another file is written while the read is in flight. */
    assert(request(1, FS_OP_WRITE, "b.txt", fresh) == ROUTED_DONE && outstanding[1]);
    assert(submitted[1].flags == BLOCK_REQ_WRITE && submitted[1].sector_count == 1);
    /* One write per worker. */
    assert(request(2, FS_OP_WRITE, "readme.txt", "second") == ROUTED_DEFER);
    /* A file being written is not read; any other file is. */
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DEFER && !outstanding[2]);
    assert(request(2, FS_OP_READ, "readme.txt", NULL) == ROUTED_DONE && outstanding[2]);
    /* Metadata operations wait for everything. */
    assert(request(3, FS_OP_LS, "", NULL) == ROUTED_DEFER);
    assert(async_count == 3);
    no_reply();

    /* The size is committed only when the data write completes. */
    assert(size_on_disk("b.txt") == 5);
    complete(1, 0);
    assert(reply(1)->status == 0 && !async_write_pending);
    assert(size_on_disk("b.txt") == 300);
    /* The deferred read of that file now runs, sees the new size and the new bytes. */
    assert(request(3, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(3, 0);
    assert(reply(3)->status == 0 && channel.slots[3].length == 300 &&
           channel.slots[3].total_size == 300 && memcmp(pool[3], fresh, 300) == 0);

    complete(0, 0);
    assert(reply(0)->status == 0 && channel.slots[0].length == 5 &&
           memcmp(pool[0], "alpha", 5) == 0);
    complete(2, 0);
    assert(reply(2)->status == 0 && channel.slots[2].length == size_on_disk("readme.txt"));
    assert(async_count == 0);
    no_reply();
}

static void test_failed_writes_keep_the_old_size(void) {
    /* The data write fails: nothing is committed, and a read planned from the same
     * snapshot still sees the old size. */
    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE, "b.txt", "short") == ROUTED_DONE);
    complete(1, BLOCK_ASYNC_EIO);
    assert(reply(1)->status != 0 && !async_write_pending && size_on_disk("b.txt") == 300);
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(2, 0);
    assert(reply(2)->status == 0 && channel.slots[2].length == 300);

    /* The data write succeeds but the metadata write fails: same outcome. */
    assert(request(1, FS_OP_WRITE, "b.txt", "tiny") == ROUTED_DONE);
    fail_sync_write = true;
    complete(1, 0);
    fail_sync_write = false;
    assert(reply(1)->status != 0 && size_on_disk("b.txt") == 300);
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(2, 0);
    assert(reply(2)->status == 0 && channel.slots[2].length == 300);

    complete(0, 0);
    assert(reply(0)->status == 0 && async_count == 0);
}

static void test_blocking_operations_run_alone(void) {
    /* A write that has to create its file waits until nothing is in flight. */
    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DEFER && !outstanding[1]);
    complete(0, 0);
    assert(reply(0)->status == 0);
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DONE && outstanding[1]);
    assert(size_on_disk("new.txt") == 0);
    complete(1, 0);
    assert(reply(1)->status == 0 && size_on_disk("new.txt") == 7);

    /* With nothing in flight, ls answers at once. */
    assert(request(0, FS_OP_LS, "", NULL) == ROUTED_DONE);
    assert(reply(0)->status == 0 &&
           channel.slots[0].length == 4 * sizeof(struct exo_fs_dir_entry));
    assert(async_count == 0);
}

/* Each table goes over the copy that is not live, also when two writes are committed
 * from one snapshot, which a read in flight keeps in use between them; and a table whose
 * write failed made nothing live, so the next one goes to the same place. */
static void test_commits_alternate_copies(void) {
    assert(request(0, FS_OP_READ, "readme.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE, "a.txt", "lost") == ROUTED_DONE);
    fail_sync_write = true;
    complete(1, 0);
    fail_sync_write = false;
    uint32_t failed = last_sync_write_lba;
    assert(reply(1)->status != 0 && snapshot_valid);
    assert(request(1, FS_OP_WRITE, "a.txt", "one") == ROUTED_DONE);
    complete(1, 0);
    uint32_t first = last_sync_write_lba;
    assert(reply(1)->status == 0 && first == failed);
    assert(request(1, FS_OP_WRITE, "a.txt", "second") == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0 && last_sync_write_lba != first);
    assert(last_sync_write_lba == snapshot.bounds.copy_lba[0] ||
           last_sync_write_lba == snapshot.bounds.copy_lba[1]);
    complete(0, 0);
    assert(reply(0)->status == 0 && async_count == 0 && size_on_disk("a.txt") == 6);
}

/* A router that goes away while its request is with the disk is not answered, a write
 * still takes effect, and the worker is left with nothing in flight. A completion for a
 * slot with nothing in flight, or one of the wrong length, is a fault in the queue and
 * not something to act on. */
static void test_router_gone_and_bad_completions(void) {
    assert(request(1, FS_OP_WRITE, "a.txt", "gone") == ROUTED_DONE);
    router_generation++; /* as detach_router() does */
    complete(1, 0);
    no_reply();
    assert(!async_write_pending && async_count == 0 && size_on_disk("a.txt") == 4);

    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){
        .caller_tag = 5, .status = 0, .bytes = async_work[5].bytes}) == BLOCK_CQ_OK);
    assert(!async_work[5].active && !drain_block_cq());
    start_worker(); /* the worker would have exited: a fresh one for what follows */

    assert(request(2, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    outstanding[2] = false;
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){
        .caller_tag = 2, .status = 0, .bytes = 2 * SECTOR_SIZE}) == BLOCK_CQ_OK);
    assert(!drain_block_cq());
    start_worker();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    load_disk(argv[1]);
    start_worker();
    assert(size_on_disk("a.txt") == 5 && size_on_disk("b.txt") == 5);

    test_offsets_and_tails();
    test_overlap_and_exclusion();
    test_failed_writes_keep_the_old_size();
    test_blocking_operations_run_alone();
    test_commits_alternate_copies();
    test_router_gone_and_bad_completions();
    return 0;
}
