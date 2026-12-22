#!/usr/bin/env python3
"""Fails when engine or editor code queues a job without a name of its own.

A job keeps the default name "job" (engine/core/jobs/JobTypes.h, SubmitOptions::name) unless its
submitter names it, and then the profiler, the watchdog and a test's leftover-job report cannot say
whose it is. This reads engine/ (not its libraries, tests or IDE projects) and editor/ (not its
tests) and fails on:

- a call of jobs::submit, JobSystem::submit or JobChannel::submit given no SubmitOptions, or a
  braced SubmitOptions with no name (positional with fewer than three values, or designated
  without .name);
- an enqueueDetached or a JobCounter::run call without its name argument;
- a SubmitOptions variable whose name is never set: no name in its initialiser and no
  `<variable>.name = ...` in the block that declares it;
- a SubmitOptions{...} or SubmitOptions(...) temporary without a name.

A submit is a job's when its receiver is jobs::, a JobSystem (system(), *Channel(), jobSystem) or
when it is handed a lambda or a lane; other functions called submit are not jobs. Names must be
static strings: profilers and the watchdog keep the pointer.

    python3 tools/check_job_names.py [--root DIR] [--self-test]

Prints `file:line: <what>` for each problem and exits 1 when there is one.
"""

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCANNED = ("engine", "editor")
# vendored libraries, tests and IDE projects; engine/core/jobs is the API itself (it forwards names)
SKIPPED_DIRS = {"libs", "tests", "external", "workspaces"}
SKIPPED_PREFIXES = ("engine/core/jobs/",)
EXTENSIONS = (".cpp", ".h", ".hpp", ".cc", ".mm", ".inl")

CALL = re.compile(r"\b(submit|enqueueDetached)\s*\(")
COUNTER_DECL = re.compile(r"\bJobCounter\s*[&*]?\s*(\w+)\s*[;{=(,)]")
OPTIONS_DECL = re.compile(r"\bSubmitOptions\s+(\w+)\s*(;|\{|=|\()")
OPTIONS_TEMP = re.compile(r"\bSubmitOptions\s*(\{|\()")
NAME_SET = r"\b%s\s*\.\s*name\s*="
# the tokens after which `name(` is a call rather than a declaration's name
CALL_KEYWORDS = {"return", "else", "do", "co_return", "co_await", "throw", "case"}
# receivers whose submit is the job system's
JOB_RECEIVER = re.compile(r"\bjobs\s*::|\bsystem\s*\(\s*\)|Channel\b|\bjobSystem\b|\bJobSystem\b")


