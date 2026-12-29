#include "diagnostic.h"

#include <algorithm>
#include <cstring>

#include "journal.h"

namespace {

unsigned long long asNumber(const void* p) { return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p)); }

// "module+position", or the kind of memory if the address belongs to no module.
std::string place(const void* address, const Module* client, bool withFunction) {
    const auto a = reinterpret_cast<uintptr_t>(address);
    if (client && client->base) {
        const auto start = reinterpret_cast<uintptr_t>(client->base);
        if (a >= start && a - start < client->byteSize) return format("image+%llx", static_cast<unsigned long long>(a - start));
    }
    MEMORY_BASIC_INFORMATION i{};
    if (!VirtualQuery(address, &i, sizeof(i))) return "invalid address";
    if (i.State == MEM_FREE) return "unallocated address";
    if (i.State == MEM_RESERVE) return "address reserved but not usable";
    if (i.Type != MEM_IMAGE) return format("memory outside modules, protection %02lx", i.Protect);

    const auto* base = static_cast<const uint8_t*>(i.AllocationBase);
    const auto position = static_cast<uint32_t>(a - reinterpret_cast<uintptr_t>(base));
    wchar_t filePath[1024] = {};
    std::string name = "unknown module";
    if (GetModuleFileNameW(static_cast<HMODULE>(i.AllocationBase), filePath, 1023)) {
        const std::wstring fullName = filePath;
        name = toUtf8(fullName.substr(fullName.find_last_of(L'\\') + 1));
    }
    std::string text = name + format("+%x", position);
    if (!withFunction) return text;
    ImagePe headers, image;
    std::string error, function;
    uint32_t delta = 0;
    if (headers.parse(base, 4096, true, error) && image.parse(base, headers.imageSize(), true, error) &&
        image.nearestExport(position, function, delta))
        text += " (" + function + format("+%x)", delta);
    return text;
}

const char* accessType(const Crash& a) {
    if (a.infoCount < 2) return "";
    switch (a.accessInfo[0]) {
        case 0: return "read";
        case 1: return "write";
        case 8: return "execute";
        default: return "unknown";
    }
}

}  // namespace

std::string describeCrash(const Crash& a, const Module* client) {
    std::string s = format("exception %08lx", a.code);
    if (a.infoCount >= 2) s += std::string(" (") + accessType(a) + ")";
    s += " in " + place(a.address, client, false);
    if (!client || !client->base) return s;
    // First caller located in the client: this is what leads back to the cause.
    for (int i = 1; i < a.depth; ++i) {
        const auto p = reinterpret_cast<uintptr_t>(a.stack[i]), start = reinterpret_cast<uintptr_t>(client->base);
        if (p >= start && p - start < client->byteSize) return s + ", called from " + place(a.stack[i], client, false);
    }
    return s;
}

void logCrash(const Crash& a, const Module* client) {
    journal::line(format("    exception %08lx at address %016llx: ", a.code, asNumber(a.address)) + place(a.address, client, true));
    if (a.infoCount >= 2) {
        const auto* target = reinterpret_cast<const void*>(a.accessInfo[1]);
        journal::line(format("    %s access to %016llx: ", accessType(a), asNumber(target)) + place(target, client, true));
    }
    const CONTEXT& c = a.contextRecord;
    journal::line(format("    rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx", c.Rax, c.Rbx, c.Rcx, c.Rdx));
    journal::line(format("    rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx", c.Rsi, c.Rdi, c.Rbp, c.Rsp));
    journal::line(format("    r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx", c.R8, c.R9, c.R10, c.R11));
    journal::line(format("    r12=%016llx r13=%016llx r14=%016llx r15=%016llx", c.R12, c.R13, c.R14, c.R15));
    for (int i = 0; i < a.depth; ++i)
        journal::line(format("    stack %02d  %016llx  ", i, asNumber(a.stack[i])) + place(a.stack[i], client, true));
}
