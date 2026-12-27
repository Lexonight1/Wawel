#ifdef EXO_AHCI_PROBE_TEST
#include "ahci_probe.h"
#include "user/sdk/exo_user.h"

#define AHCI_MMIO_VADDR 0x72000000ULL
#define AHCI_CLASS 0x01060100U
#define AHCI_PORT_OFFSET 0x100U
#define AHCI_PORT_SIZE 0x80U

void ahci_probe_task(void) {
    cap_id_t pci;
    while ((pci = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_pci_config_read(EXO_INVALID_CAP, 0, 0) != -1 ||
        sys_pci_config_read(pci, 0, 1) != -1 ||
        sys_pci_config_read(pci, 0, 256) != -1 ||
        sys_ahci_probe_mmio(EXO_INVALID_CAP, 0) != EXO_INVALID_CAP ||
        sys_ahci_probe_mmio(pci, 0) != EXO_INVALID_CAP) {
        sys_print("[AHCI PROBE] ERROR: PCI capability checks failed.\n");
        sys_exit(1);
    }
    for (uint32_t device = 0; device < 32; device++) {
        for (uint32_t function = 0; function < 8; function++) {
            uint16_t bdf = (uint16_t)((device << 3) | function);
            int64_t identity = sys_pci_config_read(pci, bdf, 0);
            if (identity < 0) {
                sys_print("[AHCI PROBE] ERROR: PCI read failed.\n");
                sys_exit(1);
            }
            if (((uint32_t)identity & 0xFFFFU) == 0xFFFFU) continue;
            int64_t class_code = sys_pci_config_read(pci, bdf, 8);
            if (class_code < 0) {
                sys_print("[AHCI PROBE] ERROR: PCI class read failed.\n");
                sys_exit(1);
            }
            if (((uint32_t)class_code & 0xFFFFFF00U) != AHCI_CLASS) continue;
            cap_id_t mmio = sys_ahci_probe_mmio(pci, bdf);
            if (!mmio ||
                sys_cap_bind(mmio, AHCI_MMIO_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == 0 ||
                sys_cap_bind(mmio, AHCI_MMIO_VADDR, CAP_RIGHT_READ) != 0) {
                sys_print("[AHCI PROBE] ERROR: Read-only MMIO capability failed.\n");
                sys_exit(1);
            }
            volatile const uint32_t *regs = (volatile const uint32_t *)AHCI_MMIO_VADDR;
            uint32_t implemented = regs[0x0C / 4];
            for (uint32_t port = 0; port < 30; port++) {
                if (!(implemented & (1U << port))) continue;
                uint32_t offset = AHCI_PORT_OFFSET + port * AHCI_PORT_SIZE;
                uint32_t status = regs[(offset + 0x28) / 4];
                uint32_t signature = regs[(offset + 0x24) / 4];
                if ((status & 0xFU) == 3 && ((status >> 8) & 0xFU) == 1 &&
                    signature == 0x00000101U) {
                    if (sys_cap_revoke(mmio) != 0 || sys_cap_revoke(pci) != 0) {
                        sys_print("[AHCI PROBE] ERROR: Capability cleanup failed.\n");
                        sys_exit(1);
                    }
                    sys_print("[AHCI PROBE] PASS: Ring-3 read-only controller and SATA disk.\n");
                    sys_exit(0);
                }
            }
            sys_print("[AHCI PROBE] ERROR: Controller has no active SATA disk.\n");
            sys_exit(1);
        }
    }
    if (sys_cap_revoke(pci) != 0) {
        sys_print("[AHCI PROBE] ERROR: PCI capability cleanup failed.\n");
        sys_exit(1);
    }
    sys_print("[AHCI PROBE] NO CONTROLLER\n");
    sys_exit(0);
}
#endif
