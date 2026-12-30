// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdlib>
#include <string>

template <typename Service>
int runService() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto hal = ndk::SharedRefBase::make<Service>();
    const std::string instance = std::string(Service::descriptor) + "/default";
    if (AServiceManager_addService(hal->asBinder().get(), instance.c_str()) != STATUS_OK)
        return EXIT_FAILURE;
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
