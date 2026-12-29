#include "DisplayIsolation.h"
#include "Service.h"
#include "SettingsStore.h"
#include "VirtualDisplay.h"

#include <windows.h>
#include <cwctype>
#include <optional>
#include <vector>

namespace tv {
namespace {

constexpr wchar_t kSnapshotFileName[] = L"display-isolation.bin";

struct AttachedCounts {
    int physical = 0;
    int virt = 0;
};

AttachedCounts countAttachedDisplays() {
    AttachedCounts counts{};
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        if (vdd::isVirtualOutput(dd.DeviceName)) ++counts.virt;
        else ++counts.physical;
    }
    return counts;
}

bool isVirtualDisplayConfigPath(const DISPLAYCONFIG_PATH_INFO& path) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
    srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    srcName.header.size = sizeof(srcName);
    srcName.header.adapterId = path.sourceInfo.adapterId;
    srcName.header.id = path.sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&srcName.header) == ERROR_SUCCESS &&
        srcName.viewGdiDeviceName[0] != L'\0' &&
        vdd::isVirtualOutput(srcName.viewGdiDeviceName)) {
        return true;
    }

    DISPLAYCONFIG_ADAPTER_NAME adapterName{};
    adapterName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
    adapterName.header.size = sizeof(adapterName);
    adapterName.header.adapterId = path.sourceInfo.adapterId;
    if (DisplayConfigGetDeviceInfo(&adapterName.header) == ERROR_SUCCESS) {
        std::wstring devPath = adapterName.adapterDevicePath;
        for (auto& ch : devPath) ch = towlower(ch);
        if (devPath.find(L"mttvdd") != std::wstring::npos) return true;
    }
    return false;
}

bool queryActiveTopology(isolation::TopologyData& out) {
    out = {};
    constexpr UINT32 kFlagAttempts[] = {
        QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE,
        QDC_ONLY_ACTIVE_PATHS,
    };
    for (UINT32 qdcFlags : kFlagAttempts) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            UINT32 pathCount = 0;
            UINT32 modeCount = 0;
            LONG st = GetDisplayConfigBufferSizes(qdcFlags, &pathCount, &modeCount);
            if (st != ERROR_SUCCESS) break;
            if (pathCount == 0) {
                out.virtualModeAware = (qdcFlags & QDC_VIRTUAL_MODE_AWARE) != 0;
                return true;
            }

            std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
            std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
            st = QueryDisplayConfig(qdcFlags, &pathCount, paths.data(),
                                    &modeCount, modes.data(), nullptr);
            if (st == ERROR_INSUFFICIENT_BUFFER) continue;
            if (st != ERROR_SUCCESS) break;

            paths.resize(pathCount);
            modes.resize(modeCount);
            for (const auto& path : paths) {
                if (isVirtualDisplayConfigPath(path)) {
                    out.virtualWasPreexisting = true;
                } else {
                    out.hadPhysical = true;
                }
            }
            out.virtualModeAware = (qdcFlags & QDC_VIRTUAL_MODE_AWARE) != 0;
            out.paths = std::move(paths);
            out.modes = std::move(modes);
            return true;
        }
    }
    return false;
}

std::optional<bool> hasConnectedPhysicalMonitor() {
    for (int attempt = 0; attempt < 4; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        LONG st = GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &pathCount, &modeCount);
        if (st != ERROR_SUCCESS) return std::nullopt;
        if (pathCount == 0) return false;

        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        st = QueryDisplayConfig(QDC_ALL_PATHS, &pathCount, paths.data(),
                                &modeCount, modes.data(), nullptr);
        if (st == ERROR_INSUFFICIENT_BUFFER) continue;
        if (st != ERROR_SUCCESS) return std::nullopt;

        paths.resize(pathCount);
        for (const auto& path : paths) {
            if (!path.targetInfo.targetAvailable) continue;
            if (!isVirtualDisplayConfigPath(path)) return true;
        }
        return false;
    }
    return std::nullopt;
}

