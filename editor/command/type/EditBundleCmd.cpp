// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "EditBundleCmd.h"

#include "bundle/BundleDefinition.h"
#include "io/AtomicFile.h"
#include "util/FileUtils.h"

#include <utility>

using namespace jasperengine;

namespace fs = std::filesystem;

editor::EditBundleCmd::EditBundleCmd(std::string stepName, std::vector<FileChange> changes)
    : stepName(std::move(stepName)), changes(std::move(changes)) {
}

bool editor::EditBundleCmd::apply(bool forward){
    lastFailure.clear();
    // Forward runs the changes in order and undo in reverse, so a rename that only changes the
    // letter case (one file on a case-insensitive filesystem) leaves the file the step meant
    const size_t count = changes.size();
    auto at = [&](size_t k) -> const FileChange& { return changes[forward ? k : count - 1 - k]; };
    for (size_t i = 0; i < count; i++){
        const std::optional<std::string>& wanted = forward ? at(i).after : at(i).before;
        std::string why;
        if (wanted){
            const io::WriteResult written = io::writeFileAtomic(at(i).path, *wanted);
            if (!written.ok()) why = io::describeWriteError(written);
        } else {
            std::error_code ec;
            fs::remove(at(i).path, ec);
            if (ec) why = "cannot remove " + FileUtils::pathToGenericUtf8(at(i).path) + ": " + ec.message();
        }
        if (why.empty()) continue;
        lastFailure = why;
        if (failureSink) *failureSink = why;
        // the files written before the failure go back as they were
        for (size_t j = i; j-- > 0;){
            const std::optional<std::string>& previous = forward ? at(j).before : at(j).after;
            std::error_code ec;
            if (previous) io::writeFileAtomic(at(j).path, *previous);
            else fs::remove(at(j).path, ec);
        }
        bundles::touch();
        return false;
    }
    bundles::touch();
    return true;
}

bool editor::EditBundleCmd::execute(){
    return apply(true);
}

void editor::EditBundleCmd::undo(){
    if (!apply(false)) undoProblem = lastFailure;
}

bool editor::EditBundleCmd::mergeWith(Command* previousCommand){
    auto* previous = dynamic_cast<EditBundleCmd*>(previousCommand);
    if (!previous || mergeKey.empty() || previous->mergeKey != mergeKey || previous->changes.size() != changes.size()) return false;
    for (size_t i = 0; i < changes.size(); i++)
        if (previous->changes[i].path != changes[i].path) return false;
    // the merged step undoes to what the files held before the first edit
    for (size_t i = 0; i < changes.size(); i++) previous->changes[i].after = changes[i].after;
    previous->stepName = stepName;
    return true;
}

bool editor::EditBundleCmd::isNoOp() const{
    for (const FileChange& change : changes)
        if (change.before != change.after) return false;
    return true;
}

size_t editor::EditBundleCmd::memoryBytes() const{
    size_t bytes = sizeof(*this) + stepName.size();
    for (const FileChange& change : changes)
        bytes += sizeof(change) + (change.before ? change.before->size() : 0) + (change.after ? change.after->size() : 0);
    return bytes;
}

std::vector<editor::Command::Touched> editor::EditBundleCmd::touchedPaths(bool undo) const{
    std::vector<Touched> touched;
    for (const FileChange& change : changes){
        const std::optional<std::string>& wanted = undo ? change.before : change.after;
        touched.push_back({change.path, !wanted.has_value()});
    }
    return touched;
}
