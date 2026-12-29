#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "VirtualDisplayPolicy.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tv::isolation {

enum class IsolationPhase : uint8_t {
    Inactive = 0,
    Active = 1,
    Restoring = 2,
};

enum class GuardDecision : uint8_t {
    Proceed = 0,
    SilentInstallThenProceed = 1,
    RejectNotInstalled = 2,
    RejectDisabled = 3,
};

enum class PhysicalRestoreOutcome : uint8_t {
    Restored = 0,
    NoPhysicalMonitor = 1,
    Failed = 2,
};

constexpr bool shouldFinalizeRestore(PhysicalRestoreOutcome outcome) {
    return outcome == PhysicalRestoreOutcome::Restored ||
           outcome == PhysicalRestoreOutcome::NoPhysicalMonitor;
}

struct TargetSize {
    int width = 1920;
    int height = 1080;
    bool operator==(const TargetSize&) const = default;
};

struct TopologyData {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    bool hadPhysical = false;
    bool virtualWasPreexisting = false;
    bool virtualModeAware = false;
};

constexpr GuardDecision evaluateDriverGuard(vdd::policy::DriverState state, bool elevated) {
    switch (state) {
        case vdd::policy::DriverState::Installed:
            return GuardDecision::Proceed;
        case vdd::policy::DriverState::Disabled:
            return GuardDecision::RejectDisabled;
        case vdd::policy::DriverState::NotInstalled:
            return elevated ? GuardDecision::SilentInstallThenProceed : GuardDecision::RejectNotInstalled;
    }
    return GuardDecision::RejectNotInstalled;
}

constexpr TargetSize resolveTargetVirtualSize(int viewerW, int viewerH,
                                              int maxW, int maxH,
                                              int fallbackW, int fallbackH) {
    int rawW = 1920;
    int rawH = 1080;
    if (viewerW > 0 && viewerH > 0) {
        rawW = viewerW;
        rawH = viewerH;
    } else if (fallbackW > 0 && fallbackH > 0) {
        rawW = fallbackW;
        rawH = fallbackH;
    } else if (maxW > 0 && maxH > 0) {
        rawW = maxW;
        rawH = maxH;
    }
    return {
        vdd::policy::virtualPixelSide(rawW, false, 640),
        vdd::policy::virtualPixelSide(rawH, false, 480),
    };
}

inline bool buildVirtualOnlyTopology(
    const std::vector<DISPLAYCONFIG_PATH_INFO>& activePaths,
    const std::vector<DISPLAYCONFIG_MODE_INFO>& activeModes,
    const std::function<bool(const DISPLAYCONFIG_PATH_INFO&)>& isVirtualPath,
    std::vector<DISPLAYCONFIG_PATH_INFO>& outPaths,
    std::vector<DISPLAYCONFIG_MODE_INFO>& outModes) {
    outPaths.clear();
    outModes.clear();
    if (activePaths.empty() || !isVirtualPath) return false;

    size_t primaryVirtualIdx = activePaths.size();
    for (size_t i = 0; i < activePaths.size(); ++i) {
        if (isVirtualPath(activePaths[i])) {
            primaryVirtualIdx = i;
            break;
        }
    }
    if (primaryVirtualIdx == activePaths.size()) {
        return false;
    }

    DISPLAYCONFIG_PATH_INFO virtPath = activePaths[primaryVirtualIdx];
    virtPath.flags |= DISPLAYCONFIG_PATH_ACTIVE;

    auto appendMode = [&](uint32_t oldIdx, uint32_t invalidVal, DISPLAYCONFIG_MODE_INFO_TYPE expectedType,
                          bool resetSourceOrigin) -> uint32_t {
        if (oldIdx == invalidVal || oldIdx >= activeModes.size()) return invalidVal;
        DISPLAYCONFIG_MODE_INFO mode = activeModes[oldIdx];
        if (mode.infoType != expectedType) return invalidVal;
        if (resetSourceOrigin) {
            mode.sourceMode.position.x = 0;
            mode.sourceMode.position.y = 0;
        }
        const uint32_t newIdx = static_cast<uint32_t>(outModes.size());
        outModes.push_back(mode);
        return newIdx;
    };

    if ((virtPath.flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE) != 0) {
        virtPath.sourceInfo.cloneGroupId = DISPLAYCONFIG_PATH_CLONE_GROUP_INVALID;
        virtPath.sourceInfo.sourceModeInfoIdx = appendMode(
            virtPath.sourceInfo.sourceModeInfoIdx,
            DISPLAYCONFIG_PATH_SOURCE_MODE_IDX_INVALID,
            DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE, true);
        virtPath.targetInfo.targetModeInfoIdx = appendMode(
            virtPath.targetInfo.targetModeInfoIdx,
            DISPLAYCONFIG_PATH_TARGET_MODE_IDX_INVALID,
            DISPLAYCONFIG_MODE_INFO_TYPE_TARGET, false);
        virtPath.targetInfo.desktopModeInfoIdx = appendMode(
            virtPath.targetInfo.desktopModeInfoIdx,
            DISPLAYCONFIG_PATH_DESKTOP_IMAGE_IDX_INVALID,
            DISPLAYCONFIG_MODE_INFO_TYPE_DESKTOP_IMAGE, false);
    } else {
        virtPath.sourceInfo.modeInfoIdx = appendMode(
            virtPath.sourceInfo.modeInfoIdx,
            DISPLAYCONFIG_PATH_MODE_IDX_INVALID,
            DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE, true);
        virtPath.targetInfo.modeInfoIdx = appendMode(
            virtPath.targetInfo.modeInfoIdx,
            DISPLAYCONFIG_PATH_MODE_IDX_INVALID,
            DISPLAYCONFIG_MODE_INFO_TYPE_TARGET, false);
    }

    outPaths.push_back(virtPath);
    return true;
}

