/* Host test of the PC's ACPI table reader (adapters/arch/x86_common/acpi.c): which MADT a root
 * pointer leads to. The tables are built in a buffer that stands for physical memory,
 * every one at an odd address, as firmware may put them: run under the sanitizers
 * (make test-acpi SANITIZE=1) a field or an entry read as an aligned number is an error.
 * No boot covers the XSDT: the emulated PC's firmware gives an RSDT only. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "acpi.h"

enum { BASE = 0x7000, SIZE = 0x1000, RSDT = BASE + 0x101, XSDT = BASE + 0x203,
       MADT = BASE + 0x305, OTHER = BASE + 0x407, SECOND_MADT = BASE + 0x509 };
static uint8_t memory[SIZE];

/* The reader's question, answered for the test: the buffer is all the memory there is. */
const void *acpi_table_at(uint64_t address) {
    return address >= BASE && address < BASE + SIZE ? memory + (address - BASE) : NULL;
}

static uint8_t *at(uint64_t address) {
    assert(address >= BASE && address < BASE + SIZE);
    return memory + (address - BASE);
}

/* Give the table at `address` the checksum byte that makes its bytes add up to zero. */
static void seal(uint64_t address) {
    struct acpi_sdt_hdr *table = (struct acpi_sdt_hdr *)at(address);
    table->checksum = 0;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < table->length; i++) sum = (uint8_t)(sum + at(address)[i]);
    table->checksum = (uint8_t)-sum;
}

/* A table named `signature` at `address` with `body` bytes after its header. */
static void table(uint64_t address, const char *signature, uint32_t body) {
    struct acpi_sdt_hdr *header = (struct acpi_sdt_hdr *)at(address);
    memset(header, 0, sizeof(*header) + body);
    memcpy(header->signature, signature, 4);
    header->length = (uint32_t)sizeof(*header) + body;
    seal(address);
}

/* A root table at `address` listing `count` tables, each address `width` bytes long. */
static void root(uint64_t address, const char *signature, uint32_t width, uint32_t count,
                 const uint64_t *listed) {
    table(address, signature, count * width);
    for (uint32_t i = 0; i < count; i++)
        memcpy(at(address) + sizeof(struct acpi_sdt_hdr) + i * width, &listed[i], width);
    seal(address);
}

static void madt(uint64_t address, uint32_t lapic_addr) {
    table(address, "APIC", sizeof(struct madt_hdr) - sizeof(struct acpi_sdt_hdr));
    ((struct madt_hdr *)at(address))->lapic_addr = lapic_addr;
    seal(address);
}

static uint32_t found(const struct acpi_rsdp *rsdp) {
    const struct madt_hdr *result = acpi_find_madt(rsdp);
    return result ? result->lapic_addr : 0;
}

int main(void) {
    struct acpi_rsdp rsdp = {.revision = 0, .rsdt_addr = RSDT};
    madt(MADT, 0xFEE00000);
    table(OTHER, "HPET", 20);

    /* Through the RSDT, whose entries are four bytes: the MADT among other tables, in
     * any place in the list. */
    root(RSDT, "RSDT", 4, 2, (uint64_t[]){OTHER, MADT});
    assert(found(&rsdp) == 0xFEE00000);
    root(RSDT, "RSDT", 4, 2, (uint64_t[]){MADT, OTHER});
    assert(found(&rsdp) == 0xFEE00000);
    assert(acpi_find_madt(NULL) == NULL);

    /* Nothing to find: no MADT listed; one whose bytes do not add up; one too short to be
     * one; a root table whose bytes do not add up, or that says it is shorter than its
     * own header; an entry that points outside memory. */
    root(RSDT, "RSDT", 4, 1, (uint64_t[]){OTHER});
    assert(found(&rsdp) == 0);
    root(RSDT, "RSDT", 4, 2, (uint64_t[]){OTHER, MADT});
    at(MADT)[sizeof(struct acpi_sdt_hdr)] ^= 1;
    assert(found(&rsdp) == 0);
    madt(MADT, 0xFEE00000);
    ((struct acpi_sdt_hdr *)at(MADT))->length = sizeof(struct acpi_sdt_hdr);
    seal(MADT);
    assert(found(&rsdp) == 0);
    madt(MADT, 0xFEE00000);
    at(RSDT)[sizeof(struct acpi_sdt_hdr)] ^= 1;
    assert(found(&rsdp) == 0);
    root(RSDT, "RSDT", 4, 2, (uint64_t[]){OTHER, MADT});
    ((struct acpi_sdt_hdr *)at(RSDT))->length = 12; /* long enough to hold its checksum byte, which is right */
    seal(RSDT);
    assert(acpi_checksum_ok(at(RSDT), 12));
    assert(found(&rsdp) == 0);
    root(RSDT, "RSDT", 4, 3, (uint64_t[]){0, BASE + SIZE + 0x100, MADT});
    assert(found(&rsdp) == 0xFEE00000);
    rsdp.rsdt_addr = BASE + SIZE; /* the root table itself out of reach */
    assert(found(&rsdp) == 0);
    rsdp.rsdt_addr = RSDT;

    /* A firmware of revision 2 gives an XSDT, whose entries are eight bytes and begin 36
     * bytes into the table: it is the one used, and a revision-0 root pointer's field for
     * it is not looked at. */
    madt(SECOND_MADT, 0xFEE01000);
    root(RSDT, "RSDT", 4, 1, (uint64_t[]){MADT});
    root(XSDT, "XSDT", 8, 2, (uint64_t[]){OTHER, SECOND_MADT});
    rsdp.xsdt_addr = XSDT;
    assert(found(&rsdp) == 0xFEE00000);
    rsdp.revision = 2;
    assert(found(&rsdp) == 0xFEE01000);
    /* An address that needs more than four bytes is not cut down to one that is listed. */
    root(XSDT, "XSDT", 8, 2, (uint64_t[]){OTHER, 0x100000000ULL + SECOND_MADT});
    assert(found(&rsdp) == 0xFEE00000);

    /* An XSDT that holds no MADT, or cannot be used, leaves the RSDT. */
    root(XSDT, "XSDT", 8, 1, (uint64_t[]){OTHER});
    assert(found(&rsdp) == 0xFEE00000);
    root(XSDT, "XSDT", 8, 1, (uint64_t[]){SECOND_MADT});
    at(XSDT)[sizeof(struct acpi_sdt_hdr)] ^= 1;
    assert(found(&rsdp) == 0xFEE00000);
    rsdp.xsdt_addr = 0;
    assert(found(&rsdp) == 0xFEE00000);

    /* The checksum itself: every byte counts, the last one too. */
    ((struct madt_hdr *)at(MADT))->flags = 0xA5000000;
    seal(MADT);
    assert(acpi_checksum_ok(at(MADT), ((struct acpi_sdt_hdr *)at(MADT))->length));
    assert(!acpi_checksum_ok(at(MADT), ((struct acpi_sdt_hdr *)at(MADT))->length - 1));

    puts("ACPI table tests passed");
    return 0;
}
