#include "EditorVersion.h"

#ifndef JASPERENGINE_EDITOR_VERSION_LITERAL
#define JASPERENGINE_EDITOR_VERSION_LITERAL "unknown"
#endif

namespace jasperengine::editor {

const char* editorVersion() {
    return JASPERENGINE_EDITOR_VERSION_LITERAL;
}

} // namespace jasperengine::editor
