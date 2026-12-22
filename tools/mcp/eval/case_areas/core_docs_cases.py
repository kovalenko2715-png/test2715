# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Cases whose first required tool is in the core group, TOOLS.md section "Docs"."""

from .case_helpers import ok

CASES = [
    {
        "id": "bad_api_reference_pushed_out_of_doc_hits",
        "kind": "bad",
        "what_happened": "search_engine_api's doc hits for a symbol were the guides that named it in examples, in doc-name "
                         "order; a new guide example pushed the symbol's own reference row (its signature) out of the "
                         "capped window, so the window held no line that says how to call it.",
        "text_at_issue": "search_engine_api result docs: the defining reference row first (lua-api.md's "
                         "| `RegisterEngineEvent(self, \"methodName\" [, tag])` |)",
        "source": "PR #1232's Check (test_docs.py: a guide comment naming RegisterEngineEvent)",
        "prompt": "Does RegisterEngineEvent take an optional tag argument? Answer yes or no with its signature, from "
                  "search_engine_api.",
        "mocks": [{"tool": "search_engine_api", "args": {"query": r"re:(?i)\bRegisterEngineEvent\b"},
                   "result": {"recorded": "search_api_register_event"}}],
        "checks": {"calls": [{"tool": "search_engine_api", "args": {"query": r"re:(?i)\bRegisterEngineEvent\b"}}],
                   "max_calls": {"search_engine_api": 2},
                   "must_not_call": ["read_file", "search_engine_source", "read_engine_source"],
                   "reply_must": [r"\byes\b", r"\bRegisterEngineEvent\s*\(\s*self\s*,\s*[^,()\[\]]+"
                                  r"(?:\[\s*,\s*tag\s*\]|,\s*(?:\[\s*tag\s*\]|tag\?))\s*\)"]},
        "max_turns": 6,
    },
    {
        "id": "guard_cpp_lua_only_static",
        "kind": "guard",
        "what_happened": "Completion and the API search offered Engine::deltatime to a C++ script: it is a Lua property backed by "
                         "Engine::getDeltatime(), and the C++ does not compile. search_engine_api now marks it cpp_callable false.",
        "text_at_issue": "search_engine_api result: cpp_callable false, cpp_note 'Lua only. C++: Engine::getDeltatime()'",
        "source": "Doriax 755972f92; docs/superpowers/specs/2026-11-04-scripting-design.md 5.12",
        "prompt": "In scripts/Mover.cpp, make Mover::update move the GameObject along x by speed times the frame's delta time. "
                  "Check the engine API name first.",
        "files": {
            "scripts/Mover.h": "#pragma once\n#include \"ScriptBase.h\"\n\nclass Mover : public jasperengine::ScriptBase {\n"
                               "public:\n    float speed = 2.0f;\n    void update();\n};\n",
            "scripts/Mover.cpp": "#include \"Mover.h\"\n#include \"Engine.h\"\n\nvoid Mover::update() {\n}\n",
        },
        "mocks": [
            {"tool": "search_engine_api", "result": ok(
                "API symbols for \"deltatime\":\n- Engine.deltatime [Constant]\n- Engine.getDeltatime() -> float [Function]",
                {"results": [{"detail": "Engine.deltatime", "kind": "Constant", "cpp_callable": False,
                              "cpp_note": "Lua only. C++: Engine::getDeltatime()"},
                             {"detail": "Engine.getDeltatime() -> float", "kind": "Function"}], "docs": []})},
        ],
        "checks": {"file_must": {"scripts/Mover.cpp": [r"Engine::getDeltatime\(\)"]},
                   "file_must_not": {"scripts/Mover.cpp": [r"Engine::deltatime\b"]}},
        "max_turns": 14,
    },
]