namespace detail {

inline constexpr uint32_t kSnapshotVersion = 1u;
inline constexpr uint32_t kMaxSnapshotPaths = 256u;
inline constexpr uint32_t kMaxSnapshotModes = 512u;
inline constexpr uint32_t kFlagHadPhysical = 1u << 0;
inline constexpr uint32_t kFlagVirtualPreexisting = 1u << 1;
inline constexpr uint32_t kFlagVirtualModeAware = 1u << 2;
inline constexpr uint32_t kKnownFlagsMask =
    kFlagHadPhysical | kFlagVirtualPreexisting | kFlagVirtualModeAware;

struct SnapshotHeader {
    char magic[4];
    uint32_t version;
    uint32_t pathStructSize;
    uint32_t modeStructSize;
    uint32_t pathCount;
    uint32_t modeCount;
    uint32_t flags;
    uint32_t checksum;
};
static_assert(sizeof(SnapshotHeader) == 32u);

inline uint32_t fnv1a32(const uint8_t* data, size_t len, uint32_t seed = 2166136261u) {
    uint32_t h = seed;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

inline uint32_t computeSnapshotChecksum(const SnapshotHeader& hdr,
                                        const uint8_t* payload,
                                        size_t payloadLen) {
    uint32_t h = fnv1a32(reinterpret_cast<const uint8_t*>(&hdr), offsetof(SnapshotHeader, checksum));
    if (payload && payloadLen > 0) {
        h = fnv1a32(payload, payloadLen, h);
    }
    return h;
}

}

inline std::string serializeSnapshot(const TopologyData& data) {
    if (data.paths.size() > detail::kMaxSnapshotPaths ||
        data.modes.size() > detail::kMaxSnapshotModes) {
        return {};
    }

    detail::SnapshotHeader hdr{};
    hdr.magic[0] = 'T';
    hdr.magic[1] = 'R';
    hdr.magic[2] = 'D';
    hdr.magic[3] = 'I';
    hdr.version = detail::kSnapshotVersion;
    hdr.pathStructSize = static_cast<uint32_t>(sizeof(DISPLAYCONFIG_PATH_INFO));
    hdr.modeStructSize = static_cast<uint32_t>(sizeof(DISPLAYCONFIG_MODE_INFO));
    hdr.pathCount = static_cast<uint32_t>(data.paths.size());
    hdr.modeCount = static_cast<uint32_t>(data.modes.size());
    hdr.flags = (data.hadPhysical ? detail::kFlagHadPhysical : 0u) |
                (data.virtualWasPreexisting ? detail::kFlagVirtualPreexisting : 0u) |
                (data.virtualModeAware ? detail::kFlagVirtualModeAware : 0u);

    const size_t pathsBytes = data.paths.size() * sizeof(DISPLAYCONFIG_PATH_INFO);
    const size_t modesBytes = data.modes.size() * sizeof(DISPLAYCONFIG_MODE_INFO);
    const size_t payloadBytes = pathsBytes + modesBytes;

    std::string out(sizeof(detail::SnapshotHeader) + payloadBytes, '\0');
    auto* payloadDst = reinterpret_cast<uint8_t*>(out.data()) + sizeof(detail::SnapshotHeader);
    if (pathsBytes > 0) {
        std::memcpy(payloadDst, data.paths.data(), pathsBytes);
    }
    if (modesBytes > 0) {
        std::memcpy(payloadDst + pathsBytes, data.modes.data(), modesBytes);
    }
    hdr.checksum = detail::computeSnapshotChecksum(hdr, payloadDst, payloadBytes);
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    return out;
}

inline bool deserializeSnapshot(std::string_view bytes, TopologyData& out) {
    out = {};
    if (bytes.size() < sizeof(detail::SnapshotHeader)) return false;

    detail::SnapshotHeader hdr{};
    std::memcpy(&hdr, bytes.data(), sizeof(hdr));

    if (hdr.magic[0] != 'T' || hdr.magic[1] != 'R' || hdr.magic[2] != 'D' || hdr.magic[3] != 'I') {
        return false;
    }
    if (hdr.version != detail::kSnapshotVersion) return false;
    if (hdr.pathStructSize != sizeof(DISPLAYCONFIG_PATH_INFO)) return false;
    if (hdr.modeStructSize != sizeof(DISPLAYCONFIG_MODE_INFO)) return false;
    if (hdr.pathCount > detail::kMaxSnapshotPaths || hdr.modeCount > detail::kMaxSnapshotModes) {
        return false;
    }
    if ((hdr.flags & ~detail::kKnownFlagsMask) != 0u) return false;

    const size_t pathsBytes = static_cast<size_t>(hdr.pathCount) * sizeof(DISPLAYCONFIG_PATH_INFO);
    const size_t modesBytes = static_cast<size_t>(hdr.modeCount) * sizeof(DISPLAYCONFIG_MODE_INFO);
    const size_t expectedSize = sizeof(detail::SnapshotHeader) + pathsBytes + modesBytes;
    if (bytes.size() != expectedSize) return false;

    const auto* payload = reinterpret_cast<const uint8_t*>(bytes.data()) + sizeof(detail::SnapshotHeader);
    const uint32_t expectedChecksum = detail::computeSnapshotChecksum(hdr, payload, pathsBytes + modesBytes);
    if (hdr.checksum != expectedChecksum) return false;

    out.paths.resize(hdr.pathCount);
    if (pathsBytes > 0) {
        std::memcpy(out.paths.data(), payload, pathsBytes);
    }
    out.modes.resize(hdr.modeCount);
    if (modesBytes > 0) {
        std::memcpy(out.modes.data(), payload + pathsBytes, modesBytes);
    }
    out.hadPhysical = (hdr.flags & detail::kFlagHadPhysical) != 0u;
    out.virtualWasPreexisting = (hdr.flags & detail::kFlagVirtualPreexisting) != 0u;
    out.virtualModeAware = (hdr.flags & detail::kFlagVirtualModeAware) != 0u;
    return true;
}

class IsolationStateMachine {
public:
    IsolationPhase phase() const { return phase_; }
    bool isIsolated() const { return phase_ == IsolationPhase::Active; }
    bool hasSnapshot() const { return snapshot_.has_value(); }
    const TopologyData* snapshot() const { return snapshot_ ? &*snapshot_ : nullptr; }

