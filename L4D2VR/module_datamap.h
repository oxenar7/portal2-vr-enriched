#pragma once
// Datamap fields of a loaded game module, found at run time by name and type
// (PortalDiagnostics::FieldOffset), so one lookup serves every supported game build.
#include "portal_diagnostics.h"
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace ModuleDatamap {

inline constexpr int kFieldEhandle = 13;

// True when every page of [address, address + size) is committed and readable.
inline bool ReadableRange(std::uintptr_t address, std::size_t size)
{
    const std::uintptr_t end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<const void *>(address), &info, sizeof(info)) ||
            info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                              PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        address = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
    return true;
}

// The module's initialized, non-executable sections: where datamaps and their names live.
inline std::vector<PortalDiagnostics::Section> DataSections(std::uintptr_t base)
{
    std::vector<PortalDiagnostics::Section> sections;
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return sections;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return sections;
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) ||
            !(section->Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA))
            continue;
        const std::uintptr_t address = base + section->VirtualAddress;
        const std::size_t size = (std::min)(section->Misc.VirtualSize, section->SizeOfRawData);
        if (size && ReadableRange(address, size))
            sections.push_back({reinterpret_cast<const unsigned char *>(address), size, address});
    }
    return sections;
}

// The field of that name and type below maxOffset; 0 when missing or ambiguous (none of the
// fields looked up this way sits at offset 0).
inline std::uint32_t Field(std::uintptr_t base, const char *name, int type, std::uint32_t maxOffset)
{
    const auto offset = PortalDiagnostics::FieldOffset(DataSections(base), name, type, maxOffset);
    return offset ? *offset : 0;
}

} // namespace ModuleDatamap
