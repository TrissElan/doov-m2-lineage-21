#include <dlfcn.h>
#include <utils/RefBase.h>
#include <utils/Thread.h>

namespace {
constexpr int32_t kInitialStrongValue = 1 << 28;
using ThreadRunFn = android::status_t (*)(android::Thread*, const char*, int32_t, size_t);

ThreadRunFn resolveRealThreadRun() {
    void* libutils = dlopen("libutils.so", RTLD_NOLOAD | RTLD_LAZY);
    if (libutils != nullptr) {
        void* sym = dlsym(libutils, "_ZN7android6Thread3runEPKcim");
        if (sym != nullptr) {
            return reinterpret_cast<ThreadRunFn>(sym);
        }
    }
    return reinterpret_cast<ThreadRunFn>(dlsym(RTLD_NEXT, "_ZN7android6Thread3runEPKcim"));
}
}  // namespace

extern "C" android::status_t _ZN7android6Thread3runEPKcim(
        android::Thread* self, const char* name, int32_t priority, size_t stack) {
    static ThreadRunFn real_run = resolveRealThreadRun();
    if (real_run == nullptr) {
        return android::UNKNOWN_ERROR;
    }
    if (self != nullptr && self->getStrongCount() == kInitialStrongValue) {
        self->incStrong(self);
        android::status_t res = real_run(self, name, priority, stack);
        if (res == android::OK) {
            self->decStrong(self);
        }
        return res;
    }
    return real_run(self, name, priority, stack);
}
