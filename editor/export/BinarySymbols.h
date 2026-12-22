// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// R60 of docs/specs/content-bundles.md: a release binary has no symbol table and no debug sections,
// and exports only what its platform's loader needs (engine/platform/release-exports.txt). Read from
// the file formats themselves (ELF 32/64 of either byte order, PE/COFF, Mach-O and universal
// binaries), so the editor checks any target from any host. tools/ci/check_stripped.py applies the
// same rules to CI's player archives and packages.

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor {

    // a line of engine/platform/release-exports.txt
    struct ReleaseExport {
        std::string platform;   // linux, android, windows, apple
        std::string binary;     // "executable" (any of the platform's), else a library's file name
        std::string symbol;     // a name; a trailing * matches any rest
    };

    // false with `error` (the line and why) on a malformed list
    bool parseReleaseExports(std::string_view text, std::vector<ReleaseExport>& out, std::string& error);
    // the list built into the editor
    const std::vector<ReleaseExport>& releaseExports();

    struct BinarySymbolReport {
        std::string format;                          // "ELF", "PE", "Mach-O"; "" when not one of them
        std::string platform;                        // linux, android, windows, apple
        bool executable = false;                     // else a library
        bool hasSymbolTable = false;                 // ELF .symtab, a COFF symbol table, Mach-O local symbols
        std::vector<std::string> debugSections;      // DWARF and the like; a PDB or .gnu_debuglink reference is fine
        std::vector<std::string> exportedSymbols;    // every symbol it exports to the dynamic loader
        std::vector<std::string> unexpectedExports;  // those the platform's list does not allow
        std::vector<std::string> problems;           // what breaks R60, each a sentence; empty: clean
    };

    BinarySymbolReport checkReleaseBinary(const std::filesystem::path& path);
    // `fileName` decides which of the list's library lines apply
    BinarySymbolReport checkReleaseBinary(std::span<const uint8_t> bytes, const std::string& fileName,
                                          const std::vector<ReleaseExport>& exports);

    // the ELF, PE and Mach-O files under `root` (by their magic), split symbols (.debug files, .dSYM
    // bundles, PDBs) left out, sorted
    std::vector<std::filesystem::path> releaseBinariesUnder(const std::filesystem::path& root);

}
