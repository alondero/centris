#include "runtime.h"
#if RT_CPU_PPC

enum {
    cfragConnectionIDErr = -2801,
    cfragNoSymbolErr = -2802,
    cfragNoLibraryErr = -2804,
    cfragFragmentFormatErr = -2806,
    cfragNoClientMemErr = -2810,
    cfragInitFunctionErr = -2821,
};

enum { FIND_EXISTING = 0x2, NEW_PRIVATE_COPY = 0x4 };

#define NO_OFFSET 0xFFFFFFFFu

typedef struct {
    const MemoryFragment *fragment;
    uint32_t container, data;
    int references;
    bool private_copy;
} Connection;

static Connection *connections;
static uint32_t connection_count;

static Connection *connection_by_id(uint32_t id) {
    if (id == 0 || id > connection_count || !connections[id - 1].references) return NULL;
    return &connections[id - 1];
}

static uint32_t new_connection_id(void) {
    for (uint32_t i = 0; i < connection_count; i++)
        if (!connections[i].references) return i + 1;
    Connection *grown = (Connection *)realloc(connections, (connection_count + 1) * sizeof *connections);
    if (!grown) rt_fatal("out of memory for code fragment connections");
    connections = grown;
    return ++connection_count;
}

static uint32_t shared_connection_id(const MemoryFragment *fragment, uint32_t container) {
    for (uint32_t i = 0; i < connection_count; i++)
        if (connections[i].references && !connections[i].private_copy && connections[i].fragment == fragment &&
            connections[i].container == container)
            return i + 1;
    return 0;
}

static uint32_t address_in(uint32_t data, uint32_t offset) { return offset == NO_OFFSET ? 0 : data + offset; }

static const MemoryFragment *fragment_loaded_at(uint32_t address, uint32_t length) {
    for (int i = 0; i < rt_fragment.memory_fragment_count; i++) {
        const MemoryFragment *f = &rt_fragment.memory_fragments[i];
        if (length < f->container_size || address > ADDR_MASK - f->container_size) continue;
        if (memcmp(mem + address, f->container, f->container_size) == 0) return f;
    }
    return NULL;
}

static uint32_t new_data(const MemoryFragment *fragment) {
    uint32_t data = mm_new_ptr(fragment->data_size);
    if (!data) return 0;
    memcpy(mem + data, fragment->data, fragment->data_size);
    for (int i = 0; i < fragment->pointer_count; i++) {
        uint32_t pointer = data + fragment->pointers[i];
        WR32(pointer, RD32(pointer) + data);
    }
    ppc_clear_absent_weak_imports(fragment->weak_slots, fragment->weak_slot_count, data);
    return data;
}

static int initialise(uint32_t id, uint32_t length, uint32_t name) {
    Connection c = connections[id - 1];
    if (c.fragment->init_offset == NO_OFFSET) return noErr;
    uint32_t block = mm_new_ptr(INIT_BLOCK_SIZE);
    if (!block) return cfragNoClientMemErr;
    memset(mem + block, 0, INIT_BLOCK_SIZE);
    WR32(block + INIT_BLOCK_CONNECTION, id);
    WR32(block + INIT_BLOCK_LOCATOR_KIND, MEMORY_LOCATOR);
    WR32(block + INIT_BLOCK_MEMORY_ADDRESS, c.container);
    WR32(block + INIT_BLOCK_MEMORY_LENGTH, length);
    WR32(block + INIT_BLOCK_FRAGMENT_NAME, name);
    bool accepted = (int16_t)guest_call(address_in(c.data, c.fragment->init_offset), 'W', "L", block) == noErr;
    mm_dispose_ptr(block);
    return accepted ? noErr : cfragInitFunctionErr;
}

static int connect(uint32_t address, uint32_t length, uint32_t name, uint32_t flags, uint32_t *id) {
    const MemoryFragment *fragment = fragment_loaded_at(address, length);
    if (!fragment) {
        rt_warn_once("GetMemFragment", "GetMemFragment: no recompiled fragment matches the %u bytes at %08X. Name the "
                     "resource they come from in a [[ppc.fragment]] of game.toml", length, address);
        return cfragFragmentFormatErr;
    }
    bool private_copy = flags & NEW_PRIVATE_COPY;
    if (!private_copy) {
        *id = shared_connection_id(fragment, address);
        if (*id && !(flags & FIND_EXISTING)) connections[*id - 1].references++;
        if (*id) return noErr;
        if (flags & FIND_EXISTING) return cfragNoLibraryErr;
    }
    uint32_t data = new_data(fragment);
    if (!data) return cfragNoClientMemErr;
    *id = new_connection_id();
    connections[*id - 1] = (Connection){ fragment, address, data, 1, private_copy };
    int error = initialise(*id, length, name);
    if (!error) return noErr;
    connections[*id - 1].references = 0;
    mm_dispose_ptr(data);
    return error;
}

static void terminate(Connection *connection) {
    Connection closed = *connection;
    connection->references = 0;
    if (closed.fragment->term_offset != NO_OFFSET) guest_call(address_in(closed.data, closed.fragment->term_offset), 'V', "");
    mm_dispose_ptr(closed.data);
}

void ppc_close_all_connections(void) {
    for (uint32_t id = connection_count; id > 0; id--)
        if (connection_by_id(id)) terminate(connection_by_id(id));
}

static void copy_string(uint32_t from, uint32_t to) {
    uint32_t length = RD8(from);
    for (uint32_t i = 0; i <= length; i++) WR8(to + i, RD8(from + i));
}

static bool string_equals(uint32_t string, const char *text) {
    uint32_t length = RD8(string);
    if (strlen(text) != length) return false;
    for (uint32_t i = 0; i < length; i++)
        if (RD8(string + 1 + i) != (uint8_t)text[i]) return false;
    return true;
}

static void return_error(int error) { ppc.r[3] = (uint32_t)error; }

void ppc_custom_GetMemFragment(void) {
    uint32_t address = ppc.r[3] & ADDR_MASK, length = ppc.r[4], name = ppc.r[5], flags = ppc.r[6];
    uint32_t connection_out = ppc.r[7], main_out = ppc.r[8], message_out = ppc.r[9];
    uint32_t id = 0, main_address = 0;
    int error = connect(address, length, name, flags, &id);
    if (error) {
        id = 0;
        if (message_out && name) copy_string(name, message_out);
    } else {
        main_address = address_in(connections[id - 1].data, connections[id - 1].fragment->main_offset);
    }
    if (connection_out) WR32(connection_out, id);
    if (main_out) WR32(main_out, main_address);
    return_error(error);
}

void ppc_custom_CloseConnection(void) {
    Connection *connection = connection_by_id(RD32(ppc.r[3]));
    if (!connection) {
        return_error(cfragConnectionIDErr);
        return;
    }
    if (connection->references > 1) connection->references--;
    else terminate(connection);
    return_error(noErr);
}

void ppc_custom_FindSymbol(void) {
    uint32_t name = ppc.r[4], address_out = ppc.r[5], class_out = ppc.r[6];
    const Connection *connection = connection_by_id(ppc.r[3]);
    if (!connection) {
        return_error(cfragConnectionIDErr);
        return;
    }
    for (int i = 0; i < connection->fragment->export_count; i++) {
        const FragmentExport *e = &connection->fragment->exports[i];
        if (!string_equals(name, e->name)) continue;
        if (address_out) WR32(address_out, e->value + (e->in_data ? connection->data : 0));
        if (class_out) WR8(class_out, e->symbol_class);
        return_error(noErr);
        return;
    }
    return_error(cfragNoSymbolErr);
}

#endif
