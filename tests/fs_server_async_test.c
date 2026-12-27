/* Host test of the fs worker's async read/write overlap rules (process_async_slot and
 * drain_block_cq in fs_server.c). The disk is an ExoFS image in memory; async requests
 * are recorded by a fake sys_block_submit and completed by hand, so every interleaving
 * here is deterministic. Run: build/fs_server_async_test <fs image from mkfs_exo.py> */
#include "fs_server_host.h"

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

int main(int argc, char **argv) {
    assert(argc == 2);
    load_disk(argv[1]);
    start_worker();
    assert(size_on_disk("a.txt") == 5 && size_on_disk("b.txt") == 5);

    test_overlap_and_exclusion();
    test_failed_writes_keep_the_old_size();
    test_blocking_operations_run_alone();
    return 0;
}
