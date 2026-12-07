#pragma once

// Where networked client fields live, read from the client's own receive tables
// (IBaseClientDLL::GetAllClasses) rather than written down per build. The table layout is the
// engine's (dt_recv.h), the same in Portal 2 and the games built on it; the walk reads every
// pointer through Readable, so a different layout finds nothing instead of crashing.
//
// Portal 2 and Thinking with Time Machine (client.dll read offline, 2026-12-07): GetAllClasses is
// CHLClient's slot 8 (mov eax,[head]; ret); DT_BaseAnimating m_nSequence at 0xCF4 (4 bytes) and
// DT_BaseEntity m_nModelIndex at 0x350 (2 bytes) in both.

#include "portal2_vgui.h"
#include "verified_portal_symbols.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ClientNetvars {

struct RecvTable;

struct RecvProp {
    const char *name;
    int type;
    int flags;
    int stringBufferSize;
    bool insideArray;
    const void *extraData;
    RecvProp *arrayProp;
    void *arrayLengthProxy;
    void *proxy;
    void *dataTableProxy;
    RecvTable *dataTable;
    int offset;
    int elementStride;
    int elements;
    const char *parentArrayName;
};
static_assert(sizeof(void *) != 4 || sizeof(RecvProp) == 0x3C, "dt_recv.h RecvProp is 0x3C bytes on x86");

struct RecvTable {
    RecvProp *props;
    int count;
    void *decoder;
    const char *name;
    bool initialized;
    bool inMainList;
};

struct ClientClass {
    void *create;
    void *createEvent;
    const char *networkName;
    RecvTable *table;
    ClientClass *next;
    int classId;
};

inline constexpr int kInt = 0;        // DPT_Int
inline constexpr int kDataTable = 6;  // DPT_DataTable

inline constexpr Portal2Vgui::Slot GetAllClasses{8, "A1 ? ? ? ? C3", "GetAllClasses"};

inline bool Readable(const void *address, std::size_t length)
{
    return VerifiedPortalSymbols::Detail::Readable(address, length, false);
}

inline bool NameIs(const char *name, const char *wanted)
{
    const std::size_t length = std::strlen(wanted) + 1;
    return name && Readable(name, length) && std::memcmp(name, wanted, length) == 0;
}

// A table by name, searched below `table` through its data-table props.
inline const RecvTable *FindTable(const RecvTable *table, const char *name, int depth = 0)
{
    if (!table || depth > 24 || !Readable(table, sizeof(RecvTable)))
        return nullptr;
    if (NameIs(table->name, name))
        return table;
    if (table->count <= 0 || table->count > 4096 ||
        !Readable(table->props, sizeof(RecvProp) * static_cast<std::size_t>(table->count)))
        return nullptr;
    for (int i = 0; i < table->count; ++i) {
        const RecvProp &prop = table->props[i];
        if (prop.type == kDataTable && prop.dataTable)
            if (const RecvTable *found = FindTable(prop.dataTable, name, depth + 1))
                return found;
    }
    return nullptr;
}

inline const RecvTable *FindTable(const ClientClass *classes, const char *name)
{
    for (int count = 0; classes && count < 4096 && Readable(classes, sizeof(ClientClass));
         classes = classes->next, ++count)
        if (const RecvTable *found = FindTable(classes->table, name))
            return found;
    return nullptr;
}

// The offset of an integer prop directly in the named table; -1 when there is none or it is not
// an integer at a plausible place.
inline int IntOffset(const ClientClass *classes, const char *table, const char *prop)
{
    const RecvTable *found = FindTable(classes, table);
    if (!found)
        return -1;
    for (int i = 0; i < found->count; ++i) {
        const RecvProp &candidate = found->props[i];
        if (NameIs(candidate.name, prop))
            return candidate.type == kInt && candidate.offset > 0 && candidate.offset < 0x4000 ?
                candidate.offset : -1;
    }
    return -1;
}

// The client's class list, when the interface's slot holds the expected code.
inline const ClientClass *Classes(void *baseClient)
{
    if (!baseClient || !Portal2Vgui::VerifyCode(Portal2Vgui::SlotCode(baseClient, GetAllClasses.index),
            GetAllClasses.signature))
        return nullptr;
    return Portal2Vgui::CallSlot<const ClientClass *>(baseClient, GetAllClasses.index);
}

} // namespace ClientNetvars