bool waitForVirtualOnly(DWORD maxWaitMs) {
    const ULONGLONG start = GetTickCount64();
    while (true) {
        const auto counts = countAttachedDisplays();
        if (counts.virt > 0 && counts.physical == 0) return true;
        if (GetTickCount64() - start >= maxWaitMs) return false;
        Sleep(200);
    }
}

bool waitForPhysicalAttached(DWORD maxWaitMs) {
    const ULONGLONG start = GetTickCount64();
    while (true) {
        if (countAttachedDisplays().physical > 0) return true;
        if (GetTickCount64() - start >= maxWaitMs) return false;
        Sleep(200);
    }
}

bool virtualDisplayHasResolution(int targetW, int targetH) {
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        if (!vdd::isVirtualOutput(dd.DeviceName)) continue;
        DEVMODEW cur{};
        cur.dmSize = sizeof(cur);
        if (EnumDisplaySettingsExW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur, 0)) {
            return static_cast<int>(cur.dmPelsWidth) == targetW &&
                   static_cast<int>(cur.dmPelsHeight) == targetH;
        }
    }
    return false;
}

bool applyVirtualOnlyTopology() {
    const auto initialCounts = countAttachedDisplays();
    if (initialCounts.virt > 0 && initialCounts.physical == 0) {
        return true;
    }

    isolation::TopologyData active;
    if (!queryActiveTopology(active) || active.paths.empty()) {
        return false;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> nextPaths;
    std::vector<DISPLAYCONFIG_MODE_INFO> nextModes;
    if (!isolation::buildVirtualOnlyTopology(active.paths, active.modes,
                                             isVirtualDisplayConfigPath,
                                             nextPaths, nextModes)) {
        return false;
    }

    // Explicitly omit SDC_SAVE_TO_DATABASE so a sudden power loss does not persist blank physical monitors.
    constexpr UINT32 kBaseFlags =
        SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;

    LONG st = ERROR_GEN_FAILURE;
    if (active.virtualModeAware) {
        st = SetDisplayConfig(static_cast<UINT32>(nextPaths.size()), nextPaths.data(),
                              static_cast<UINT32>(nextModes.size()), nextModes.data(),
                              kBaseFlags | SDC_VIRTUAL_MODE_AWARE);
    }
    if (st != ERROR_SUCCESS) {
        st = SetDisplayConfig(static_cast<UINT32>(nextPaths.size()), nextPaths.data(),
                              static_cast<UINT32>(nextModes.size()), nextModes.data(),
                              kBaseFlags);
    }
    if (st != ERROR_SUCCESS) {
        return false;
    }
    return waitForVirtualOnly(3000);
}

isolation::PhysicalRestoreOutcome restorePhysicalTopology(const isolation::TopologyData& snap) {
    if (!snap.hadPhysical) return isolation::PhysicalRestoreOutcome::NoPhysicalMonitor;

    if (!snap.paths.empty()) {
        auto paths = snap.paths;
        auto modes = snap.modes;
        constexpr UINT32 kBaseFlags =
            SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;
        LONG st = ERROR_GEN_FAILURE;
        if (snap.virtualModeAware) {
            st = SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
                                  static_cast<UINT32>(modes.size()), modes.data(),
                                  kBaseFlags | SDC_VIRTUAL_MODE_AWARE);
        }
        if (st != ERROR_SUCCESS) {
            st = SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
                                  static_cast<UINT32>(modes.size()), modes.data(),
                                  kBaseFlags);
        }
        if (st == ERROR_SUCCESS && waitForPhysicalAttached(3000)) {
            return isolation::PhysicalRestoreOutcome::Restored;
        }
    }

    constexpr UINT32 kFallbacks[] = {
        SDC_TOPOLOGY_EXTEND | SDC_APPLY,
        SDC_TOPOLOGY_INTERNAL | SDC_APPLY,
        SDC_TOPOLOGY_EXTERNAL | SDC_APPLY,
    };
    for (UINT32 flags : kFallbacks) {
        if (SetDisplayConfig(0, nullptr, 0, nullptr, flags) == ERROR_SUCCESS) {
            if (waitForPhysicalAttached(1500)) {
                return isolation::PhysicalRestoreOutcome::Restored;
            }
        }
    }

    if (countAttachedDisplays().physical > 0) {
        return isolation::PhysicalRestoreOutcome::Restored;
    }
    const auto connected = hasConnectedPhysicalMonitor();
    if (connected.has_value() && !*connected) {
        return isolation::PhysicalRestoreOutcome::NoPhysicalMonitor;
    }
    return isolation::PhysicalRestoreOutcome::Failed;
}

}

