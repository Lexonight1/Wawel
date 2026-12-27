#include "block.h"
#include "boot_info.h"
#include "exo_config.h"

/* How a PC recognises the disk it was booted from (ports/outbound/block.h).
 *
 * Stage 2 knows two things about its own disk and leaves both in boot_info: the random
 * volume ID stamped into its header when the image was built, and the first 16 bytes of
 * the sector the filesystem starts at, as the BIOS read them. A disk is the boot disk if
 * it has a Stage 2 with that ID and a filesystem sector that starts with those bytes.
 * The filesystem's bytes are compared as they are, in whatever format: an old read-only
 * format boots as well as the current one. */

#define STAGE2_VOLUME_ID_OFFSET 10

bool arch_boot_identity_present(const struct boot_info *info) {
    bool nonzero = false;
    for (unsigned i = 0; i < sizeof(info->boot_volume_id); i++)
        nonzero |= info->boot_volume_id[i] != 0;
    return info->magic == BOOT_MAGIC && nonzero;
}

enum boot_disk_verdict arch_boot_disk_check(const struct boot_info *info,
                                            const struct boot_disk *disk) {
    static const uint8_t stage2_header[] = {0xeb, 0x18, 'E', 'X', 'K', '2'};
    bool match = true;

    if (!disk->read(disk, STAGE2_LBA)) return BOOT_DISK_UNREADABLE;
    for (unsigned i = 0; i < sizeof(stage2_header); i++)
        if (disk->sector[i] != stage2_header[i]) match = false;
    for (unsigned i = 0; i < sizeof(info->boot_volume_id); i++)
        if (disk->sector[STAGE2_VOLUME_ID_OFFSET + i] != info->boot_volume_id[i]) match = false;

    /* Read even when the first sector did not match: a disk that cannot be read at all
     * must be reported, whichever disk it is. */
    if (!disk->read(disk, EXOFS_BASE_LBA)) return BOOT_DISK_UNREADABLE;
    for (unsigned i = 0; i < sizeof(info->boot_fs_header); i++)
        if (disk->sector[i] != info->boot_fs_header[i]) match = false;
    return match ? BOOT_DISK_MATCH : BOOT_DISK_OTHER;
}
