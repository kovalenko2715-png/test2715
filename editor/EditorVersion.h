#pragma once

// The editor version string (from CMake's JASPERENGINE_EDITOR_VERSION) lives in one translation
// unit (EditorVersion.cpp) so a new commit SHA recompiles that single file instead of every caller.
namespace jasperengine::editor {
const char* editorVersion();
}

#define JASPERENGINE_EDITOR_VERSION (::jasperengine::editor::editorVersion())
