#ifndef _ARCH_X86_COMMON_ACPI_H_
#define _ARCH_X86_COMMON_ACPI_H_

#include <stdbool.h>
#include <stdint.h>

/* The ACPI tables the kernel reads on a PC: the root pointer, the header every table
 * begins with, and the table of interrupt controllers (MADT) with its local-APIC
 * entries. They are packed: a table lies wherever the firmware put it, and nothing in
 * one is aligned. */

struct __attribute__((packed)) acpi_rsdp {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_addr;
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t  ext_checksum;
    uint8_t  reserved[3];
};

struct __attribute__((packed)) acpi_sdt_hdr {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
};

struct __attribute__((packed)) madt_hdr {
    struct acpi_sdt_hdr hdr;
    uint32_t lapic_addr;
    uint32_t flags;
};

struct __attribute__((packed)) madt_entry_hdr {
    uint8_t type;
    uint8_t length;
};

struct __attribute__((packed)) madt_lapic {
    struct madt_entry_hdr hdr;
    uint8_t  acpi_proc_id;
    uint8_t  apic_id;
    uint32_t flags;
};

/* What this reader asks of whoever uses it: where the table at physical address
 * `address` can be read, or NULL if it cannot be reached. The kernel's answer is in
 * smp.c; a test gives its own. */
const void *acpi_table_at(uint64_t address);

/* Do the `length` bytes at `table` add up to zero, as every table's must? */
bool acpi_checksum_ok(const void *table, uint32_t length);

/* The MADT the root pointer leads to: through the XSDT if the firmware gives one, and
 * otherwise, or if that one holds none, through the RSDT. NULL if neither leads to a
 * MADT whose checksum is right. A table that cannot be reached, is shorter than its own
 * header or has a wrong checksum is passed over. */
const struct madt_hdr *acpi_find_madt(const struct acpi_rsdp *rsdp);

#endif /* !_ARCH_X86_COMMON_ACPI_H_ */
