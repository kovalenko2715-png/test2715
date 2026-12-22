// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BinarySymbols.h"

#include "release_exports.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor {

namespace fs = std::filesystem;

namespace {

    // bounds-checked little- or big-endian reads; a read past the end throws SymbolsMalformed, which
    // checkReleaseBinary turns into its "cannot read" problem
    struct SymbolsMalformed {
        std::string why;
    };

    struct SymbolBytes {
        std::span<const uint8_t> data;
        bool little = true;

        bool has(uint64_t at, uint64_t size) const { return at <= data.size() && size <= data.size() - at; }
        void need(uint64_t at, uint64_t size, const char* what) const {
            if (!has(at, size)) throw SymbolsMalformed{std::string(what) + " lies past the end of the file"};
        }
        uint8_t u8(uint64_t at) const {
            need(at, 1, "a header field");
            return data[at];
        }
        uint16_t u16(uint64_t at) const {
            need(at, 2, "a header field");
            const uint8_t* p = data.data() + at;
            return little ? static_cast<uint16_t>(p[0] | (p[1] << 8)) : static_cast<uint16_t>((p[0] << 8) | p[1]);
        }
        uint32_t u32(uint64_t at) const {
            need(at, 4, "a header field");
            const uint8_t* p = data.data() + at;
            return little ? (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24)
                          : ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        }
        uint64_t u64(uint64_t at) const {
            const uint64_t a = u32(at), b = u32(at + 4);
            return little ? a | (b << 32) : (a << 32) | b;
        }
        // a NUL-terminated name at `at`, within [at, limit)
        std::string name(uint64_t at, uint64_t limit) const {
            limit = std::min<uint64_t>(limit, data.size());
            if (at >= limit) throw SymbolsMalformed{"a name lies outside its string table"};
            const char* start = reinterpret_cast<const char*>(data.data() + at);
            return std::string(start, strnlen(start, static_cast<size_t>(limit - at)));
        }
        // a fixed-size, NUL-padded name (PE section, Mach-O segment and section names)
        std::string fixedName(uint64_t at, size_t size) const {
            need(at, size, "a name");
            const char* start = reinterpret_cast<const char*>(data.data() + at);
            return std::string(start, strnlen(start, size));
        }
    };

    // a table no real binary comes near: a corrupt count cannot make the check loop for hours
    constexpr uint64_t kMaxSymbolEntries = 1u << 24;

