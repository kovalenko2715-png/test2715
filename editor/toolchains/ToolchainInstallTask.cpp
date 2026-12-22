// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ToolchainInstallTask.h"

#include "Out.h"
#include "window/EditorModal.h"

#include "imgui.h"

namespace jasperengine::editor::toolchains {

namespace {
    constexpr const char* LICENCE_TITLE = "Android SDK Licence";
}

ToolchainInstallTask& ToolchainInstallTask::get() {
    static ToolchainInstallTask task;
    return task;
}

ToolchainInstallTask::~ToolchainInstallTask() {
    cancel();
    if (worker.joinable()) worker.join();
}

bool ToolchainInstallTask::start(const std::vector<std::string>& toolsOrGroups, const ProbeContext& context) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (busy) return false;
        busy = true;
        tools = toolsOrGroups;
        progress = {};
        lastLine.clear();
        result.reset();
        licence.reset();
        licenceAnswer.reset();
    }
    if (worker.joinable()) worker.join();
    cancelRequested.store(false);
    worker = std::thread([this, toolsOrGroups, context]() {
        InstallOptions options;
        options.context = context;
        options.cancel = &cancelRequested;
        options.licences = [this](const LicenceText& text) { return askLicence(text); };
        options.progress = [this](const InstallProgress& now) {
            std::lock_guard<std::mutex> lock(mutex);
            progress = now;
        };
        options.output = [this](const std::string& line) {
            Out::info("Toolchains: %s", line.c_str());
            std::lock_guard<std::mutex> lock(mutex);
            lastLine = line;
        };
        InstallResult outcome = install(toolsOrGroups, options);
        if (outcome.ok) Out::info("Toolchains: installed");
        else if (outcome.cancelled) Out::warning("Toolchains: the install was cancelled; nothing half-installed was kept");
        else Out::error("Toolchains: %s", outcome.error.c_str());
        std::lock_guard<std::mutex> lock(mutex);
        result = std::move(outcome);
        licence.reset();
        busy = false;
    });
    return true;
}

bool ToolchainInstallTask::running() const {
    std::lock_guard<std::mutex> lock(mutex);
    return busy;
}

void ToolchainInstallTask::cancel() {
    cancelRequested.store(true);
    answered.notify_all();
}

ToolchainInstallTask::Snapshot ToolchainInstallTask::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    Snapshot out;
    out.running = busy;
    out.tools = tools;
    out.progress = progress;
    out.lastLine = lastLine;
    out.result = result;
    return out;
}

std::optional<LicenceText> ToolchainInstallTask::pendingLicence() const {
    std::lock_guard<std::mutex> lock(mutex);
    return licence;
}

void ToolchainInstallTask::answerLicence(bool accepted) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!licence) return;
        licenceAnswer = accepted;
    }
    answered.notify_all();
}

bool ToolchainInstallTask::askLicence(const LicenceText& text) {
    std::unique_lock<std::mutex> lock(mutex);
    licence = text;
    licenceAnswer.reset();
    answered.wait(lock, [this]() { return licenceAnswer.has_value() || cancelRequested.load(); });
    const bool accepted = licenceAnswer.value_or(false);
    licence.reset();
    licenceAnswer.reset();
    return accepted;
}

void ToolchainInstallTask::drawModals() {
    const std::optional<LicenceText> pending = pendingLicence();
    if (!pending) return;
    if (!ImGui::IsPopupOpen(LICENCE_TITLE)) ImGui::OpenPopup(LICENCE_TITLE);
    ImGui::SetNextWindowSize(ImVec2(720, 560), ImGuiCond_Appearing);
    if (!EditorModal::begin(LICENCE_TITLE, nullptr, 0)) return;
    EditorModal::message("Accept the " + pending->id + " to install the Android SDK packages. Declining installs nothing of the SDK.");
    ImGui::TextWrapped("The Android SDK packages are Google's, under this licence (%s). Read it, then accept it to install them. "
                       "Declining installs nothing of the SDK.", pending->id.c_str());
    ImGui::BeginChild("##LicenceText", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.5f), ImGuiChildFlags_Borders);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(pending->text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    if (EditorModal::button("Accept", "accept")) {
        answerLicence(true);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (EditorModal::button("Decline", "decline")) {
        answerLicence(false);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

}  // namespace jasperengine::editor::toolchains
