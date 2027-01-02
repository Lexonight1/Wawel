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

    /* What an earlier request left in the page, and in the worker's own buffer. */
    memset(pool[1], 'J', SECTOR_SIZE);
    fill_slot(1, FS_OP_WRITE_END, "a.txt", 0, 0, pool[1], SECTOR_SIZE);
    assert(process_async_slot(1) == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0 && size_on_disk("a.txt") == SECTOR_SIZE);
    assert(request(1, FS_OP_WRITE_END, "a.txt", "alpha") == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0 && size_on_disk("a.txt") == 5);
    const uint8_t *sector = sectors(file_on_disk("a.txt")->start_lba, 1);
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
    assert(reply(1)->status == 0 && channel.slots[1].length == 300 && channel.slots[1].total_size == 300 &&
           !async_write_pending);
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
    /* The data write fails: nothing is committed, and a read after it still sees the old
     * size. */
    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE_END, "b.txt", "short") == ROUTED_DONE);
    complete(1, BLOCK_ASYNC_EIO);
    assert(reply(1)->status != 0 && !async_write_pending && size_on_disk("b.txt") == 300);
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(2, 0);
    assert(reply(2)->status == 0 && channel.slots[2].length == 300);

    /* The data write succeeds but the table write fails. Which copy the disk then holds
     * nobody can say, so the table is read again before anything else is done, and that
     * waits until nothing is in flight. */
    assert(request(1, FS_OP_WRITE_END, "b.txt", "tiny") == ROUTED_DONE);
    fail_sync_write = true;
    complete(1, 0);
    fail_sync_write = false;
    assert(reply(1)->status != 0 && size_on_disk("b.txt") == 300);
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DEFER && !outstanding[2]);
    assert(request(3, FS_OP_WRITE, "b.txt", "more") == ROUTED_DEFER && !outstanding[3]);
    complete(0, 0);
    assert(reply(0)->status == 0 && async_count == 0);
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(2, 0);
    assert(reply(2)->status == 0 && channel.slots[2].length == 300 && async_count == 0);

    /* The table did reach the disk although the write of it was reported as failed: then
     * that is the table in force, and the worker goes on from it. */
    static uint8_t before[EXOFS_SECTORS * SECTOR_SIZE];
    memcpy(before, disk, sizeof(before));
    assert(request(1, FS_OP_WRITE_END, "b.txt", "landed") == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0);
    static uint8_t landed[sizeof(before)];
    memcpy(landed, disk, sizeof(landed));
    memcpy(disk, before, sizeof(before));
    start_worker();
    assert(request(1, FS_OP_WRITE_END, "b.txt", "landed") == ROUTED_DONE);
    fail_sync_write = true;
    complete(1, 0);
    fail_sync_write = false;
    assert(reply(1)->status != 0);
    memcpy(disk, landed, sizeof(landed));
    assert(request(2, FS_OP_TOUCH, "later.txt", NULL) == ROUTED_DONE && reply(2)->status == 0);
    memory_is_disk();
    assert(size_on_disk("b.txt") == 6);
    assert(request(2, FS_OP_RM, "later.txt", NULL) == ROUTED_DONE && reply(2)->status == 0);

    /* And while it cannot be read, every request is answered with an error. */
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE);
    complete(2, 0);
    assert(reply(2)->status == 0);
    directory_loaded = false;
    fail_sync_read = true;
    assert(request(2, FS_OP_READ, "b.txt", NULL) == ROUTED_DONE && !outstanding[2] && reply(2)->status != 0);
    assert(request(2, FS_OP_LS, "", NULL) == ROUTED_DONE && reply(2)->status != 0);
    fail_sync_read = false;
}

/* A write that has to make its file overlaps like any other, and the file is there, with
 * its bytes, when the one table is committed, or not at all. */
static void test_writes_that_make_their_file(void) {
    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DONE && outstanding[1]);
    assert(size_on_disk("new.txt") == -1);
    complete(1, BLOCK_ASYNC_EIO);
    assert(reply(1)->status != 0 && size_on_disk("new.txt") == -1);
    assert(request(2, FS_OP_READ, "new.txt", NULL) == ROUTED_DONE && reply(2)->status != 0);

    /* The kernel has no room for the request: it comes again, and finds no half-made file. */
    refuse_submit = BLOCK_ASYNC_EAGAIN;
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DEFER && !outstanding[1]);
    assert(find_entry("new.txt") == -1);
    refuse_submit = BLOCK_ASYNC_EINVAL;
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DONE && reply(1)->status != 0);
    assert(find_entry("new.txt") == -1);
    refuse_submit = 0;
    assert(!async_write_pending && async_count == 1);
    assert(request(1, FS_OP_WRITE, "new.txt", "created") == ROUTED_DONE && outstanding[1]);
    complete(1, 0);
    assert(reply(1)->status == 0 && size_on_disk("new.txt") == 7);
    complete(0, 0);
    assert(reply(0)->status == 0 && async_count == 0);
    memory_is_disk();
}

static void test_blocking_operations_run_alone(void) {
    assert(request(0, FS_OP_READ, "a.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_TOUCH, "t.txt", NULL) == ROUTED_DEFER);
    assert(request(1, FS_OP_RM, "b.txt", NULL) == ROUTED_DEFER);
    assert(request(1, FS_OP_LS, "", NULL) == ROUTED_DEFER);
    complete(0, 0);
    assert(reply(0)->status == 0);

    /* With nothing in flight, ls answers at once. */
    assert(request(0, FS_OP_LS, "", NULL) == ROUTED_DONE);
    assert(reply(0)->status == 0 &&
           channel.slots[0].length == 4 * sizeof(struct exo_fs_dir_entry));
    assert(async_count == 0);
}

/* Each table goes over the copy that is not live, also while a read is in flight; and a
 * table whose write failed made nothing live, so the next one goes to the same place. */
static void test_commits_alternate_copies(void) {
    assert(request(1, FS_OP_WRITE, "a.txt", "lost") == ROUTED_DONE);
    fail_sync_write = true;
    complete(1, 0);
    fail_sync_write = false;
    uint32_t failed = last_sync_write_lba;
    assert(reply(1)->status != 0);
    assert(request(0, FS_OP_READ, "readme.txt", NULL) == ROUTED_DONE);
    assert(request(1, FS_OP_WRITE_END, "a.txt", "one") == ROUTED_DONE);
    complete(1, 0);
    uint32_t first = last_sync_write_lba;
    assert(reply(1)->status == 0 && first == failed);
    assert(request(1, FS_OP_WRITE, "a.txt", "second") == ROUTED_DONE);
    complete(1, 0);
    assert(reply(1)->status == 0 && last_sync_write_lba != first);
    assert(last_sync_write_lba == directory.bounds.copy_lba[0] ||
           last_sync_write_lba == directory.bounds.copy_lba[1]);
    complete(0, 0);
    assert(reply(0)->status == 0 && async_count == 0 && size_on_disk("a.txt") == 6);
}

/* A router that goes away while its request is with the disk is not answered, a write
 * still takes effect, and the worker is left with nothing in flight. A completion for a
 * slot with nothing in flight, or one of the wrong length, is a fault in the queue and
 * not something to act on. */
static void test_router_gone_and_bad_completions(void) {
    assert(request(1, FS_OP_WRITE_END, "a.txt", "gone") == ROUTED_DONE);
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
    test_writes_that_make_their_file();
    test_blocking_operations_run_alone();
    test_commits_alternate_copies();
    test_router_gone_and_bad_completions();
    return 0;
}
