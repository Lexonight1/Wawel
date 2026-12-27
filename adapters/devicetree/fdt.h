#ifndef _ADAPTERS_DEVICETREE_FDT_H_
#define _ADAPTERS_DEVICETREE_FDT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A reader for the flattened device tree a boot loader hands to the kernel on machines
 * that describe themselves that way (the Devicetree Specification, release 0.4, chapter
 * 5). It is shared by the architectures that boot with one. It reads the blob where it
 * lies, allocates nothing and writes nothing, and every offset it follows is checked
 * against the blob's own size first: the tree comes from outside the kernel.
 *
 * A node is named by the offset of its first token. Numbers in a tree are big-endian. */
struct fdt {
    const uint8_t *blob;
    uint32_t size;          /* of the whole blob */
    uint32_t structs;       /* offset and size of the structure block */
    uint32_t structs_size;
    uint32_t strings;       /* offset and size of the strings block */
    uint32_t strings_size;
    uint32_t reservations;  /* offset of the memory reservation block */
};

#define FDT_NONE (-1)

/* False unless `blob` starts a tree of a version this reader knows, with its blocks
 * inside the size it states. */
bool fdt_open(struct fdt *fdt, const void *blob);

/* The node at `path` ("/", "/chosen", "/cpus/cpu@0"), or FDT_NONE. A component matches a
 * node of that name, or of that name followed by '@' and a unit address. */
int fdt_node(const struct fdt *fdt, const char *path);
/* A node's children, one at a time; FDT_NONE when there is none (left). */
int fdt_first_child(const struct fdt *fdt, int node);
int fdt_next_sibling(const struct fdt *fdt, int node);
/* The node's name, unit address included; "" for the root. */
const char *fdt_name(const struct fdt *fdt, int node);
/* Is the node called `name`, with or without a unit address after it? */
bool fdt_name_is(const struct fdt *fdt, int node, const char *name);

/* The value of property `name` of a node and its length in bytes, or 0 if the node has
 * no such property. */
const uint8_t *fdt_property(const struct fdt *fdt, int node, const char *name, uint32_t *len);
/* A property that is one number of 4 or 8 bytes. False if absent or of another length. */
bool fdt_property_number(const struct fdt *fdt, int node, const char *name, uint64_t *out);
/* A node's "#address-cells" or "#size-cells", or `otherwise` where it does not say.
 * fdt_number() reads 1 or 2 cells: a caller refuses a node that asks for more. */
uint32_t fdt_cells(const struct fdt *fdt, int node, const char *name, uint32_t otherwise);

/* Is `name` one of the strings in the node's "compatible" list? */
bool fdt_compatible(const struct fdt *fdt, int node, const char *name);
/* The nodes compatible with `name`, one at a time in the order of the tree: the first
 * after node `after`, or the first of all for FDT_NONE; FDT_NONE when none is left.
 * `*parent` is the node it lies in, whose "#address-cells" its "reg" is counted in.
 * Nodes more than FDT_DEEPEST levels down are not found. */
#define FDT_DEEPEST 16
int fdt_next_compatible(const struct fdt *fdt, int after, const char *name, int *parent);

/* A number of `cells` 32-bit cells (1 or 2) at `value`. */
uint64_t fdt_number(const uint8_t *value, uint32_t cells);

/* Entry `index` of the memory reservation block: memory the boot loader says must be
 * left alone. False past the last one. */
bool fdt_reservation(const struct fdt *fdt, uint32_t index, uint64_t *base, uint64_t *len);

#endif /* !_ADAPTERS_DEVICETREE_FDT_H_ */
