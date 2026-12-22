// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// `jasperengine-editor toolchains` (docs/specs/S102-prebuilt-engine-library.md R12, R21; S103 R15): the pinned toolchains
// the editor installs and the vendor ones it checks (editor/toolchains/Toolchains.h), headless.
//
//   toolchains list [--target-sdk N] [--json]                       every tool's state, with why and what fixes it
//   toolchains install <tool|group>... [--target-sdk N] [--reinstall] [--json]
//   toolchains remove <tool>
//
// install shows each Android SDK licence and reads the answer from stdin (y to accept; anything else, or no input,
// declines and installs nothing of the SDK). Exit 0 on success, 1 when a tool failed or is not usable, 2 on a usage error.

namespace jasperengine::editor {

    class ToolchainsCommand {
    public:
        // argv[0] is the subcommand itself
        static int run(int argc, char** argv, const char* executableName);
    };

}
