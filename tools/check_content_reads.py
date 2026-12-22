#!/usr/bin/env python3
# Fails when engine/core reads the game's content around its read interface (content bundles R26):
# asset://, lua://, shader:// and content:// files are looked for in what ResourcePack mounted
# before the loose files, so a reader that asks the file system itself (std::filesystem, an
# ifstream, platformFopen on a content path) misses every packed or mounted file. Read through
# Data / File (engine/core/io), ask ContentFiles (exists, size, list, readIndex) or ResourcePack.
#
#   python3 tools/check_content_reads.py [--root DIR] [--allowlist FILE]
#   python3 tools/check_content_reads.py --self-test    a planted content read must fail
#
# Flagged: a file system read (std::filesystem / fs:: exists, is_regular_file, is_directory,
# file_size, last_write_time, status, directory_iterator, recursive_directory_iterator; an
# ifstream; fopen or platformFopen for reading) on a line that names a content root
# (getAssetPath(), getLuaPath(), getShaderPath(), getContentPath(), FileData::getSystemPath(, an
# "asset://", "lua://", "shader://" or "content://" literal) or below one in the WINDOW lines
# before it. The read interface itself (INTERFACE) is not scanned.
#
# tools/content_reads_allowlist.txt lists the reads that stay as they are, one per line:
#   <path> :: <code fragment found on the line> :: <reason>   (separated by " :: ")
# Exit 0 when every flagged line is allow-listed, 1 otherwise (and for allow-list entries that
# match nothing, so the list cannot rot).

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCANNED = [os.path.join("engine", "core")]
SKIPPED_DIRS = {"tests", "libs", "external"}
EXTENSIONS = (".cpp", ".h", ".hpp", ".cc", ".mm")
# the read interface: the pack, then the loose file
INTERFACE = {
    "engine/core/io/ContentFiles.cpp",
    "engine/core/io/Data.cpp",
    "engine/core/io/File.cpp",
    "engine/core/io/FileData.cpp",
    "engine/core/io/JPak.cpp",
    "engine/core/io/ResourcePack.cpp",
    "engine/core/System.cpp",
}
# how far above a read its path may have been made (a local holding the root, then the call)
WINDOW = 12

READS = [
    ("std::filesystem query", re.compile(
        r"\b(?:std::filesystem|filesystem|fs)::(?:exists|is_regular_file|is_directory|file_size|last_write_time|status|"
        r"directory_iterator|recursive_directory_iterator)\b")),
    ("ifstream", re.compile(r"\b(?:std::)?w?ifstream\b")),
    ("fopen read", re.compile(r"\b_?w?fopen(?:_s)?\s*\([^;]*?\"r[^\"]*\"")),
    ("platformFopen read", re.compile(r"\bplatformFopen\s*\([^;]*?\"r[^\"]*\"")),
]
CONTENT_ROOT = re.compile(r"\bget(?:Asset|Lua|Shader|Content)Path\s*\(\s*\)|\bgetSystemPath\s*\(|\"(?:asset|lua|shader|content)://")


def strip_comment(line):
    # good enough for this code base: no "//" inside the flagged string literals but the schemes'
    code = line
    for scheme in ("asset://", "lua://", "shader://", "content://", "data://"):
        code = code.replace(scheme, scheme[:-3] + ":\x00\x00")
    at = code.find("//")
    code = code if at < 0 else code[:at]
    return code.replace(":\x00\x00", "://")


