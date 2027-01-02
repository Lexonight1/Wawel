#include "fdt.h"

#define FDT_MAGIC       0xd00dfeedU
#define FDT_VERSION     17U /* the layout this reader knows; later versions stay compatible with it */
#define FDT_HEADER_SIZE 40U

enum fdt_token {
    FDT_BEGIN_NODE = 1, /* then the node's name, NUL-terminated and padded to 4 bytes */
    FDT_END_NODE   = 2,
    FDT_PROP       = 3, /* then length, offset of the name in the strings block, value */
    FDT_NOP        = 4,
    FDT_END        = 9,
};

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

uint64_t fdt_number(const uint8_t *value, uint32_t cells) {
    return cells == 2 ? (uint64_t)be32(value) << 32 | be32(value + 4) : be32(value);
}

static bool same_text(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* Does [offset, offset + len) lie inside a block of `size` bytes? */
static bool inside(uint32_t offset, uint32_t len, uint32_t size) {
    return offset <= size && len <= size - offset;
}

bool fdt_open(struct fdt *fdt, const void *blob) {
    const uint8_t *header = blob;
    if (!header || be32(header) != FDT_MAGIC) return false;
    *fdt = (struct fdt){
        .blob = header, .size = be32(header + 4), .structs = be32(header + 8),
        .strings = be32(header + 12), .reservations = be32(header + 16),
        .strings_size = be32(header + 32), .structs_size = be32(header + 36),
    };
    uint32_t version = be32(header + 20), compatible_with = be32(header + 24);
    /* Offsets into the structure block are handed out as an int. */
    return version >= FDT_VERSION && compatible_with <= FDT_VERSION &&
           fdt->size >= FDT_HEADER_SIZE && fdt->size <= INT32_MAX && fdt->structs % 4 == 0 &&
           inside(fdt->structs, fdt->structs_size, fdt->size) &&
           inside(fdt->strings, fdt->strings_size, fdt->size) &&
           inside(fdt->reservations, 16, fdt->size);
}

/* The 32-bit word at `offset` of the structure block; FDT_END past its end, which ends
 * every walk below. */
static uint32_t word(const struct fdt *fdt, uint32_t offset) {
    if (!inside(offset, 4, fdt->structs_size)) return FDT_END;
    return be32(fdt->blob + fdt->structs + offset);
}

/* Length of the NUL-terminated text at `offset` of a block, or UINT32_MAX if the block
 * ends first. */
static uint32_t text_length(const uint8_t *block, uint32_t offset, uint32_t size) {
    for (uint32_t len = 0; offset < size && len < size - offset; len++)
        if (!block[offset + len]) return len;
    return UINT32_MAX;
}

static uint32_t aligned(uint32_t offset) {
    return (offset + 3) & ~3U;
}

/* One step through the structure block. */
struct fdt_item {
    uint32_t token;        /* FDT_BEGIN_NODE, FDT_END_NODE, FDT_PROP, or FDT_END */
    uint32_t at;           /* offset of that token */
    const char *name;      /* of the node or the property */
    const uint8_t *value;  /* of the property */
    uint32_t len;
    uint32_t next;         /* offset of the item after this one */
};

/* Read the item at `offset`, skipping FDT_NOP. Anything malformed reads as FDT_END. */
static struct fdt_item item_at(const struct fdt *fdt, uint32_t offset) {
    const uint8_t *structs = fdt->blob + fdt->structs;
    struct fdt_item item = {.token = FDT_END};
    uint32_t token;
    while ((token = word(fdt, offset)) == FDT_NOP) offset += 4;
    item.at = offset;

    if (token == FDT_BEGIN_NODE) {
        uint32_t len = text_length(structs, offset + 4, fdt->structs_size);
        if (len == UINT32_MAX) return item;
        item.name = (const char *)structs + offset + 4;
        item.next = aligned(offset + 4 + len + 1);
    } else if (token == FDT_PROP) {
        uint32_t len = word(fdt, offset + 4), name = word(fdt, offset + 8);
        if (!inside(offset, 12, fdt->structs_size) ||
            !inside(offset + 12, len, fdt->structs_size) ||
            text_length(fdt->blob + fdt->strings, name, fdt->strings_size) == UINT32_MAX)
            return item;
        item.name = (const char *)fdt->blob + fdt->strings + name;
        item.value = structs + offset + 12;
        item.len = len;
        item.next = aligned(offset + 12 + len);
    } else if (token == FDT_END_NODE) {
        item.next = offset + 4;
    } else {
        return item;
    }
    item.token = token;
    return item;
}

/* The offset just past the node that begins at `node`, or FDT_NONE if it never ends. */
static int node_end(const struct fdt *fdt, int node) {
    uint32_t depth = 0;
    for (struct fdt_item item = item_at(fdt, (uint32_t)node); item.token != FDT_END;
         item = item_at(fdt, item.next)) {
        if (item.token == FDT_BEGIN_NODE) depth++;
        if (item.token == FDT_END_NODE && --depth == 0) return (int)item.next;
    }
    return FDT_NONE;
}

/* The node that begins at or after `offset`, before its parent ends; FDT_NONE if none. */
static int node_from(const struct fdt *fdt, uint32_t offset) {
    for (struct fdt_item item = item_at(fdt, offset); item.token == FDT_PROP ||
         item.token == FDT_BEGIN_NODE; item = item_at(fdt, item.next)) {
        if (item.token == FDT_BEGIN_NODE) return (int)item.at;
    }
    return FDT_NONE;
}

int fdt_first_child(const struct fdt *fdt, int node) {
    if (node < 0) return FDT_NONE;
    struct fdt_item begin = item_at(fdt, (uint32_t)node);
    return begin.token == FDT_BEGIN_NODE ? node_from(fdt, begin.next) : FDT_NONE;
}

int fdt_next_sibling(const struct fdt *fdt, int node) {
    int end = node < 0 ? FDT_NONE : node_end(fdt, node);
    return end < 0 ? FDT_NONE : node_from(fdt, (uint32_t)end);
}

const char *fdt_name(const struct fdt *fdt, int node) {
    struct fdt_item begin = item_at(fdt, node < 0 ? UINT32_MAX : (uint32_t)node);
    return begin.token == FDT_BEGIN_NODE ? begin.name : "";
}

/* Is the node's name the `len` bytes at `name`, alone or before a unit address? */
static bool named(const struct fdt *fdt, int node, const char *name, size_t len) {
    const char *actual = fdt_name(fdt, node);
    for (size_t i = 0; i < len; i++)
        if (actual[i] != name[i]) return false;
    return actual[len] == '\0' || actual[len] == '@';
}

bool fdt_name_is(const struct fdt *fdt, int node, const char *name) {
    size_t len = 0;
    while (name[len]) len++;
    return named(fdt, node, name, len);
}

int fdt_node(const struct fdt *fdt, const char *path) {
    if (*path != '/') return FDT_NONE;
    int node = node_from(fdt, 0); /* the root */
    while (node >= 0) {
        while (*path == '/') path++;
        if (!*path) return node;
        size_t len = 0;
        while (path[len] && path[len] != '/') len++;
        int child = fdt_first_child(fdt, node);
        while (child >= 0 && !named(fdt, child, path, len)) child = fdt_next_sibling(fdt, child);
        node = child;
        path += len;
    }
    return FDT_NONE;
}

const uint8_t *fdt_property(const struct fdt *fdt, int node, const char *name, uint32_t *len) {
    if (node < 0) return 0;
    struct fdt_item begin = item_at(fdt, (uint32_t)node);
    if (begin.token != FDT_BEGIN_NODE) return 0;
    /* A node's properties come before its children. */
    for (struct fdt_item item = item_at(fdt, begin.next); item.token == FDT_PROP;
         item = item_at(fdt, item.next)) {
        if (!same_text(item.name, name)) continue;
        *len = item.len;
        return item.value;
    }
    return 0;
}

bool fdt_compatible(const struct fdt *fdt, int node, const char *name) {
    uint32_t len = 0;
    const char *list = (const char *)fdt_property(fdt, node, "compatible", &len);
    /* The list is strings one after another, each with its terminator. */
    for (uint32_t at = 0; list && at < len;) {
        uint32_t same = 0;
        while (at + same < len && name[same] && list[at + same] == name[same]) same++;
        if (!name[same] && at + same < len && !list[at + same]) return true;
        while (at < len && list[at]) at++;
        at++;
    }
    return false;
}

int fdt_next_compatible(const struct fdt *fdt, int after, const char *name, int *parent) {
    int ancestors[FDT_DEEPEST]; /* the nodes the walk is inside, outermost first */
    unsigned depth = 0;
    for (struct fdt_item item = item_at(fdt, 0); item.token != FDT_END; item = item_at(fdt, item.next)) {
        if (item.token == FDT_END_NODE) {
            if (depth == 0) break;
            depth--;
        } else if (item.token == FDT_BEGIN_NODE) {
            if (depth == FDT_DEEPEST) break;
            int node = (int)item.at;
            if (depth > 0 && node > after && fdt_compatible(fdt, node, name)) {
                *parent = ancestors[depth - 1];
                return node;
            }
            ancestors[depth++] = node;
        }
    }
    return FDT_NONE;
}

bool fdt_property_number(const struct fdt *fdt, int node, const char *name, uint64_t *out) {
    uint32_t len;
    const uint8_t *value = fdt_property(fdt, node, name, &len);
    if (!value || (len != 4 && len != 8)) return false;
    *out = fdt_number(value, len / 4);
    return true;
}

uint32_t fdt_cells(const struct fdt *fdt, int node, const char *name, uint32_t otherwise) {
    uint64_t cells;
    return fdt_property_number(fdt, node, name, &cells) && cells <= UINT32_MAX
           ? (uint32_t)cells : otherwise;
}

bool fdt_reservation(const struct fdt *fdt, uint32_t index, uint64_t *base, uint64_t *len) {
    /* The block is a list of (address, size) pairs that ends with a pair of zeroes. */
    for (uint32_t i = 0, offset = fdt->reservations; inside(offset, 16, fdt->size);
         i++, offset += 16) {
        *base = fdt_number(fdt->blob + offset, 2);
        *len = fdt_number(fdt->blob + offset + 8, 2);
        if (!*base && !*len) return false;
        if (i == index) return true;
    }
    return false;
}
