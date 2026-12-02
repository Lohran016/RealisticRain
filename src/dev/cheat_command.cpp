// The game's console command 'cheat' (cheat load_truck / export_truck: the truck switch of the truck test window and of
// tools/truck_matrix). Moved here from the player's plugin on 2026-11-04 (GameMemory::EnableCheatCommand before).

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <optional>

#include "dev/dev_host.h"
#include "utils/seh.h"

namespace rr::dev {
namespace {

struct Sections {
    std::uintptr_t image = 0, textBegin = 0, textEnd = 0, rdataBegin = 0, rdataEnd = 0, dataBegin = 0, dataEnd = 0;
};

Sections ScanSections() {
    Sections s;
    HMODULE exe = GetModuleHandleW(nullptr);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const std::uint8_t*>(exe) + dos->e_lfanew);
    s.image = reinterpret_cast<std::uintptr_t>(exe);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char name[9] = {};
        std::memcpy(name, sec[i].Name, 8);
        const std::uintptr_t b = s.image + sec[i].VirtualAddress, e = b + sec[i].Misc.VirtualSize;
        if (std::strcmp(name, ".text") == 0) s.textBegin = b, s.textEnd = e;
        if (std::strcmp(name, ".rdata") == 0) s.rdataBegin = b, s.rdataEnd = e;
        if (std::strcmp(name, ".data") == 0) s.dataBegin = b, s.dataEnd = e;
    }
    return s;
}

std::optional<std::uintptr_t> ReadPointer(std::uintptr_t address) {
    if (address < 0x10000 || (address % 8) != 0) return std::nullopt;
    std::uintptr_t v = 0;
    if (!GuardedInvoke([&] { std::memcpy(&v, reinterpret_cast<const void*>(address), 8); })) return std::nullopt;
    return v;
}

} // namespace

// A console command is a node {next, prev, name, handler, flags, hash} in a list; the game registers each at startup
// through one routine (register(node, flags): its double-registration message, then the name's hash, then the list head).
// ETS2 1.61.1.9 keeps the node of `cheat` (name, handler exe+0x5b5530) in .data and no code ever registers it; its handler
// then asks only for g_developer > 0 (reverse engineered 2026-11-04 for the truck switch of tools/truck_matrix).
// The same layout was checked offline on the executables of 2026-11-09 (ETS2 1.62 and ATS 1.62.1.1; no address assumed): exactly
// one "cheat" string and one double-registration message, one node naming the command with its handler in the code and both
// links empty, one routine with the prologue below that loads the message (14 loads of it in the code, in both games), and the
// handler's gate is the cvar object the game fills with the name "g_developer". ATS's handler also has load_car / export_car
// next to load_truck / export_truck (the same "-k" argument).
bool EnableCheatCommand() {
    const Sections s = ScanSections();
    if (!s.textBegin || !s.rdataBegin || !s.dataBegin) {
        LogWarn("enable_cheat: the game's sections were not found");
        return false;
    }
    // A NUL-terminated string in .rdata, preceded by a NUL: its address, when there is exactly one.
    auto findString = [&](const char* text) -> std::uintptr_t {
        const std::size_t n = std::strlen(text);
        std::uintptr_t found = 0;
        int count = 0;
        GuardedInvoke([&] {
            const auto* p = reinterpret_cast<const char*>(s.rdataBegin);
            const std::size_t size = s.rdataEnd - s.rdataBegin;
            for (std::size_t i = 1; i + n < size; ++i)
                if (p[i] == text[0] && p[i - 1] == '\0' && p[i + n] == '\0' && std::memcmp(p + i, text, n) == 0) {
                    found = s.rdataBegin + i;
                    ++count;
                }
        });
        return count == 1 ? found : 0;
    };
    const std::uintptr_t name = findString("cheat");
    const std::uintptr_t message = findString("[cmd] Attempt to double register command '%s'.");
    if (!name || !message) {
        LogWarn("enable_cheat: strings not found (name {}, message {}): another game version?", name != 0, message != 0);
        return false;
    }
    // The node: the one 8-aligned pointer to the name in .data, with the handler (code) after it.
    std::uintptr_t node = 0;
    int nodes = 0;
    GuardedInvoke([&] {
        for (std::uintptr_t a = (s.dataBegin + 7) & ~std::uintptr_t{7}; a + 8 <= s.dataEnd; a += 8)
            if (*reinterpret_cast<const std::uintptr_t*>(a) == name) {
                node = a - 0x10;
                ++nodes;
            }
    });
    const auto handler = nodes == 1 ? ReadPointer(node + 0x18) : std::nullopt;
    if (nodes != 1 || !handler || *handler < s.textBegin || *handler >= s.textEnd) {
        LogWarn("enable_cheat: {} nodes name the command{}", nodes, nodes == 1 ? ", without a handler in the code" : "");
        return false;
    }
    const auto next = ReadPointer(node), prev = ReadPointer(node + 8);
    if (!next || !prev) return false;
    if (*next || *prev) {
        LogInfo("enable_cheat: the console command 'cheat' is already registered");
        return true;
    }
    // The routine: the one function in the code with its prologue (mov [rsp+8],rbx; mov [rsp+10h],rsi; push rdi;
    // sub rsp,20h; mov rdi,rcx; mov esi,edx; add rcx,10h; call lookup) that loads the message (lea rcx, [rip + message])
    // within its first 0x48 bytes. The message itself is loaded from 14 places (copies of the routine inlined elsewhere).
    static const std::uint8_t kPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83,
                                             0xEC, 0x20, 0x48, 0x8B, 0xF9, 0x8B, 0xF2, 0x48, 0x83, 0xC1, 0x10, 0xE8};
    std::uintptr_t fn = 0;
    int fns = 0, prologues = 0;
    GuardedInvoke([&] {
        const auto* p = reinterpret_cast<const std::uint8_t*>(s.textBegin);
        const std::size_t size = s.textEnd - s.textBegin;
        for (std::size_t i = 0; i + 0x48 <= size; ++i) {
            if (p[i] != 0x48 || std::memcmp(p + i, kPrologue, sizeof(kPrologue)) != 0) continue;
            ++prologues;
            for (std::size_t k = i + sizeof(kPrologue); k + 7 <= i + 0x48; ++k) {
                if (p[k] != 0x48 || p[k + 1] != 0x8D || p[k + 2] != 0x0D) continue;
                std::int32_t disp;
                std::memcpy(&disp, p + k + 3, 4);
                if (s.textBegin + k + 7 + static_cast<std::intptr_t>(disp) == message) {
                    fn = s.textBegin + i;
                    ++fns;
                    break;
                }
            }
        }
    });
    if (fns != 1) {
        LogWarn("enable_cheat: registration routine not found ({} with its prologue, {} of them loading its message)", prologues, fns);
        return false;
    }
    using RegisterFn = void (*)(void* node, int flags);
    unsigned long code = 0;
    if (!GuardedInvoke([&] { reinterpret_cast<RegisterFn>(fn)(reinterpret_cast<void*>(node), 1); }, &code)) {
        LogError("enable_cheat: registering raised exception {:#010x}", code);
        return false;
    }
    const auto linked = ReadPointer(node + 8);
    LogInfo("enable_cheat: console command 'cheat' registered (node exe+{:#x}, handler exe+{:#x}, routine exe+{:#x}){}", node - s.image,
            *handler - s.image, fn - s.image, linked && *linked ? "" : " - but it is not linked");
    return linked && *linked;
}

} // namespace rr::dev