def strip(source: str) -> str:
    """Comments become spaces and string literals "" (newlines kept, so offsets keep their line)."""
    out = []
    i, n = 0, len(source)
    while i < n:
        c = source[i]
        if source.startswith("//", i):
            end = source.find("\n", i)
            end = n if end < 0 else end
            out.append(" " * (end - i))
            i = end
        elif source.startswith("/*", i):
            end = source.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append(re.sub(r"[^\n]", " ", source[i:end]))
            i = end
        elif c == "R" and source.startswith('R"', i) and (i == 0 or not (source[i - 1].isalnum() or source[i - 1] == "_")):
            open_paren = source.find("(", i + 2)
            delimiter = source[i + 2:open_paren]
            end = source.find(")" + delimiter + '"', open_paren)
            end = n if end < 0 or open_paren < 0 else end + len(delimiter) + 2
            body = source[i:end]
            out.append('"' + "\n" * body.count("\n") + '"')
            i = end
        elif c == '"' or (c == "'" and not (i > 0 and source[i - 1].isalnum())):
            j = i + 1
            while j < n and source[j] != c and source[j] != "\n":
                j += 2 if source[j] == "\\" else 1
            body = source[i:j + 1]
            out.append(c + "\n" * body.count("\n") + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def closing(text: str, start: int) -> int:
    """The index just past the bracket matching the one at `start`."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] in "([{":
            depth += 1
        elif text[i] in ")]}":
            depth -= 1
            if depth == 0:
                return i + 1
    return len(text)


def split_args(inner: str) -> list:
    args, depth, begin = [], 0, 0
    for i, c in enumerate(inner):
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            args.append(inner[begin:i].strip())
            begin = i + 1
    last = inner[begin:].strip()
    if last or args:
        args.append(last)
    return args


def receiver(text: str, at: int) -> tuple:
    """The receiver chain before the name at `at` and whether the name is called there (not declared)."""
    i = at
    chain_start = at
    while True:
        j = i
        while j > 0 and text[j - 1] in " \t\n":
            j -= 1
        if text.endswith("::", 0, j) or text.endswith(".", 0, j) or text.endswith("->", 0, j):
            member = not text.endswith("::", 0, j)
            j -= 1 if text.endswith(".", 0, j) else 2
            while j > 0 and text[j - 1] in " \t\n":
                j -= 1
            if text[j - 1:j] == ")" or text[j - 1:j] == "]":
                depth = 0
                k = j - 1
                while k >= 0:
                    if text[k] in ")]":
                        depth += 1
                    elif text[k] in "([":
                        depth -= 1
                        if depth == 0:
                            break
                    k -= 1
                j = max(k, 0)
            word = re.search(r"[\w~]*$", text[:j])
            i = word.start()
            chain_start = i
            if member:
                # a member call: what comes before the object does not make it a declaration
                return text[chain_start:at], True
            continue
        break
    before = text[:i].rstrip()
    if not before:
        return text[chain_start:at], True
    last = before[-1]
    if last.isalnum() or last == "_":
        word = re.search(r"\w+$", before).group(0)
        return text[chain_start:at], word in CALL_KEYWORDS
    if last in "*>" and not before.endswith(("->", ">>")):
        return text[chain_start:at], False
    if last == "&" and not before.endswith("&&"):
        return text[chain_start:at], False
    return text[chain_start:at], True


def named_braces(body: str) -> bool:
    """Whether a braced SubmitOptions initialiser (without its braces) sets the name."""
    inner = body.strip()
    if ".name" in inner:
        return True
    if inner.startswith("."):
        return False
    return len(split_args(inner)) >= 3


def line_of(text: str, at: int) -> int:
    return text.count("\n", 0, at) + 1


def check_file(relative: str, text: str, counters: set) -> list:
    problems = []
    for match in CALL.finditer(text):
        kind = match.group(1)
        chain, is_call = receiver(text, match.start())
        if not is_call:
            continue
        open_paren = match.end() - 1
        args = split_args(text[open_paren + 1:closing(text, open_paren) - 1])
        line = line_of(text, match.start())
        if kind == "enqueueDetached":
            if len(args) < 3:
                problems.append((relative, line, "enqueueDetached without a name (its third argument)"))
            continue
        if not args:
            continue
        job = bool(JOB_RECEIVER.search(chain)) or args[0].startswith("[") \
            or (len(args) > 1 and re.search(r"\bLane\s*::|SubmitOptions", args[1]) is not None)
        if not job:
            continue
        if len(args) == 1:
            problems.append((relative, line, "submit without SubmitOptions naming the job"))
            continue
        options = args[1]
        if options.startswith("{"):
            if not named_braces(options[1:closing(options, 0) - 1]):
                problems.append((relative, line, "submit with a braced SubmitOptions that sets no name"))
    for name in counters:
        for match in re.finditer(r"\b%s\s*(?:\.|->)\s*run\s*\(" % re.escape(name), text):
            open_paren = match.end() - 1
            args = split_args(text[open_paren + 1:closing(text, open_paren) - 1])
            if len(args) < 3:
                problems.append((relative, line_of(text, match.start()), "JobCounter::run without a name (its third argument)"))
    # (a parameter, a reference or a pointer does not match: the caller's value is the one checked)
    for match in OPTIONS_DECL.finditer(text):
        variable, after = match.group(1), match.group(2)
        line = line_of(text, match.start())
        if after == "{":
            brace = match.end() - 1
            if named_braces(text[brace + 1:closing(text, brace) - 1]):
                continue
        elif after in ("=", "("):
            # a copy or a value something returns: its source is what is checked
            continue
        # the rest of the declaring block
        depth, end = 0, len(text)
        for i in range(match.end(), len(text)):
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
                if depth < 0:
                    end = i
                    break
        if not re.search(NAME_SET % re.escape(variable), text[match.end():end]):
            problems.append((relative, line, "SubmitOptions %s never gets a name (set %s.name)" % (variable, variable)))
    for match in OPTIONS_TEMP.finditer(text):
        bracket = match.end() - 1
        body = text[bracket + 1:closing(text, bracket) - 1]
        if match.group(1) == "(" or not named_braces(body):
            problems.append((relative, line_of(text, match.start()), "SubmitOptions temporary without a name"))
    return problems


def sources(root: str):
    for top in SCANNED:
        for directory, dirs, files in os.walk(os.path.join(root, top)):
            dirs[:] = sorted(d for d in dirs if d not in SKIPPED_DIRS)
            for name in sorted(files):
                if not name.endswith(EXTENSIONS):
                    continue
                path = os.path.join(directory, name)
                relative = os.path.relpath(path, root).replace(os.sep, "/")
                if relative.startswith(SKIPPED_PREFIXES):
                    continue
                yield relative, path


def scan(root: str) -> list:
    texts = {}
    for relative, path in sources(root):
        with open(path, encoding="utf-8", errors="replace") as handle:
            texts[relative] = strip(handle.read())
    # a JobCounter's run is looked for in the file that declares it and the sources of the same stem
    counters_by_stem = {}
    for relative, text in texts.items():
        stem = os.path.splitext(relative)[0]
        for match in COUNTER_DECL.finditer(text):
            counters_by_stem.setdefault(stem, set()).add(match.group(1))
    problems = []
    for relative, text in texts.items():
        problems += check_file(relative, text, counters_by_stem.get(os.path.splitext(relative)[0], set()))
    return problems


PLANTED = {
    "engine/core/Planted.cpp": (
        '#include "jobs/JobSystem.h"\n'
        'void a() { jobs::submit([]{ work(); }); }\n'                                                       # 2
        'void b() { jobs::submit([]{ work(); }, {jobs::Lane::Background}); }\n'                             # 3
        'void c() { jobs::enqueueDetached([]{ work(); }, jobs::Lane::Background); }\n'                      # 4
        'void d() {\n'
        '    jobs::SubmitOptions options;\n'                                                                 # 6
        '    options.lane = jobs::Lane::Background;\n'
        '    jobs::system().processChannel().submit([]{ work(); }, options);\n'
        '}\n'
        'void e() { jobs::submit([]{ work(); }, jobs::SubmitOptions{.lane = jobs::Lane::High}); }\n'         # 10
        'void f() { jobs::system().ioWriteChannel().submit(write); }\n'),                                     # 11
    "editor/Planted.h": (
        'struct Adapter { jobs::JobCounter pending; };\n'),
    "editor/Planted.cpp": (
        'void Adapter::queue() { pending.run([]{ work(); }, jobs::Lane::High); }\n'),                        # 1
}
PLANTED_LINES = ["engine/core/Planted.cpp:%d:" % n for n in (2, 3, 4, 6, 10, 11)] + ["editor/Planted.cpp:1:"]
CLEAN = {
    "engine/core/Clean.cpp": (
        '// jobs::submit([]{ work(); }); in a comment is not a job\n'
        'const char* text = "jobs::submit([]{})";\n'
        'void a() { jobs::submit([]{ work(); }, {jobs::Lane::Background, jobs::GateClass::Default, "clean-a"}); }\n'
        'void b() { jobs::enqueueDetached([]{ work(); }, jobs::Lane::Background, "clean-b"); }\n'
        'void c() {\n'
        '    jobs::SubmitOptions options;\n'
        '    options.lane = jobs::Lane::Background;\n'
        '    options.name = "clean-c";\n'
        '    jobs::system().processChannel().submit([]{ work(); }, options);\n'
        '}\n'
        'void d() { jobs::submit([]{ work(); }, jobs::SubmitOptions{.lane = jobs::Lane::High, .name = "clean-d"}); }\n'
        'void e(const jobs::SubmitOptions& given) { jobs::submit([]{ work(); }, given); }\n'
        'void forms::submit(Rml::Element* submitter) {}\n'
        'void g() { forms::submit(this); keys.submit(line); }\n'),
    "editor/Clean.h": 'struct Adapter { jobs::JobCounter pending; };\n',
    "editor/Clean.cpp": 'void Adapter::queue() { pending.run([]{ work(); }, jobs::Lane::High, "clean-counter"); }\n',
}


def self_test() -> int:
    """The red control: each planted unnamed job fails, the named tree passes"""
    import shutil
    import tempfile
    root = tempfile.mkdtemp(prefix="check-job-names-")
    try:
        for files in (PLANTED, CLEAN):
            for relative, content in files.items():
                path = os.path.join(root, relative)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as handle:
                    handle.write(content)
        found = ["%s:%d:" % (relative, line) for relative, line, _ in scan(root)]
        for relative in PLANTED:
            os.remove(os.path.join(root, relative))
        clean = scan(root)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    missed = [where for where in PLANTED_LINES if where not in found]
    extra = [where for where in found if where not in PLANTED_LINES]
    if missed or extra or clean:
        print("check_job_names self-test failed: missed %s, unexpected %s, clean tree %s" % (missed, extra, clean), file=sys.stderr)
        return 1
    print("check_job_names self-test: %d planted unnamed jobs fail, the named tree passes" % len(PLANTED_LINES))
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=ROOT)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    problems = scan(args.root)
    if problems:
        for relative, line, what in problems:
            print("%s:%d: %s" % (relative, line, what), file=sys.stderr)
        print("Name each job with a short static string (SubmitOptions::name, the name argument of enqueueDetached "
              "and JobCounter::run): a job left in flight then names its owner.", file=sys.stderr)
        return 1
    print("check_job_names: every engine and editor job is named")
    return 0


if __name__ == "__main__":
    sys.exit(main())