bool DisplayIsolation::loadPersistedSnapshotLocked() {
    if (sm_.isIsolated() || sm_.hasSnapshot()) return true;
    if (!settings::hasBinaryState(kSnapshotFileName)) return false;

    std::string raw;
    if (!settings::readBinaryState(kSnapshotFileName, raw)) {
        return false;
    }
    isolation::TopologyData restored;
    if (!isolation::deserializeSnapshot(raw, restored)) {
        settings::removeBinaryState(kSnapshotFileName);
        return false;
    }
    const bool loaded = sm_.loadPersistedSnapshot(std::move(restored));
    isolated_.store(sm_.isIsolated(), std::memory_order_release);
    return loaded;
}

void DisplayIsolation::rollbackFreshActivationLocked(const isolation::TopologyData& snap) {
    auto outcome = isolation::PhysicalRestoreOutcome::NoPhysicalMonitor;
    if (snap.hadPhysical) {
        outcome = restorePhysicalTopology(snap);
    }
    if (!snap.virtualWasPreexisting && countAttachedDisplays().physical > 0) {
        std::string ignored;
        vdd::removeVirtualDisplay(ignored);
    }
    if (isolation::shouldFinalizeRestore(outcome)) {
        settings::removeBinaryState(kSnapshotFileName);
        sm_.rollbackActivation();
        isolated_.store(false, std::memory_order_release);
        return;
    }
    if (!sm_.isIsolated()) {
        sm_.beginActivation(snap);
    }
    isolated_.store(true, std::memory_order_release);
}

bool DisplayIsolation::reconcileOnStartup() {
    return restoreIfNeeded();
}