def load_allowlist(path):
    entries = []
    if not os.path.exists(path):
        return entries
    with open(path, encoding="utf-8") as handle:
        for number, raw in enumerate(handle, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = [part.strip() for part in line.split(" :: ")]
            if len(parts) != 3 or not all(parts):
                print("%s:%d: expected '<path> :: <fragment> :: <reason>'" % (path, number), file=sys.stderr)
                sys.exit(2)
            entries.append({"path": parts[0], "fragment": parts[1], "reason": parts[2], "line": number, "used": False})
    return entries


def scan_file(relative, lines):
    hits = []
    codes = [strip_comment(line) for line in lines]
    for index, code in enumerate(codes):
        label = next((name for name, pattern in READS if pattern.search(code)), None)
        if not label:
            continue
        if any(CONTENT_ROOT.search(codes[k]) for k in range(max(0, index - WINDOW), index + 1)):
            hits.append((relative, index + 1, label, lines[index].rstrip("\n")))
    return hits


def scan(root):
    hits = []
    for base in SCANNED:
        top = os.path.join(root, base)
        for directory, dirs, files in os.walk(top):
            dirs[:] = sorted(d for d in dirs if d not in SKIPPED_DIRS)
            for name in sorted(files):
                if not name.endswith(EXTENSIONS):
                    continue
                path = os.path.join(directory, name)
                relative = os.path.relpath(path, root).replace(os.sep, "/")
                if relative in INTERFACE:
                    continue
                with open(path, encoding="utf-8", errors="replace") as handle:
                    hits.extend(scan_file(relative, handle.readlines()))
    return hits


def self_test():
    """The red control: a planted content read fails, the same tree without it passes"""
    import shutil
    import subprocess
    import tempfile
    root = tempfile.mkdtemp(prefix="check-content-reads-")
    try:
        os.makedirs(os.path.join(root, "engine", "core", "io"))
        os.makedirs(os.path.join(root, "tools"))
        open(os.path.join(root, "tools", "content_reads_allowlist.txt"), "w").close()
        # the interface may, and a read of the user's data:// files may
        with open(os.path.join(root, "engine", "core", "io", "ContentFiles.cpp"), "w") as handle:
            handle.write('bool f(const std::string& p) { return std::filesystem::is_regular_file(FileData::getSystemPath(p)); }\n')
        with open(os.path.join(root, "engine", "core", "Saves.cpp"), "w") as handle:
            handle.write('bool g() { std::ifstream in(userFolder + "/save.json"); return (bool)in; }\n')
        planted = os.path.join(root, "engine", "core", "Planted.cpp")
        with open(planted, "w") as handle:
            handle.write('std::string assets = System::instance().getAssetPath();\n\n'
                         'bool h(const std::string& p) { std::error_code ec; return std::filesystem::exists(assets + p, ec); }\n')
        command = [sys.executable, os.path.abspath(__file__), "--root", root]
        failing = subprocess.run(command, capture_output=True, text=True)
        os.remove(planted)
        passing = subprocess.run(command, capture_output=True, text=True)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    if failing.returncode != 1 or "Planted.cpp:3" not in failing.stderr or "Saves.cpp" in failing.stderr \
            or "ContentFiles.cpp" in failing.stderr or passing.returncode != 0:
        print("check_content_reads self-test failed: planted %d, clean %d\n%s" % (failing.returncode, passing.returncode, failing.stderr),
              file=sys.stderr)
        return 1
    print("check_content_reads self-test: a planted content read fails (1), the clean tree passes (0)")
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=ROOT)
    parser.add_argument("--allowlist", default=None)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    allowlist = load_allowlist(args.allowlist or os.path.join(args.root, "tools", "content_reads_allowlist.txt"))

    problems = []
    for relative, number, label, line in scan(args.root):
        entry = next((e for e in allowlist if e["path"] == relative and e["fragment"] in line), None)
        if entry:
            entry["used"] = True
            continue
        problems.append("%s:%d: content read around the read interface (%s): %s" % (relative, number, label, line.strip()))
    for entry in allowlist:
        if not entry["used"]:
            problems.append("tools/content_reads_allowlist.txt:%d: matches nothing: %s :: %s" % (entry["line"], entry["path"], entry["fragment"]))

    if problems:
        for problem in problems:
            print(problem, file=sys.stderr)
        print("Read content through Data / File, ask ContentFiles (engine/core/io/ContentFiles.h: exists, size, list, "
              "readIndex) or ResourcePack, or allow-list the line with a reason in tools/content_reads_allowlist.txt.",
              file=sys.stderr)
        return 1
    print("check_content_reads: no content reads around the read interface outside the allow-list")
    return 0


if __name__ == "__main__":
    sys.exit(main())