    bool hasNamePrefix(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

    bool symbolMatches(const std::string& pattern, const std::string& symbol) {
        if (!pattern.empty() && pattern.back() == '*') return symbol.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
        return pattern == symbol;
    }

    // ELF and PE section names that hold debug information (.gnu_debuglink only names the split file)
    bool isDebugSectionName(const std::string& name) {
        return hasNamePrefix(name, ".debug") || hasNamePrefix(name, ".zdebug") || hasNamePrefix(name, ".stab") || name == ".gdb_index" ||
               name == ".gnu_debugdata";
    }

    // ------------------------------------------------------------------------------------------ ELF

    void readElf(const SymbolBytes& file, BinarySymbolReport& report) {
        report.format = "ELF";
        report.platform = "linux";
        const uint8_t elfClass = file.u8(4), encoding = file.u8(5);
        if ((elfClass != 1 && elfClass != 2) || (encoding != 1 && encoding != 2)) throw SymbolsMalformed{"an unknown ELF class or byte order"};
        const bool is64 = elfClass == 2;
        const SymbolBytes e{file.data, encoding == 1};
        e.need(0, is64 ? 64 : 52, "the ELF header");
        const uint16_t type = e.u16(16), machine = e.u16(18);
        const uint64_t phoff = is64 ? e.u64(32) : e.u32(28);
        const uint64_t shoff = is64 ? e.u64(40) : e.u32(32);
        const uint16_t phentsize = e.u16(is64 ? 54 : 42), phnum = e.u16(is64 ? 56 : 44);
        const uint16_t shentsize = e.u16(is64 ? 58 : 46);
        uint64_t shnum = e.u16(is64 ? 60 : 48);
        uint32_t shstrndx = e.u16(is64 ? 62 : 50);

        // PT_INTERP: an executable (a PIE is ET_DYN with an interpreter); Android's is /system/bin/linker
        bool interpreter = false;
        if (phnum > 0) {
            if (phentsize < (is64 ? 56 : 32)) throw SymbolsMalformed{"program headers smaller than the format's"};
            for (uint16_t i = 0; i < phnum; i++) {
                const uint64_t ph = phoff + (uint64_t)i * phentsize;
                e.need(ph, phentsize, "a program header");
                if (e.u32(ph) != 3) continue;   // PT_INTERP
                interpreter = true;
                const uint64_t offset = is64 ? e.u64(ph + 8) : e.u32(ph + 4);
                const uint64_t size = is64 ? e.u64(ph + 32) : e.u32(ph + 16);
                e.need(offset, size, "the interpreter path");
                if (e.name(offset, offset + size).find("/system/bin/linker") != std::string::npos) report.platform = "android";
            }
        }
        report.executable = type == 2 || (type == 3 && interpreter);   // ET_EXEC, or ET_DYN with an interpreter

        if (shoff == 0) throw SymbolsMalformed{"no section headers (the check reads them)"};
        if (shentsize < (is64 ? 64 : 40)) throw SymbolsMalformed{"section headers smaller than the format's"};
        e.need(shoff, shentsize, "the section headers");
        // extended numbering: section 0 holds the real count and the names' index
        if (shnum == 0) shnum = is64 ? e.u64(shoff + 32) : e.u32(shoff + 20);
        if (shstrndx == 0xFFFF) shstrndx = e.u32(shoff + (is64 ? 40 : 24));
        if (shnum > 0xFFFFFF) throw SymbolsMalformed{"an impossible section count"};
        e.need(shoff, shnum * shentsize, "the section headers");

        struct Section {
            uint32_t name = 0, type = 0, link = 0;
            uint64_t offset = 0, size = 0, entsize = 0;
        };
        std::vector<Section> sections(static_cast<size_t>(shnum));
        for (uint64_t i = 0; i < shnum; i++) {
            const uint64_t sh = shoff + i * shentsize;
            Section& s = sections[static_cast<size_t>(i)];
            s.name = e.u32(sh);
            s.type = e.u32(sh + 4);
            s.offset = is64 ? e.u64(sh + 24) : e.u32(sh + 16);
            s.size = is64 ? e.u64(sh + 32) : e.u32(sh + 20);
            s.link = e.u32(sh + (is64 ? 40 : 24));
            s.entsize = is64 ? e.u64(sh + 56) : e.u32(sh + 36);
        }
        if (shstrndx >= sections.size()) throw SymbolsMalformed{"no section name table"};
        const Section& names = sections[shstrndx];
        e.need(names.offset, names.size, "the section name table");

        for (const Section& s : sections) {
            if (s.type == 0) continue;   // SHT_NULL
            const std::string name = e.name(names.offset + s.name, names.offset + names.size);
            if (s.type == 2) report.hasSymbolTable = true;   // SHT_SYMTAB
            if (isDebugSectionName(name)) report.debugSections.push_back(name);
            if (name == ".note.android.ident") report.platform = "android";
        }

        // the dynamic symbols it defines with default or protected visibility, global, weak or unique
        std::set<uint64_t> copied;
        const uint32_t copyType = machine == 62 || machine == 3 ? 5u : machine == 183 ? 1024u : machine == 40 ? 20u : 0u;
        for (size_t index = 0; index < sections.size(); index++) {
            const Section& symbols = sections[index];
            if (symbols.type != 11) continue;   // SHT_DYNSYM
            const uint64_t entry = is64 ? 24 : 16;
            if (symbols.entsize != entry) throw SymbolsMalformed{".dynsym entries of the wrong size"};
            if (symbols.link >= sections.size()) throw SymbolsMalformed{".dynsym names no string table"};
            const Section& strings = sections[symbols.link];
            e.need(symbols.offset, symbols.size, ".dynsym");
            e.need(strings.offset, strings.size, ".dynstr");
            const uint64_t count = symbols.size / entry;
            if (count > kMaxSymbolEntries) throw SymbolsMalformed{"an impossible .dynsym size"};
            // the targets of copy relocations: a library's data the loader copies into the executable
            for (const Section& relocations : sections) {
                if ((relocations.type != 4 && relocations.type != 9) || relocations.link != index || copyType == 0) continue;
                const uint64_t size = relocations.type == 4 ? (is64 ? 24 : 12) : (is64 ? 16 : 8);
                e.need(relocations.offset, relocations.size, "a relocation table");
                const uint64_t relocationCount = relocations.size / size;
                if (relocationCount > kMaxSymbolEntries) throw SymbolsMalformed{"an impossible relocation table size"};
                for (uint64_t r = 0; r < relocationCount; r++) {
                    const uint64_t info = is64 ? e.u64(relocations.offset + r * size + 8) : e.u32(relocations.offset + r * size + 4);
                    const uint64_t relocationType = is64 ? (info & 0xffffffffu) : (info & 0xffu);
                    if (relocationType == copyType) copied.insert(is64 ? info >> 32 : info >> 8);
                }
            }
            for (uint64_t i = 1; i < count; i++) {
                const uint64_t at = symbols.offset + i * entry;
                const uint32_t nameOffset = e.u32(at);
                const uint8_t info = e.u8(at + (is64 ? 4 : 12)), other = e.u8(at + (is64 ? 5 : 13));
                const uint16_t sectionIndex = e.u16(at + (is64 ? 6 : 14));
                const uint8_t binding = info >> 4, visibility = other & 3;
                // (a copy relocation's target is a library's data the loader places here, not an export)
                if (sectionIndex == 0 || (binding != 1 && binding != 2 && binding != 10) || visibility == 1 || visibility == 2 || copied.count(i))
                    continue;
                report.exportedSymbols.push_back(e.name(strings.offset + nameOffset, strings.offset + strings.size));
            }
        }
    }

    // ------------------------------------------------------------------------------------------- PE

    void readPe(const SymbolBytes& b, BinarySymbolReport& report) {
        report.format = "PE";
        report.platform = "windows";
        const uint32_t pe = b.u32(0x3C);
        b.need(pe, 24, "the PE header");
        if (std::memcmp(b.data.data() + pe, "PE\0\0", 4) != 0) throw SymbolsMalformed{"no PE signature"};
        const uint64_t coff = pe + 4;
        const uint16_t sectionCount = b.u16(coff + 2);
        const uint32_t symbolTable = b.u32(coff + 8), symbolCount = b.u32(coff + 12);
        const uint16_t optionalSize = b.u16(coff + 16), characteristics = b.u16(coff + 18);
        report.executable = (characteristics & 0x2000) == 0;   // IMAGE_FILE_DLL
        if (symbolTable != 0 && symbolCount != 0) report.hasSymbolTable = true;

        const uint64_t optional = coff + 20;
        const uint16_t magic = b.u16(optional);
        if (magic != 0x10B && magic != 0x20B) throw SymbolsMalformed{"an unknown optional header"};
        const bool plus = magic == 0x20B;
        const uint32_t directoryCount = b.u32(optional + (plus ? 108 : 92));
        const uint64_t directories = optional + (plus ? 112 : 96);

        struct Section {
            std::string name;
            uint32_t virtualSize = 0, virtualAddress = 0, rawSize = 0, rawOffset = 0;
        };
        std::vector<Section> sections;
        const uint64_t table = optional + optionalSize;
        for (uint16_t i = 0; i < sectionCount; i++) {
            const uint64_t at = table + (uint64_t)i * 40;
            Section s;
            s.name = b.fixedName(at, 8);
            s.virtualSize = b.u32(at + 8);
            s.virtualAddress = b.u32(at + 12);
            s.rawSize = b.u32(at + 16);
            s.rawOffset = b.u32(at + 20);
            // a long name, "/<offset>" into the COFF string table that follows the symbol table
            if (s.name.size() > 1 && s.name[0] == '/' && symbolTable != 0) {
                const uint64_t strings = symbolTable + (uint64_t)symbolCount * 18;
                const uint64_t offset = std::strtoull(s.name.c_str() + 1, nullptr, 10);
                const uint32_t stringsSize = b.u32(strings);
                if (offset < stringsSize) s.name = b.name(strings + offset, strings + stringsSize);
            }
            if (isDebugSectionName(s.name)) report.debugSections.push_back(s.name);
            sections.push_back(s);
        }
        auto offsetOf = [&](uint32_t rva) -> uint64_t {
            for (const Section& s : sections) {
                const uint32_t span = std::max(s.virtualSize, s.rawSize);
                if (rva >= s.virtualAddress && rva - s.virtualAddress < span) return (uint64_t)s.rawOffset + (rva - s.virtualAddress);
            }
            throw SymbolsMalformed{"an address outside every section"};
        };
        auto directory = [&](uint32_t index, uint32_t& rva, uint32_t& size) {
            rva = size = 0;
            if (index >= directoryCount) return;
            rva = b.u32(directories + index * 8);
            size = b.u32(directories + index * 8 + 4);
        };

        // the export directory: every named export, and those exported by ordinal alone
        uint32_t rva = 0, size = 0;
        directory(0, rva, size);
        if (rva != 0 && size != 0) {
            const uint64_t at = offsetOf(rva);
            const uint32_t base = b.u32(at + 16), functionCount = b.u32(at + 20), nameCount = b.u32(at + 24);
            if (functionCount > kMaxSymbolEntries || nameCount > kMaxSymbolEntries) throw SymbolsMalformed{"an impossible export count"};
            std::vector<bool> named(functionCount, false);
            if (nameCount > 0) {
                const uint64_t namesAt = offsetOf(b.u32(at + 32)), ordinalsAt = offsetOf(b.u32(at + 36));
                for (uint32_t i = 0; i < nameCount; i++) {
                    const uint64_t nameAt = offsetOf(b.u32(namesAt + (uint64_t)i * 4));
                    report.exportedSymbols.push_back(b.name(nameAt, b.data.size()));
                    const uint16_t ordinal = b.u16(ordinalsAt + (uint64_t)i * 2);
                    if (ordinal < functionCount) named[ordinal] = true;
                }
            }
            if (functionCount > 0) {
                const uint64_t functionsAt = offsetOf(b.u32(at + 28));
                for (uint32_t i = 0; i < functionCount; i++)
                    if (!named[i] && b.u32(functionsAt + (uint64_t)i * 4) != 0) report.exportedSymbols.push_back("#" + std::to_string(base + i));
            }
        }

        // the debug directory: a CodeView RSDS/NB10 entry only names the PDB; COFF symbols or CodeView
        // records inside the image are debug information
        directory(6, rva, size);
        if (rva != 0 && size != 0) {
            const uint64_t at = offsetOf(rva);
            if (size / 28 > kMaxSymbolEntries) throw SymbolsMalformed{"an impossible debug directory size"};
            for (uint32_t i = 0; i < size / 28; i++) {
                const uint64_t entry = at + (uint64_t)i * 28;
                const uint32_t type = b.u32(entry + 12), dataSize = b.u32(entry + 16), dataOffset = b.u32(entry + 24);
                if (type == 1) {
                    report.debugSections.push_back("debug directory: COFF symbols");
                } else if (type == 2) {
                    b.need(dataOffset, std::max<uint32_t>(dataSize, 4), "a CodeView record");
                    const std::string signature(reinterpret_cast<const char*>(b.data.data() + dataOffset), 4);
                    if (signature != "RSDS" && signature != "NB10") report.debugSections.push_back("debug directory: embedded CodeView (" + signature + ")");
                }
            }
        }
    }

    // --------------------------------------------------------------------------------------- Mach-O

    void readMachSlice(const SymbolBytes& whole, uint64_t base, uint64_t sliceSize, BinarySymbolReport& report) {
        whole.need(base, sliceSize, "a Mach-O slice");
        const SymbolBytes slice{whole.data.subspan(static_cast<size_t>(base), static_cast<size_t>(sliceSize)), true};
        const uint32_t magic = slice.u32(0);
        bool little = true, is64 = false;
        if (magic == 0xFEEDFACE) is64 = false;
        else if (magic == 0xFEEDFACF) is64 = true;
        else if (magic == 0xCEFAEDFE) little = false;
        else if (magic == 0xCFFAEDFE) { little = false; is64 = true; }
        else throw SymbolsMalformed{"a slice that is not a Mach-O image"};
        const SymbolBytes m{slice.data, little};
        report.executable = m.u32(12) == 2;   // MH_EXECUTE
        const uint32_t commandCount = m.u32(16);
        if (commandCount > 65536) throw SymbolsMalformed{"an impossible load command count"};
        uint64_t at = is64 ? 32 : 28;
        uint32_t symbolOffset = 0, symbolCount = 0, stringOffset = 0, stringSize = 0;
        bool symtab = false;
        for (uint32_t i = 0; i < commandCount; i++) {
            const uint32_t command = m.u32(at), size = m.u32(at + 4);
            if (size < 8) throw SymbolsMalformed{"a load command smaller than its header"};
            m.need(at, size, "a load command");
            if (command == 0x2) {   // LC_SYMTAB
                symtab = true;
                symbolOffset = m.u32(at + 8);
                symbolCount = m.u32(at + 12);
                stringOffset = m.u32(at + 16);
                stringSize = m.u32(at + 20);
            } else if (command == 0x1 || command == 0x19) {   // LC_SEGMENT, LC_SEGMENT_64
                const bool segment64 = command == 0x19;
                const std::string segment = m.fixedName(at + 8, 16);
                const uint32_t sectionCount = m.u32(at + (segment64 ? 64 : 48));
                const uint64_t sectionSize = segment64 ? 80 : 68;
                const uint64_t first = at + (segment64 ? 72 : 56);
                if (first + (uint64_t)sectionCount * sectionSize > at + size) throw SymbolsMalformed{"sections past their segment command"};
                for (uint32_t s = 0; s < sectionCount; s++) {
                    const std::string section = m.fixedName(first + s * sectionSize, 16);
                    if (segment == "__DWARF" || hasNamePrefix(section, "__debug_")) report.debugSections.push_back(segment + "," + section);
                }
            }
            at += size;
        }
        if (!symtab) return;
        const uint64_t entry = is64 ? 16 : 12;
        if (symbolCount > kMaxSymbolEntries) throw SymbolsMalformed{"an impossible symbol count"};
        m.need(symbolOffset, symbolCount * entry, "the symbol table");
        m.need(stringOffset, stringSize, "the string table");
        size_t locals = 0, stabs = 0;
        for (uint32_t i = 0; i < symbolCount; i++) {
            const uint64_t symbol = symbolOffset + i * entry;
            const uint32_t nameOffset = m.u32(symbol);
            const uint8_t type = m.u8(symbol + 4);
            auto name = [&]() { return nameOffset < stringSize ? m.name(stringOffset + nameOffset, (uint64_t)stringOffset + stringSize) : std::string(); };
            if (type & 0xE0) {   // N_STAB: debugger entries
                // (ld64 leaves this one marker in a stripped image)
                if (name() != "radr://5614542") stabs++;
                continue;
            }
            if (!(type & 0x01)) {   // not N_EXT: a local
                locals++;
                continue;
            }
            // defined (not N_UNDF), and not a private extern
            if ((type & 0x0E) != 0 && !(type & 0x10)) report.exportedSymbols.push_back(name());
        }
        if (locals > 0) report.hasSymbolTable = true;
        if (stabs > 0) report.debugSections.push_back("stabs (" + std::to_string(stabs) + " entries)");
    }

    void readMachO(const SymbolBytes& b, BinarySymbolReport& report) {
        report.format = "Mach-O";
        report.platform = "apple";
        const SymbolBytes big{b.data, false};
        const uint32_t magic = big.u32(0);
        if (magic != 0xCAFEBABE && magic != 0xCAFEBABF) {
            readMachSlice(b, 0, b.data.size(), report);
            return;
        }
        // a universal binary: big-endian fat header, then each slice (fat_arch, or fat_arch_64)
        const bool fat64 = magic == 0xCAFEBABF;
        const uint32_t count = big.u32(4);
        if (count == 0 || count > 32) throw SymbolsMalformed{"a corrupt universal binary header"};
        bool executable = false;
        for (uint32_t i = 0; i < count; i++) {
            const uint64_t entry = 8 + (uint64_t)i * (fat64 ? 32 : 20);
            const uint64_t offset = fat64 ? big.u64(entry + 8) : big.u32(entry + 8);
            const uint64_t size = fat64 ? big.u64(entry + 16) : big.u32(entry + 12);
            readMachSlice(b, offset, size, report);
            executable = executable || report.executable;
        }
        report.executable = executable;
        // the slices export the same names: each once
        std::sort(report.exportedSymbols.begin(), report.exportedSymbols.end());
        report.exportedSymbols.erase(std::unique(report.exportedSymbols.begin(), report.exportedSymbols.end()), report.exportedSymbols.end());
        std::sort(report.debugSections.begin(), report.debugSections.end());
        report.debugSections.erase(std::unique(report.debugSections.begin(), report.debugSections.end()), report.debugSections.end());
    }

    enum class BinaryKind { None, Elf, Pe, MachO };

    BinaryKind binaryKind(std::span<const uint8_t> data) {
        if (data.size() >= 4 && std::memcmp(data.data(), "\x7f" "ELF", 4) == 0) return BinaryKind::Elf;
        // MZ, and the PE signature where e_lfanew points (within what the caller read)
        if (data.size() >= 0x40 && data[0] == 'M' && data[1] == 'Z') {
            const uint32_t pe = data[0x3C] | (data[0x3D] << 8) | (data[0x3E] << 16) | (uint32_t(data[0x3F]) << 24);
            return pe <= data.size() - 4 && std::memcmp(data.data() + pe, "PE\0\0", 4) == 0 ? BinaryKind::Pe : BinaryKind::None;
        }
        if (data.size() < 4) return BinaryKind::None;
        const uint32_t word = data[0] | (data[1] << 8) | (data[2] << 16) | (uint32_t(data[3]) << 24);
        // (0xCAFEBABE is also a Java class file: one with a plausible slice count only)
        if (word == 0xBEBAFECAu || word == 0xBFBAFECAu) return data.size() >= 8 && data[4] == 0 && data[5] == 0 && data[6] == 0 && data[7] <= 32
                                                                 ? BinaryKind::MachO : BinaryKind::None;
        if (word == 0xFEEDFACEu || word == 0xFEEDFACFu || word == 0xCEFAEDFEu || word == 0xCFFAEDFEu) return BinaryKind::MachO;
        return BinaryKind::None;
    }

    std::string joinedNames(const std::vector<std::string>& items, size_t shown) {
        std::string text;
        for (size_t i = 0; i < items.size() && i < shown; i++) text += (i ? ", " : "") + items[i];
        if (items.size() > shown) text += " and " + std::to_string(items.size() - shown) + " more";
        return text;
    }

}

bool parseReleaseExports(std::string_view text, std::vector<ReleaseExport>& out, std::string& error) {
    out.clear();
    std::istringstream lines{std::string(text)};
    std::string line;
    for (int number = 1; std::getline(lines, line); number++) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        ReleaseExport entry;
        std::string extra;
        if (!(words >> entry.platform)) continue;
        if (!(words >> entry.binary >> entry.symbol) || (words >> extra)) {
            error = "line " + std::to_string(number) + ": needs <platform> <binary> <symbol>";
            return false;
        }
        if (entry.platform != "linux" && entry.platform != "android" && entry.platform != "windows" && entry.platform != "apple") {
            error = "line " + std::to_string(number) + ": the platform is linux, android, windows or apple (got " + entry.platform + ")";
            return false;
        }
        out.push_back(entry);
    }
    return true;
}

