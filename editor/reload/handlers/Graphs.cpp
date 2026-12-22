// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The files of a graph kind (GraphRegistry): a change is checked and its problems reported (to the
// next MCP call, and its errors once to the Console), and open documents (the Graph Editor's) reload.
// S23's load keeps what it does not know, so a file another program broke would otherwise say nothing
// until something reads it.

#include "ReloadHandlers.h"

#include "Project.h"
#include "dialogue/DialogueProgram.h"
#include "graph/Graph.h"
#include "graph/GraphDocument.h"
#include "util/ProjectChecks.h"

#include "log/Logger.h"

#include <map>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    // #607: the files whose errors the Console has, by the content it was told about: a file is
    // reported once (the project-open scan, then the watcher only for a new content); a graph's
    // content leaves out its GUID (graphFileFindings)
    std::map<std::string, uint64_t>& graphErrorsLogged() {
        static std::map<std::string, uint64_t> logged;
        return logged;
    }

    uint64_t graphTextHash(const std::string& text) {
        uint64_t hash = 1469598103934665603ull;
        for (char c : text) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        return hash;
    }

    // a graph file that is gone leaves the table: written again with the same broken content, it is told again
    void forgetGoneGraph(const fs::path& projectRoot, const fs::path& path) {
        std::error_code ec;
        if (fs::exists(path, ec) || ec) return;
        graphErrorsLogged().erase(ProjectChecks::projectRelative(projectRoot, path));
    }

}

reload::GraphFileFindings reload::graphFileFindings(const fs::path& projectRoot, const fs::path& path) {
    GraphFileFindings found;
    std::error_code ec;
    std::string text;
    if (!fs::is_regular_file(path, ec) || !ProjectChecks::readFile(path, text)) return found;
    found.relative = ProjectChecks::projectRelative(projectRoot, path);
    found.contentHash = graphTextHash(text);
    graph::LoadReport report;
    const graph::Graph loaded = graph::load(text, report);
    const std::string problem = graph::fileProblem(found.relative, loaded, report);
    if (!problem.empty()) {
        found.problems.push_back({{"path", found.relative}, {"severity", "error"}, {"message", "Not a graph file: " + problem}});
        found.consoleLine = found.relative + " is not a graph file: " + problem + ". Fix the file (its editor cannot open it).";
        return found;
    }
    // the content the Console was told about is the user's graph: the in-file identity the asset database
    // writes into a new file (rewritten canonically) is no new content, or one save reads as two
    graph::Graph content = loaded;
    content.passthrough.erase("guid");
    content.passthrough.erase("formerGuids");
    found.contentHash = graphTextHash(graph::save(content));
    for (const std::string& warning : graph::fileWarnings(report)) {
        found.problems.push_back({{"path", found.relative}, {"severity", "warning"}, {"message", warning}});
    }
    // the whole file, as a bake reads it: what its kind's consumer refuses too
    int errors = 0;
    std::string first;
    for (const graph::Issue& issue : graph::validateFile(loaded)) {
        if (issue.severity == graph::Severity::Info) continue;
        Json item = {{"path", found.relative}, {"severity", graph::severityName(issue.severity)}, {"code", issue.code}, {"message", issue.message}};
        if (!issue.nodeId.empty()) item["node"] = issue.nodeId;
        if (!issue.portId.empty()) item["port"] = issue.portId;
        if (!issue.edgeId.empty()) item["edge"] = issue.edgeId;
        if (!issue.suggestion.empty()) item["suggestion"] = issue.suggestion;
        found.problems.push_back(std::move(item));
        if (issue.severity != graph::Severity::Error) continue;
        if (errors++ == 0) {
            first = issue.code + (issue.nodeId.empty() ? "" : " node '" + issue.nodeId + "'") + (issue.edgeId.empty() ? "" : " edge '" + issue.edgeId + "'") +
                    ": " + issue.message + (issue.suggestion.empty() ? "" : " (fix: " + issue.suggestion + ")");
        }
    }
    if (errors > 0) {
        found.consoleLine = found.relative + " has " + std::to_string(errors) + " error(s), first: " + first +
                            ". It still opens, to be repaired; check fails on it until then (validate_graph lists every one).";
    }
    return found;
}

bool reload::logGraphFindings(const GraphFileFindings& found) {
    if (found.relative.empty()) return false;
    std::map<std::string, uint64_t>& logged = graphErrorsLogged();
    if (found.consoleLine.empty()) {
        logged.erase(found.relative);
        return false;
    }
    auto it = logged.find(found.relative);
    if (it != logged.end() && it->second == found.contentHash) return false;
    logged[found.relative] = found.contentHash;
    JE_LOG_ERROR(logCategoryAsset(), "[Graph] %s", found.consoleLine.c_str());
    return true;
}

void reload::forgetLoggedGraphs() {
    graphErrorsLogged().clear();
}

void reload::addGraphFileProblems(Project& project, const fs::path& path, Json& problems) {
    const GraphFileFindings found = graphFileFindings(project.getProjectPath(), path);
    for (const Json& problem : found.problems) problems.push_back(problem);
    if (found.relative.empty()) forgetGoneGraph(project.getProjectPath(), path);
    logGraphFindings(found);
}

void reload::reloadGraphs(Context& ctx, const std::vector<fs::path>& external, const std::vector<fs::path>& documents) {
    for (const fs::path& path : external) {
        addGraphFileProblems(ctx.project, path, ctx.result.problems);
        ctx.service.recordDone("graph", path, 0.0);
    }
    // (removed and moved-away files come as documents)
    for (const fs::path& path : documents) forgetGoneGraph(ctx.project.getProjectPath(), path);
    std::vector<fs::path> reread = external;
    reread.insert(reread.end(), documents.begin(), documents.end());
    if (!reread.empty()) GraphDocument::filesChanged(reread);
    // dialogue-graphs.md R12: a running conversation moves to the edited dialogue at once
    for (const fs::path& path : reread) {
        if (path.extension() == dialogue::FILE_EXTENSION) dialogue::Programs::fileChanged(path.string());
    }
    if (ctx.options.full) GraphDocument::checkDiskChanges();
}
