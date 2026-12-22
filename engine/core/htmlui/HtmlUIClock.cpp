// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "HtmlUIClock.h"

#include "Log.h"

#include <cmath>

using namespace jasperengine;

namespace {

    double accumulatedTime = 0.0;
    double gameTime = 0.0;
    double pausableTime = 0.0;
    std::optional<double> fixedTime;
    std::optional<double> fixedGameTime;
    std::optional<double> fixedPausableTime;

    bool validFixed(std::optional<double> seconds, const char* what){
        if (seconds && (!std::isfinite(*seconds) || *seconds < 0.0)){
            Log::warn("[HTML UI] HtmlUIClock::%s(%f) ignored: the time must be finite and not negative", what, *seconds);
            return false;
        }
        return true;
    }

}

double HtmlUIClock::now(){
    return fixedTime ? *fixedTime : accumulatedTime;
}

double HtmlUIClock::now(UIDocumentUpdateMode mode){
    if (mode == UIDocumentUpdateMode::GAME_TIME)
        return fixedGameTime ? *fixedGameTime : gameTime;
    if (mode == UIDocumentUpdateMode::UNSCALED_PAUSABLE)
        return fixedPausableTime ? *fixedPausableTime : pausableTime;
    return now();
}

int HtmlUIClock::animationClockOf(UIDocumentUpdateMode mode){
    return mode == UIDocumentUpdateMode::GAME_TIME ? 1 : mode == UIDocumentUpdateMode::UNSCALED_PAUSABLE ? 2 : 0;
}

UIDocumentUpdateMode HtmlUIClock::modeOfAnimationClock(int clock){
    return clock == 1 ? UIDocumentUpdateMode::GAME_TIME : clock == 2 ? UIDocumentUpdateMode::UNSCALED_PAUSABLE : UIDocumentUpdateMode::UNSCALED_TIME;
}

void HtmlUIClock::advanceGame(double scaledSeconds, double pausableSeconds){
    if (fixedTime || fixedGameTime)
        return;
    if (std::isfinite(scaledSeconds) && scaledSeconds > 0.0)
        gameTime += scaledSeconds;
    if (!fixedPausableTime && std::isfinite(pausableSeconds) && pausableSeconds > 0.0)
        pausableTime += pausableSeconds;
}

void HtmlUIClock::advance(double unscaledSeconds){
    if (fixedTime || !std::isfinite(unscaledSeconds) || unscaledSeconds <= 0.0)
        return;

    accumulatedTime += unscaledSeconds;
}

void HtmlUIClock::setFixedTime(std::optional<double> seconds){
    if (!validFixed(seconds, "setFixedTime"))
        return;

    // released: the running time goes on from where it was pinned
    if (fixedTime && !seconds){
        accumulatedTime = *fixedTime;
    }
    fixedTime = seconds;
}

std::optional<double> HtmlUIClock::getFixedTime(){
    return fixedTime;
}

void HtmlUIClock::setFixedGameTime(std::optional<double> seconds){
    if (!validFixed(seconds, "setFixedGameTime"))
        return;

    if (fixedGameTime && !seconds){
        gameTime = *fixedGameTime;
    }
    fixedGameTime = seconds;
}

std::optional<double> HtmlUIClock::getFixedGameTime(){
    return fixedGameTime;
}

void HtmlUIClock::setFixedPausableTime(std::optional<double> seconds){
    if (!validFixed(seconds, "setFixedPausableTime"))
        return;

    if (fixedPausableTime && !seconds){
        pausableTime = *fixedPausableTime;
    }
    fixedPausableTime = seconds;
}

std::optional<double> HtmlUIClock::getFixedPausableTime(){
    return fixedPausableTime;
}

void HtmlUIClock::reset(){
    accumulatedTime = 0.0;
    gameTime = 0.0;
    pausableTime = 0.0;
    fixedTime.reset();
    fixedGameTime.reset();
    fixedPausableTime.reset();
}
