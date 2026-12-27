#include "acpi.h"
#include <stddef.h>

bool acpi_checksum_ok(const void *table, uint32_t length) {
    const uint8_t *bytes = table;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++) sum = (uint8_t)(sum + bytes[i]);
    return sum == 0;
}

/* Entry `index` of a root table whose entries are `width` bytes each: a table's address,
 * lowest byte first. The entries follow a 36-byte header, so the 8-byte ones of an XSDT
 * are never where a 64-bit number may lie: they are read a byte at a time. */
static uint64_t root_entry(const struct acpi_sdt_hdr *root, uint32_t index, uint32_t width) {
    const uint8_t *entry = (const uint8_t *)root + sizeof(*root) + (size_t)index * width;
    uint64_t address = 0;
    for (uint32_t i = 0; i < width; i++) address |= (uint64_t)entry[i] << (8 * i);
    return address;
}

/* The MADT among the tables the root table at `address` lists, its entries `width` bytes
 * each; NULL if there is no such root table or it lists none. */
static const struct madt_hdr *madt_listed_at(uint64_t address, uint32_t width) {
    const struct acpi_sdt_hdr *root = acpi_table_at(address);
    if (!root || root->length < sizeof(*root) || !acpi_checksum_ok(root, root->length)) return NULL;
    uint32_t entries = (root->length - (uint32_t)sizeof(*root)) / width;
    for (uint32_t i = 0; i < entries; i++) {
        const struct acpi_sdt_hdr *table = acpi_table_at(root_entry(root, i, width));
        if (table && table->signature[0] == 'A' && table->signature[1] == 'P' &&
            table->signature[2] == 'I' && table->signature[3] == 'C' &&
            table->length >= sizeof(struct madt_hdr) && acpi_checksum_ok(table, table->length)) {
            return (const struct madt_hdr *)table;
        }
    }
    return NULL;
}

const struct madt_hdr *acpi_find_madt(const struct acpi_rsdp *rsdp) {
    if (!rsdp) return NULL;
    const struct madt_hdr *madt = rsdp->revision >= 2 ? madt_listed_at(rsdp->xsdt_addr, 8) : NULL;
    return madt ? madt : madt_listed_at(rsdp->rsdt_addr, 4);
}
