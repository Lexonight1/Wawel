#include <stdbool.h>
#include "virtio_gpu_driver.h"
#include "virtio_gpu.h"
#include "user/sdk/exo_user.h"
#include "exo_config.h"

/* The display on a machine with a virtio GPU. The task that prints writes text cells into
 * a frame it shares with this one, as it would into a PC's VGA memory, and rings a
 * doorbell; this task draws the rows that changed and has the device show them. It
 * sleeps until that doorbell or the device's interrupt line wakes it.
 *
 * It is handed four capabilities by init, told apart by type: the GPU's interrupt line,
 * the page of its registers, and two frames, which come in this order: the cells, then
 * the frame for the device's control queue, which stays init's and is only lent. It makes
 * the doorbell itself and sends it back to init, which passes it on to the task that
 * prints. The memory for a row of pixels and for a copy of the cells it gets itself. */
#define REGISTERS_VADDR USER_SCRATCH_VADDR
#define QUEUE_VADDR     (USER_SCRATCH_VADDR + ARCH_PAGE_SIZE)
#define SHOWN_VADDR     (USER_SCRATCH_VADDR + 2 * ARCH_PAGE_SIZE)
#define BAND_VADDR      (USER_SCRATCH_VADDR + 3 * ARCH_PAGE_SIZE)
#define CELLS_VADDR     USER_VGA_MMIO_VADDR
/* The most capabilities this task holds: the four it is handed, a doorbell, and frames. */
#define OWN_CAPS_MAX 24

static __attribute__((noreturn)) void give_up(const char *why) {
    sys_print(why);
    sys_exit(1);
}

/* A frame of this task's own at `vaddr`; where it is in physical memory. */
static uint64_t own_frame(uint64_t vaddr) {
    struct exo_cap_info own[OWN_CAPS_MAX];
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    const struct exo_cap_info *info = frame == EXO_INVALID_CAP ? 0 : exo_own_cap(frame, own, OWN_CAPS_MAX);
    if (!info || sys_cap_bind(frame, vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        give_up("[virtio gpu] ERROR: No memory for the display.\n");
    return info->resource;
}

void virtio_gpu_driver_task(void) {
    cap_id_t irq_cap = EXO_INVALID_CAP, device_cap = EXO_INVALID_CAP;
    cap_id_t cells_cap = EXO_INVALID_CAP, queue_cap = EXO_INVALID_CAP;
    uint64_t queue_phys = 0, device_phys = 0;
    exo_task_t init = 0;
    while (irq_cap == EXO_INVALID_CAP || device_cap == EXO_INVALID_CAP || queue_cap == EXO_INVALID_CAP) {
        struct exo_cap_info own[OWN_CAPS_MAX];
        cap_id_t cap;
        while ((cap = sys_cap_recv_from(EXO_INVALID_CAP, &init)) == EXO_INVALID_CAP) sys_yield();
        const struct exo_cap_info *info = exo_own_cap(cap, own, OWN_CAPS_MAX);
        switch (info ? (enum cap_type)info->type : CAP_NONE) {
        case CAP_IRQ:  irq_cap = cap; break;
        case CAP_MMIO:
            device_cap = cap;
            device_phys = info->resource; /* where the registers are: not always a page's start */
            break;
        case CAP_FRAME:
            if (cells_cap == EXO_INVALID_CAP) {
                cells_cap = cap;
            } else {
                queue_cap = cap;
                queue_phys = info->resource; /* a frame's resource is its physical address */
            }
            break;
        default:
            give_up("[virtio gpu] ERROR: Handed a capability it cannot identify!\n");
        }
    }
    if (sys_cap_bind(cells_cap, CELLS_VADDR, CAP_RIGHT_READ) != 0 ||
        sys_cap_bind(device_cap, REGISTERS_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_bind(queue_cap, QUEUE_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) sys_exit(1);
    volatile uint32_t *registers = exo_registers_at(REGISTERS_VADDR, device_phys);
    const volatile uint16_t *cells = (const volatile uint16_t *)CELLS_VADDR;

    uint64_t band_phys[GPU_BAND_FRAMES];
    own_frame(SHOWN_VADDR);
    for (uint32_t i = 0; i < GPU_BAND_FRAMES; i++) band_phys[i] = own_frame(BAND_VADDR + i * ARCH_PAGE_SIZE);

    /* The line is bound before the device is started, so no interrupt of its goes unseen. */
    cap_id_t irq_bell = sys_mailbox_create_doorbell();
    if (irq_bell == EXO_INVALID_CAP || sys_irq_bind(irq_cap, irq_bell) != 0) sys_exit(1);
    /* The doorbell for the task that prints: rung, it wakes this task. It goes to init,
     * which sent this task its device. */
    cap_id_t cells_bell = sys_mailbox_create_doorbell();
    if (cells_bell == EXO_INVALID_CAP ||
        sys_cap_transfer(init, cells_bell, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0)
        give_up("[virtio gpu] ERROR: Could not send the display's doorbell.\n");
    struct virtio_gpu gpu;
    if (!virtio_gpu_start(&gpu, registers, (struct virtio_queue_frame *)QUEUE_VADDR, queue_phys,
                          (uint32_t *)BAND_VADDR, band_phys, (uint16_t *)SHOWN_VADDR))
        give_up("[virtio gpu] ERROR: The device is not a GPU this driver can drive.\n");

    for (;;) {
        /* Clear the wake-up reasons first, then look at every source, then sleep: a
         * reason that arrives in between makes the wait return at once. The reasons'
         * upper half says a task that could ring one of this task's doorbells is gone:
         * nobody prints any more. */
        if (sys_mailbox_take_doorbells() >> 32) {
            /* Stop the device before giving up what it uses. */
            sys_exit(virtio_device_reset(registers) ? 0 : 1);
        }
        for (cap_id_t sent; (sent = sys_cap_recv()) != EXO_INVALID_CAP;) sys_cap_revoke(sent);

        int64_t pending = sys_irq_wait(irq_cap);
        if (pending < 0) sys_exit(1); /* the capability was revoked */
        if (pending > 0) {
            enum virtio_gpu_result result = virtio_gpu_interrupt(&gpu);
            if (result == GPU_REFUSED || result == GPU_BROKEN) {
                virtio_device_reset(registers);
                give_up(result == GPU_REFUSED
                        ? "[virtio gpu] ERROR: The device refused a command.\n"
                        : "[virtio gpu] ERROR: The device returned what it was never given.\n");
            }
            /* The device's interrupt is acknowledged, so its line has dropped: let it
             * interrupt again. */
            if (sys_irq_done(irq_cap) != 0) sys_exit(1);
        }
        /* With nothing sent and no interrupt taken there is nothing more to look at. */
        if (virtio_gpu_step(&gpu, cells) != GPU_SENT && pending == 0 && sys_mailbox_wait(true) != 0)
            sys_exit(1);
    }
}
