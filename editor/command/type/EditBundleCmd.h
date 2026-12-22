// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor{

    // One edit of the project's bundle definitions (docs/specs/content-bundles.md R38, R45): the
    // .bundle files it writes, creates or removes, each with its contents before and after, in the
    // project history. Executing or undoing it puts every file as the step left it, atomically per
    // file. Edits with the same merge key merge (typing in a Data row), undoing to the contents
    // before the first. bundle/BundleEdits.h makes them.
    class EditBundleCmd: public Command{
    public:
        struct FileChange {
            std::filesystem::path path;                // absolute
            std::optional<std::string> before;         // absent: the file did not exist
            std::optional<std::string> after;          // absent: the step removes it
        };

        EditBundleCmd(std::string stepName, std::vector<FileChange> changes);

        bool execute() override;
        void undo() override;
        bool mergeWith(Command* previousCommand) override;
        bool affectsStructure() const override { return false; }
        bool isNoOp() const override;
        size_t memoryBytes() const override;
        std::vector<Touched> touchedPaths(bool undo) const override;
        std::string failure() const override { return lastFailure; }

        void setMergeKey(const std::string& key) { mergeKey = key; }
        // where a failed execute writes why (the history frees a command that failed)
        void reportFailureTo(std::shared_ptr<std::string> sink) { failureSink = std::move(sink); }
        const std::vector<FileChange>& fileChanges() const { return changes; }

        std::string describe() const override { return stepName; }
        const char* typeName() const override { return "EditBundleCmd"; }

    private:
        std::string stepName;
        std::vector<FileChange> changes;
        std::string mergeKey;
        std::string lastFailure;
        std::shared_ptr<std::string> failureSink;

        bool apply(bool forward);
    };

}
