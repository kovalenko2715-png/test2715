// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <utility>

namespace jasperengine {

    struct AssetIORetryClock {
        std::atomic<int> elapsed{0};

        explicit AssetIORetryClock(std::function<void(const std::string&)> retry = nullptr, std::function<void()> resume = nullptr){
            setRetryHooks(std::move(retry), [this, resume](int ms){
                elapsed += ms;
                if (resume) resume();
            });
        }
        ~AssetIORetryClock(){ setRetryHooks({}, {}); }

    private:
        static void setRetryHooks(std::function<void(const std::string&)> retry, std::function<void(int)> wait);
    };

}