IsolationActivateResult DisplayIsolation::activateForSession(int targetW, int targetH) {
    std::lock_guard lock(mu_);
    syncInputDesktop();

    const auto drvState = vdd::queryDriverState();
    const bool elevated = vdd::isProcessElevated();
    const auto decision = isolation::evaluateDriverGuard(drvState, elevated);

    if (decision == isolation::GuardDecision::RejectDisabled) {
        return {false, 412,
                "Virtual Display Driver is disabled on this PC. Enable it in Device Manager or turn off Virtual screen in TailRemote.",
                "vdd-disabled", {}};
    }
    if (decision == isolation::GuardDecision::RejectNotInstalled) {
        return {false, 412,
                "Virtual Display Driver is not installed. Install it in the TailRemote app on Windows, or turn off Virtual screen.",
                "vdd-not-installed", {}};
    }

    loadPersistedSnapshotLocked();

    bool capturedFreshSnapshot = false;
    isolation::TopologyData freshSnapshot;
    if (!sm_.isIsolated()) {
        if (!queryActiveTopology(freshSnapshot)) {
            return {false, 500, "Could not snapshot current display topology.", "vdd-snapshot-failed", {}};
        }
        const std::string encoded = isolation::serializeSnapshot(freshSnapshot);
        std::string writeErr;
        if (encoded.empty() || !settings::writeBinaryState(kSnapshotFileName, encoded, &writeErr)) {
            return {false, 500,
                    writeErr.empty() ? "Could not save display restore snapshot." : writeErr,
                    "vdd-snapshot-failed", {}};
        }
        capturedFreshSnapshot = true;
    }

    if (decision == isolation::GuardDecision::SilentInstallThenProceed) {
        auto inst = vdd::downloadAndInstallDriverSilent(targetW, targetH, true);
        if (!inst.ok) {
            if (capturedFreshSnapshot) {
                rollbackFreshActivationLocked(freshSnapshot);
            }
            return {false, 500,
                    inst.error.empty() ? "Could not install Virtual Display Driver." : inst.error,
                    "vdd-install-failed",
                    inst.detail.empty() ? inst.error : inst.detail};
        }
    }

    std::string vErr;
    if (!vdd::setVirtualDisplay(targetW, targetH, false, vErr)) {
        if (capturedFreshSnapshot) {
            rollbackFreshActivationLocked(freshSnapshot);
        }
        return {false, 500,
                vErr.empty() ? "Could not configure the virtual display." : vErr,
                "vdd-activate-failed", {}};
    }

    if (capturedFreshSnapshot) {
        if (!sm_.beginActivation(freshSnapshot)) {
            rollbackFreshActivationLocked(freshSnapshot);
            return {false, 500, "Could not enter display isolation state.", "vdd-isolate-failed", {}};
        }
    }

    if (!applyVirtualOnlyTopology()) {
        if (capturedFreshSnapshot) {
            rollbackFreshActivationLocked(freshSnapshot);
        }
        return {false, 500, "Could not switch to virtual display only.", "vdd-isolate-failed", {}};
    }

    if (!virtualDisplayHasResolution(targetW, targetH)) {
        std::string modeErr;
        vdd::setVirtualDisplay(targetW, targetH, false, modeErr);
        if (!applyVirtualOnlyTopology()) {
            if (capturedFreshSnapshot) {
                rollbackFreshActivationLocked(freshSnapshot);
            }
            return {false, 500, "Could not keep virtual display isolated.", "vdd-isolate-failed", {}};
        }
    }

    const auto finalCounts = countAttachedDisplays();
    if (finalCounts.virt == 0 || finalCounts.physical != 0) {
        if (capturedFreshSnapshot) {
            rollbackFreshActivationLocked(freshSnapshot);
        }
        return {false, 500, "Could not turn off physical monitors.", "vdd-isolate-failed", {}};
    }

    isolated_.store(true, std::memory_order_release);
    return {true, 200, {}, {}, {}};
}

bool DisplayIsolation::enforceVirtualOnlyIfActive() {
    std::lock_guard lock(mu_);
    syncInputDesktop();
    if (!sm_.isIsolated()) return true;
    const auto counts = countAttachedDisplays();
    if (counts.virt > 0 && counts.physical == 0) return true;
    return applyVirtualOnlyTopology();
}

bool DisplayIsolation::restoreIfNeeded() {
    std::lock_guard lock(mu_);
    syncInputDesktop();
    loadPersistedSnapshotLocked();

    if (!sm_.beginRestore()) {
        isolated_.store(sm_.isIsolated(), std::memory_order_release);
        return !sm_.isIsolated() && !settings::hasBinaryState(kSnapshotFileName);
    }

    const isolation::TopologyData snap = *sm_.snapshot();
    const auto outcome = sm_.shouldRestorePhysicalTopology()
        ? restorePhysicalTopology(snap)
        : isolation::PhysicalRestoreOutcome::NoPhysicalMonitor;

    const auto afterCounts = countAttachedDisplays();
    if (sm_.shouldRemoveVirtualOnRestore(afterCounts.physical > 0)) {
        std::string ignored;
        vdd::removeVirtualDisplay(ignored);
    }

    if (isolation::shouldFinalizeRestore(outcome)) {
        settings::removeBinaryState(kSnapshotFileName);
        sm_.completeRestore(true);
        isolated_.store(false, std::memory_order_release);
        return true;
    }

    sm_.completeRestore(false);
    isolated_.store(sm_.isIsolated(), std::memory_order_release);
    return false;
}

}