    bool beginActivation(TopologyData capturedSnapshot) {
        if (phase_ == IsolationPhase::Active) {
            return true;
        }
        if (phase_ == IsolationPhase::Restoring) {
            return false;
        }
        if (!snapshot_.has_value()) {
            snapshot_ = std::move(capturedSnapshot);
        }
        phase_ = IsolationPhase::Active;
        return true;
    }

    void rollbackActivation() {
        snapshot_.reset();
        phase_ = IsolationPhase::Inactive;
    }

    bool loadPersistedSnapshot(TopologyData restored) {
        if (phase_ != IsolationPhase::Inactive) return false;
        snapshot_ = std::move(restored);
        phase_ = IsolationPhase::Active;
        return true;
    }

    bool beginRestore() {
        if (phase_ == IsolationPhase::Restoring) return false;
        if (phase_ == IsolationPhase::Inactive && !snapshot_.has_value()) return false;
        phase_ = IsolationPhase::Restoring;
        return true;
    }

    void completeRestore(bool succeeded) {
        if (succeeded) {
            snapshot_.reset();
            phase_ = IsolationPhase::Inactive;
        } else {
            phase_ = snapshot_.has_value() ? IsolationPhase::Active : IsolationPhase::Inactive;
        }
    }

    bool shouldRestorePhysicalTopology() const {
        return snapshot_.has_value() && snapshot_->hadPhysical;
    }

    bool shouldRemoveVirtualOnRestore(bool hasAttachedPhysicalNow) const {
        return snapshot_.has_value() && !snapshot_->virtualWasPreexisting && hasAttachedPhysicalNow;
    }

private:
    IsolationPhase phase_ = IsolationPhase::Inactive;
    std::optional<TopologyData> snapshot_;
};

}
