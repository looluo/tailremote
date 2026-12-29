#pragma once

#include "media/DisplayIsolationPolicy.h"

#include <atomic>
#include <mutex>
#include <string>

namespace tv {

struct IsolationActivateResult {
    bool ok = false;
    int httpStatus = 200;
    std::string error;
    std::string code;
    std::string vddInstallDetail;
};

class DisplayIsolation {
public:
    bool isIsolated() const { return isolated_.load(std::memory_order_acquire); }

    bool reconcileOnStartup();
    IsolationActivateResult activateForSession(int targetW, int targetH);
    bool enforceVirtualOnlyIfActive();
    bool restoreIfNeeded();

private:
    bool loadPersistedSnapshotLocked();
    void rollbackFreshActivationLocked(const isolation::TopologyData& snap);

    mutable std::mutex mu_;
    isolation::IsolationStateMachine sm_;
    std::atomic_bool isolated_{false};
};

}
