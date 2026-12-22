// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PlayerLaunch.h"

#include "PlatformConfig.h"
#include "player/RunControl.h"
#include "debug/RemoteConsole.h"
#include "device/Device.h"
#include "device/GpuQuirks.h"

#include <cstdio>
#include <cstdlib>

using namespace jasperengine;

namespace {
    player::GameConfigurator gameConfigurator = nullptr;
}

void jasperengine::player::setGameConfigurator(GameConfigurator configurator) {
    gameConfigurator = configurator;
}

bool jasperengine::player::hasGameConfigurator() {
    return gameConfigurator != nullptr;
}

int jasperengine::player::launch(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
    return launch(args, gameConfigurator ? ParseMode::Strict : ParseMode::Lenient);
}

int jasperengine::player::launch(const std::vector<std::string>& args, ParseMode mode) {
    auto parsed = parse(args, mode);
    if (auto* error = std::get_if<ParseError>(&parsed)) {
        std::fprintf(stderr, "%s\n", error->message.c_str());
        return EXIT_BAD_ARGUMENTS;
    }
    LaunchOptions& options = std::get<LaunchOptions>(parsed);
    // the remote console's token: the option, else the environment (how the editor hands it to a
    // player on this computer, where another process could read a command line)
    if (options.remoteConsoleToken.empty()) {
        if (const char* token = std::getenv(console::remote::TOKEN_VARIABLE))
            options.remoteConsoleToken = token;
    }
    // and it goes from the environment: a process the game starts (a browser for a URL, a helper)
    // must not inherit it
#if defined(_WIN32)
    _putenv_s(console::remote::TOKEN_VARIABLE, "");
#else
    unsetenv(console::remote::TOKEN_VARIABLE);
#endif
    RunControl::configure(options);
    // before the render device is set up: quirks resolve once, there
    GpuQuirks::setCommandLineOverrides(options.gpuQuirks);

    PlatformConfig& config = platformConfig();
    if (!options.content.empty())
        config.contentRoot = options.content.string();

    if (gameConfigurator) {
        const int code = gameConfigurator(options);
        if (code >= 0) return code;
    }

    // the options go over the build's and the game's settings
    if (options.width > 0 && options.height > 0) {
        config.width = options.width;
        config.height = options.height;
    }
    if (options.headless) {
        config.headless = true;
        // a headless run goes as fast as it can: no vsync (R17)
        config.vsync = false;
        // a fullscreen or maximized window would take the screen's size, not the run's
        config.windowMode = 0;
    }
    if (options.headless || options.silentAudio || !options.audioCapture.empty())
        config.silentAudio = true;
    DeviceTier tier;
    if (!options.deviceTier.empty() && DeviceNames::tierFromName(options.deviceTier.c_str(), tier))
        Device::setTier(tier);
    return -1;
}
