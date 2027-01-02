#ifndef _LIBOS_EXO_FILE_H_
#define _LIBOS_EXO_FILE_H_

#include "exo_fs.h"
#include "exo_spawn.h"

/* A file read through the filesystem service a piece at a time, in order or not: as the
 * image of a program to start, or for its bytes. Fill in the first four, then open it. */
struct exo_file {
    exo_task_t  fs;       /* the service */
    uint64_t    scratch;  /* an address with nothing at it, for the requests */
    const char *name;
    uint8_t    *page;     /* mapped and the caller's to write: the piece read last */
    uint32_t    size;     /* the file's, once it is open */
    uint32_t    held_at;  /* what of the file is in the page */
    uint32_t    held;
};

static inline bool exo_file_fetch(struct exo_file *file, uint32_t at) {
    file->held_at = at;
    file->held = 0;
    return exo_fs_rpc(file->fs, file->scratch, FS_OP_READ, file->name, at, 0, NULL, file->page,
                      ARCH_PAGE_SIZE, &file->held, &file->size) == 0;
}

static inline bool exo_file_open(struct exo_file *file) {
    return exo_file_fetch(file, 0);
}

/* `length` bytes at `offset`; `from` is a struct exo_file that is open. False if the file
 * has not that many there, or cannot be read. The service may answer with fewer than it
 * could, where the file's next bytes lie elsewhere on the disk: what is missing is asked
 * for in its turn. */
static inline bool exo_file_read(void *from, uint32_t offset, void *to, uint32_t length) {
    struct exo_file *file = from;
    for (uint32_t done = 0; done < length;) {
        uint32_t at = offset + done;
        if (at < file->held_at || at - file->held_at >= file->held) {
            if (!exo_file_fetch(file, at - at % SECTOR_SIZE) || at - file->held_at >= file->held) return false;
        }
        uint32_t ready = file->held - (at - file->held_at);
        uint32_t take = length - done < ready ? length - done : ready;
        exo_memcpy((uint8_t *)to + done, file->page + (at - file->held_at), take);
        done += take;
    }
    return true;
}

/* Write `length` bytes of `from` at `offset`, in as many requests as it takes: each is done
 * whole or not at all, all of them together are not. `op` is FS_OP_WRITE, or
 * FS_OP_WRITE_END for a file that is to end behind them. */
static inline bool exo_file_write(exo_task_t fs, uint64_t scratch, const char *name, uint32_t op,
                                  uint32_t offset, const void *from, uint32_t length) {
    uint32_t done = 0;
    do {
        uint32_t piece = length - done < FS_MAX_CHUNK ? length - done : FS_MAX_CHUNK, written = 0;
        if (exo_fs_rpc(fs, scratch, op, name, offset + done, piece, (const uint8_t *)from + done,
                       NULL, 0, &written, NULL) != 0 || written > piece || (piece && !written)) return false;
        done += written;
    } while (done < length);
    return true;
}

static inline struct exo_image exo_file_image(struct exo_file *file) {
    return (struct exo_image){.read = exo_file_read, .from = file, .size = file->size};
}

#endif /* !_LIBOS_EXO_FILE_H_ */
