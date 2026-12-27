#include <stdbool.h>
#include "arch_init.h"
#include "cap/cap.h"
#include "console.h"
#include "sched/sched.h"
#include "inbound/syscall.h"
#include "pc_devices.h"
#include "user/drivers/init_task.h"
#ifdef EXO_AHCI_PROBE_TEST
#include "user/drivers/ahci_probe.h"
#endif
#ifdef EXO_AHCI_MSI_TEST
#include "ahci_dma.h"
#endif

/* A PC boots with one task, init, which is handed the machine: the right to its devices,
 * the time slices nobody holds, the boot disk, and the right to inspect tasks. What the
 * devices are for, which drivers run and who gets what, time included, is init's to
 * decide (adapters/user/drivers/init_task.c). */

/* Deposit a kernel-owned capability in dest's mailbox, then hand it over. A send from
 * the kernel skips the capability check, so the mint is checked here. */
static bool delegate_cap(exo_task_t dest, cap_id_t cap, uint16_t rights) {
    return cap != EXO_INVALID_CAP && exo_mailbox_send(0, dest, cap, 0) &&
           exo_cap_grant(0, cap, dest, rights);
}

const char *arch_boot_tasks_start(void) {
#ifdef EXO_AHCI_MSI_TEST
    if (!ahci_msi_test_start()) kprint("[AHCI MSI TEST] Could not start.\n");
#endif

    /* The one time slice the kernel gives anyone: the first task's, to start on. */
    exo_task_t init_tid = sched_create_user_task("init", init_task);
    if (!init_tid || sched_slice_take(init_tid) == EXO_INVALID_CAP)
        return "[BOOT] FATAL: Could not create the first task.\n";

#ifdef EXO_AHCI_PROBE_TEST
    exo_task_t probe_tid = sched_create_user_task("ahci_probe", ahci_probe_task);
    cap_id_t pci_cap = exo_cap_mint(0, CAP_PCI_CONFIG, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    if (!probe_tid || sched_slice_take(probe_tid) == EXO_INVALID_CAP ||
        !delegate_cap(probe_tid, pci_cap, CAP_RIGHT_READ))
        return "[AHCI PROBE] ERROR: Could not delegate PCI authority.\n";
#endif

    cap_id_t devices_cap = exo_cap_mint(0, CAP_DEVICES, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    cap_id_t disk_cap = exo_cap_mint(0, CAP_DISK, PC_ATA_PRIMARY_PORTS,
                                     CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    cap_id_t insp_cap = exo_cap_mint(0, CAP_INSPECT, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    cap_id_t time_cap = exo_cap_mint(0, CAP_TIME_POOL, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    if (!delegate_cap(init_tid, devices_cap, CAP_RIGHT_READ) ||
        !delegate_cap(init_tid, time_cap, CAP_RIGHT_READ | CAP_RIGHT_GRANT) ||
        !delegate_cap(init_tid, disk_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) ||
        !delegate_cap(init_tid, insp_cap, CAP_RIGHT_READ | CAP_RIGHT_GRANT))
        return "[BOOT] FATAL: Could not hand the machine to the first task.\n";

    return 0;
}