const std::vector<ReleaseExport>& releaseExports() {
    static const std::vector<ReleaseExport> list = [] {
        std::vector<ReleaseExport> parsed;
        std::string error;
        // the build embeds a list the self-test of tools/ci/check_stripped.py has read: a bad one is a build bug
        if (!parseReleaseExports(reinterpret_cast<const char*>(release_exports_text), parsed, error)) parsed.clear();
        return parsed;
    }();
    return list;
}

BinarySymbolReport checkReleaseBinary(std::span<const uint8_t> bytes, const std::string& fileName, const std::vector<ReleaseExport>& exports) {
    BinarySymbolReport report;
    const SymbolBytes reader{bytes, true};
    try {
        switch (binaryKind(bytes)) {
            case BinaryKind::Elf: readElf(reader, report); break;
            case BinaryKind::Pe: readPe(reader, report); break;
            case BinaryKind::MachO: readMachO(reader, report); break;
            case BinaryKind::None:
                report.problems.push_back("not an ELF, PE or Mach-O binary");
                return report;
        }
    } catch (const SymbolsMalformed& malformed) {
        report.problems.push_back("cannot read its " + (report.format.empty() ? std::string("headers") : report.format + " headers") + ": " +
                                  malformed.why);
        return report;
    }

    if (report.hasSymbolTable)
        report.problems.push_back(report.format == "ELF" ? "has a symbol table (.symtab)"
                                  : report.format == "PE" ? "has a COFF symbol table"
                                                          : "has local symbols in its symbol table");
    if (!report.debugSections.empty()) report.problems.push_back("has debug information (" + joinedNames(report.debugSections, 6) + ")");

    // the platform's list: an executable's lines, or the lines naming this library; a library the
    // list does not name is not the engine's (an SDK's), whose exports are its own
    const std::string name = fs::path(fileName).filename().string();
    bool governed = report.executable;
    for (const ReleaseExport& entry : exports)
        if (entry.platform == report.platform && entry.binary == name) governed = true;
    if (governed) {
        for (const std::string& symbol : report.exportedSymbols) {
            const bool allowed = std::any_of(exports.begin(), exports.end(), [&](const ReleaseExport& entry) {
                return entry.platform == report.platform && (entry.binary == name || (report.executable && entry.binary == "executable")) &&
                       symbolMatches(entry.symbol, symbol);
            });
            if (!allowed) report.unexpectedExports.push_back(symbol);
        }
    }
    if (!report.unexpectedExports.empty())
        report.problems.push_back("exports " + std::to_string(report.unexpectedExports.size()) + " symbol" +
                                  (report.unexpectedExports.size() == 1 ? "" : "s") + " its loader does not need (" +
                                  joinedNames(report.unexpectedExports, 5) + ")");
    return report;
}

BinarySymbolReport checkReleaseBinary(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        BinarySymbolReport report;
        report.problems.push_back("cannot be read");
        return report;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return checkReleaseBinary(bytes, path.filename().string(), releaseExports());
}

std::vector<fs::path> releaseBinariesUnder(const fs::path& root) {
    std::vector<fs::path> found;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path& path = it->path();
        const std::string extension = path.extension().string();
        if (it->is_directory(ec) && extension == ".dSYM") {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink(ec) || !it->is_regular_file(ec) || extension == ".debug" || extension == ".pdb" || extension == ".dbg") continue;
        std::ifstream in(path, std::ios::binary);
        // (enough for a PE header's e_lfanew to land in)
        uint8_t magic[4096] = {};
        in.read(reinterpret_cast<char*>(magic), sizeof(magic));
        if (binaryKind(std::span<const uint8_t>(magic, static_cast<size_t>(in.gcount()))) != BinaryKind::None) found.push_back(path);
    }
    std::sort(found.begin(), found.end());
    return found;
}

}  // namespace jasperengine::editor
