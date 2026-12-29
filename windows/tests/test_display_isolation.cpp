#include "../host/media/DisplayIsolationPolicy.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace tv::isolation;
using tv::vdd::policy::DriverState;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static DISPLAYCONFIG_PATH_INFO makePath(UINT32 adapterLow, UINT32 srcId, UINT32 targetId,
                                        UINT32 srcModeIdx, UINT32 targetModeIdx,
                                        UINT32 flags = DISPLAYCONFIG_PATH_ACTIVE) {
    DISPLAYCONFIG_PATH_INFO p{};
    p.sourceInfo.adapterId.LowPart = adapterLow;
    p.sourceInfo.id = srcId;
    p.sourceInfo.modeInfoIdx = srcModeIdx;
    p.targetInfo.adapterId.LowPart = adapterLow;
    p.targetInfo.id = targetId;
    p.targetInfo.modeInfoIdx = targetModeIdx;
    p.flags = flags;
    return p;
}

static DISPLAYCONFIG_MODE_INFO makeSourceMode(UINT32 adapterLow, UINT32 id,
                                              UINT32 width, UINT32 height,
                                              LONG posX, LONG posY) {
    DISPLAYCONFIG_MODE_INFO m{};
    m.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    m.adapterId.LowPart = adapterLow;
    m.id = id;
    m.sourceMode.width = width;
    m.sourceMode.height = height;
    m.sourceMode.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
    m.sourceMode.position.x = posX;
    m.sourceMode.position.y = posY;
    return m;
}

static DISPLAYCONFIG_MODE_INFO makeTargetMode(UINT32 adapterLow, UINT32 id,
                                              UINT32 width, UINT32 height) {
    DISPLAYCONFIG_MODE_INFO m{};
    m.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    m.adapterId.LowPart = adapterLow;
    m.id = id;
    m.targetMode.targetVideoSignalInfo.activeSize.cx = width;
    m.targetMode.targetVideoSignalInfo.activeSize.cy = height;
    return m;
}

static DISPLAYCONFIG_MODE_INFO makeDesktopImageMode(UINT32 adapterLow, UINT32 id,
                                                    LONG width, LONG height) {
    DISPLAYCONFIG_MODE_INFO m{};
    m.infoType = DISPLAYCONFIG_MODE_INFO_TYPE_DESKTOP_IMAGE;
    m.adapterId.LowPart = adapterLow;
    m.id = id;
    m.desktopImageInfo.PathSourceSize.x = width;
    m.desktopImageInfo.PathSourceSize.y = height;
    return m;
}

static void testDriverGuard() {
    CHECK(evaluateDriverGuard(DriverState::Installed, false) == GuardDecision::Proceed);
    CHECK(evaluateDriverGuard(DriverState::Installed, true) == GuardDecision::Proceed);
    CHECK(evaluateDriverGuard(DriverState::Disabled, false) == GuardDecision::RejectDisabled);
    CHECK(evaluateDriverGuard(DriverState::Disabled, true) == GuardDecision::RejectDisabled);
    CHECK(evaluateDriverGuard(DriverState::NotInstalled, true) == GuardDecision::SilentInstallThenProceed);
    CHECK(evaluateDriverGuard(DriverState::NotInstalled, false) == GuardDecision::RejectNotInstalled);
}

static void testTargetVirtualSize() {
    CHECK((resolveTargetVirtualSize(2560, 1440, 1920, 1080, 1280, 720) == TargetSize{2560, 1440}));
    CHECK((resolveTargetVirtualSize(1921, 1081, 0, 0, 0, 0) == TargetSize{1920, 1080}));
    CHECK((resolveTargetVirtualSize(320, 200, 0, 0, 0, 0) == TargetSize{640, 480}));
    CHECK((resolveTargetVirtualSize(12000, 9000, 0, 0, 0, 0) == TargetSize{8192, 8192}));
    CHECK((resolveTargetVirtualSize(0, 0, 3840, 2160, 1920, 1080) == TargetSize{1920, 1080}));
    CHECK((resolveTargetVirtualSize(0, 1440, 1600, 900, 3440, 1440) == TargetSize{3440, 1440}));
    CHECK((resolveTargetVirtualSize(0, 0, 1600, 900, 0, 0) == TargetSize{1600, 900}));
    CHECK((resolveTargetVirtualSize(0, 0, 0, 0, 3440, 1440) == TargetSize{3440, 1440}));
    CHECK((resolveTargetVirtualSize(0, 0, 0, 0, 0, 0) == TargetSize{1920, 1080}));
    CHECK((resolveTargetVirtualSize(-100, -100, -50, -50, -1, -1) == TargetSize{1920, 1080}));
}

static void testBuildVirtualOnlyTopology() {
    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths = {
            makePath(1, 0, 10, 0, 1),
            makePath(2, 0, 20, 2, 3),
        };
        std::vector<DISPLAYCONFIG_MODE_INFO> modes = {
            makeSourceMode(1, 0, 1920, 1080, 0, 0),
            makeTargetMode(1, 10, 1920, 1080),
            makeSourceMode(2, 0, 2560, 1440, 1920, 0),
            makeTargetMode(2, 20, 2560, 1440),
        };
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        const bool ok = buildVirtualOnlyTopology(
            paths, modes,
            [](const DISPLAYCONFIG_PATH_INFO& p) { return p.sourceInfo.adapterId.LowPart == 2; },
            outPaths, outModes);
        CHECK(ok);
        CHECK(outPaths.size() == 1);
        CHECK(outModes.size() == 2);
        CHECK(outPaths[0].sourceInfo.adapterId.LowPart == 2);
        CHECK((outPaths[0].flags & DISPLAYCONFIG_PATH_ACTIVE) != 0);
        CHECK(outPaths[0].sourceInfo.modeInfoIdx == 0);
        CHECK(outPaths[0].targetInfo.modeInfoIdx == 1);
        CHECK(outModes[0].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE);
        CHECK(outModes[0].adapterId.LowPart == 2);
        CHECK(outModes[0].sourceMode.position.x == 0);
        CHECK(outModes[0].sourceMode.position.y == 0);
        CHECK(outModes[0].sourceMode.width == 2560);
        CHECK(outModes[0].sourceMode.height == 1440);
        CHECK(outModes[1].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET);
        CHECK(outModes[1].adapterId.LowPart == 2);
    }

    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths = {
            makePath(1, 0, 10, 0, 1),
            makePath(1, 1, 11, 2, 3),
            makePath(9, 0, 90, 4, 5),
        };
        std::vector<DISPLAYCONFIG_MODE_INFO> modes = {
            makeSourceMode(1, 0, 1920, 1080, 0, 0),
            makeTargetMode(1, 10, 1920, 1080),
            makeSourceMode(1, 1, 1920, 1080, 1920, 0),
            makeTargetMode(1, 11, 1920, 1080),
            makeSourceMode(9, 0, 1920, 1200, 3840, 200),
            makeTargetMode(9, 90, 1920, 1200),
        };
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        CHECK(buildVirtualOnlyTopology(
            paths, modes,
            [](const DISPLAYCONFIG_PATH_INFO& p) { return p.sourceInfo.adapterId.LowPart == 9; },
            outPaths, outModes));
        CHECK(outPaths.size() == 1);
        CHECK(outModes.size() == 2);
        CHECK((outPaths[0].flags & DISPLAYCONFIG_PATH_ACTIVE) != 0);
        CHECK(outPaths[0].sourceInfo.modeInfoIdx == 0);
        CHECK(outPaths[0].targetInfo.modeInfoIdx == 1);
        CHECK(outModes[0].sourceMode.position.x == 0);
        CHECK(outModes[0].sourceMode.position.y == 0);
        CHECK(outModes[0].sourceMode.width == 1920);
        CHECK(outModes[0].sourceMode.height == 1200);
    }

    {
        DISPLAYCONFIG_PATH_INFO physClone{};
        physClone.sourceInfo.adapterId.LowPart = 1;
        physClone.sourceInfo.id = 0;
        physClone.sourceInfo.cloneGroupId = 1;
        physClone.sourceInfo.sourceModeInfoIdx = 0;
        physClone.targetInfo.adapterId.LowPart = 1;
        physClone.targetInfo.id = 10;
        physClone.targetInfo.targetModeInfoIdx = 1;
        physClone.targetInfo.desktopModeInfoIdx = 2;
        physClone.flags = DISPLAYCONFIG_PATH_ACTIVE | DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE;

        DISPLAYCONFIG_PATH_INFO virtClone{};
        virtClone.sourceInfo.adapterId.LowPart = 7;
        virtClone.sourceInfo.id = 0;
        virtClone.sourceInfo.cloneGroupId = 1;
        virtClone.sourceInfo.sourceModeInfoIdx = 0;
        virtClone.targetInfo.adapterId.LowPart = 7;
        virtClone.targetInfo.id = 70;
        virtClone.targetInfo.targetModeInfoIdx = 3;
        virtClone.targetInfo.desktopModeInfoIdx = 4;
        virtClone.flags = DISPLAYCONFIG_PATH_ACTIVE | DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE;

        std::vector<DISPLAYCONFIG_PATH_INFO> paths = {physClone, virtClone};
        std::vector<DISPLAYCONFIG_MODE_INFO> modes = {
            makeSourceMode(7, 0, 2560, 1440, -1920, 120),
            makeTargetMode(1, 10, 1920, 1080),
            makeDesktopImageMode(1, 10, 1920, 1080),
            makeTargetMode(7, 70, 2560, 1440),
            makeDesktopImageMode(7, 70, 2560, 1440),
        };
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        CHECK(buildVirtualOnlyTopology(
            paths, modes,
            [](const DISPLAYCONFIG_PATH_INFO& p) { return p.sourceInfo.adapterId.LowPart == 7; },
            outPaths, outModes));
        CHECK(outPaths.size() == 1);
        CHECK(outModes.size() == 3);
        CHECK((outPaths[0].flags & DISPLAYCONFIG_PATH_ACTIVE) != 0);
        CHECK((outPaths[0].flags & DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE) != 0);
        CHECK(outPaths[0].sourceInfo.cloneGroupId == DISPLAYCONFIG_PATH_CLONE_GROUP_INVALID);
        CHECK(outPaths[0].sourceInfo.sourceModeInfoIdx == 0);
        CHECK(outPaths[0].targetInfo.targetModeInfoIdx == 1);
        CHECK(outPaths[0].targetInfo.desktopModeInfoIdx == 2);
        CHECK(outModes[0].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE);
        CHECK(outModes[0].sourceMode.position.x == 0);
        CHECK(outModes[0].sourceMode.position.y == 0);
        CHECK(outModes[1].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET);
        CHECK(outModes[1].adapterId.LowPart == 7);
        CHECK(outModes[2].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_DESKTOP_IMAGE);
        CHECK(outModes[2].desktopImageInfo.PathSourceSize.x == 2560);
        CHECK(outModes[2].desktopImageInfo.PathSourceSize.y == 1440);
    }

    {
        DISPLAYCONFIG_PATH_INFO virtPath{};
        virtPath.sourceInfo.adapterId.LowPart = 7;
        virtPath.sourceInfo.id = 0;
        virtPath.sourceInfo.cloneGroupId = 0;
        virtPath.sourceInfo.sourceModeInfoIdx = 0;
        virtPath.targetInfo.adapterId.LowPart = 7;
        virtPath.targetInfo.id = 1;
        virtPath.targetInfo.targetModeInfoIdx = 1;
        virtPath.targetInfo.desktopModeInfoIdx = DISPLAYCONFIG_PATH_DESKTOP_IMAGE_IDX_INVALID;
        virtPath.flags = DISPLAYCONFIG_PATH_ACTIVE | DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths = {virtPath};
        std::vector<DISPLAYCONFIG_MODE_INFO> modes = {
            makeSourceMode(7, 0, 1920, 1080, -1920, 120),
            makeTargetMode(7, 1, 1920, 1080),
        };
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        CHECK(buildVirtualOnlyTopology(
            paths, modes,
            [](const DISPLAYCONFIG_PATH_INFO& p) { return p.sourceInfo.adapterId.LowPart == 7; },
            outPaths, outModes));
        CHECK(outPaths.size() == 1);
        CHECK(outModes.size() == 2);
        CHECK(outPaths[0].sourceInfo.cloneGroupId == DISPLAYCONFIG_PATH_CLONE_GROUP_INVALID);
        CHECK(outPaths[0].targetInfo.desktopModeInfoIdx == DISPLAYCONFIG_PATH_DESKTOP_IMAGE_IDX_INVALID);
        CHECK(outModes[0].sourceMode.position.x == 0);
        CHECK(outModes[0].sourceMode.position.y == 0);
    }

    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths = {
            makePath(1, 0, 10, 0, 1),
        };
        std::vector<DISPLAYCONFIG_MODE_INFO> modes = {
            makeSourceMode(1, 0, 1920, 1080, 0, 0),
            makeTargetMode(1, 10, 1920, 1080),
        };
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        CHECK(!buildVirtualOnlyTopology(
            paths, modes,
            [](const DISPLAYCONFIG_PATH_INFO&) { return false; },
            outPaths, outModes));
        CHECK(outPaths.empty());
        CHECK(outModes.empty());
    }

    {
        std::vector<DISPLAYCONFIG_PATH_INFO> outPaths;
        std::vector<DISPLAYCONFIG_MODE_INFO> outModes;
        CHECK(!buildVirtualOnlyTopology(
            {}, {}, [](const DISPLAYCONFIG_PATH_INFO&) { return true; }, outPaths, outModes));
    }
}

static void testSnapshotSerialization() {
    TopologyData orig;
    orig.hadPhysical = true;
    orig.virtualWasPreexisting = false;
    orig.virtualModeAware = true;
    orig.paths.push_back(makePath(1, 0, 10, 0, 1));
    orig.paths.push_back(makePath(1, 1, 11, 2, 3));
    orig.modes.push_back(makeSourceMode(1, 0, 2560, 1440, 0, 0));
    orig.modes.push_back(makeTargetMode(1, 10, 2560, 1440));
    orig.modes.push_back(makeSourceMode(1, 1, 1920, 1080, 2560, 0));
    orig.modes.push_back(makeTargetMode(1, 11, 1920, 1080));

    const std::string encoded = serializeSnapshot(orig);
    CHECK(!encoded.empty());

    TopologyData decoded;
    CHECK(deserializeSnapshot(encoded, decoded));
    CHECK(decoded.hadPhysical == true);
    CHECK(decoded.virtualWasPreexisting == false);
    CHECK(decoded.virtualModeAware == true);
    CHECK(decoded.paths.size() == orig.paths.size());
    CHECK(decoded.modes.size() == orig.modes.size());
    CHECK(std::memcmp(decoded.paths.data(), orig.paths.data(),
                      orig.paths.size() * sizeof(DISPLAYCONFIG_PATH_INFO)) == 0);
    CHECK(std::memcmp(decoded.modes.data(), orig.modes.data(),
                      orig.modes.size() * sizeof(DISPLAYCONFIG_MODE_INFO)) == 0);

    TopologyData headless;
    headless.hadPhysical = false;
    headless.virtualWasPreexisting = true;
    headless.virtualModeAware = false;
    const std::string headlessEnc = serializeSnapshot(headless);
    TopologyData headlessDec;
    CHECK(deserializeSnapshot(headlessEnc, headlessDec));
    CHECK(headlessDec.hadPhysical == false);
    CHECK(headlessDec.virtualWasPreexisting == true);
    CHECK(headlessDec.virtualModeAware == false);
    CHECK(headlessDec.paths.empty());
    CHECK(headlessDec.modes.empty());

    CHECK(!deserializeSnapshot("", decoded));
    CHECK(!deserializeSnapshot(std::string_view(encoded).substr(0, 16), decoded));
    CHECK(!deserializeSnapshot(std::string_view(encoded).substr(0, encoded.size() - 1), decoded));

    {
        std::string extra = encoded;
        extra.push_back('\0');
        CHECK(!deserializeSnapshot(extra, decoded));
    }

    {
        std::string bad = encoded;
        bad[0] = 'X';
        CHECK(!deserializeSnapshot(bad, decoded));
    }

    {
        std::string bad = encoded;
        detail::SnapshotHeader hdr{};
        std::memcpy(&hdr, bad.data(), sizeof(hdr));
        hdr.version = 2;
        const auto* payload = reinterpret_cast<const uint8_t*>(bad.data()) + sizeof(hdr);
        hdr.checksum = detail::computeSnapshotChecksum(hdr, payload, bad.size() - sizeof(hdr));
        std::memcpy(bad.data(), &hdr, sizeof(hdr));
        CHECK(!deserializeSnapshot(bad, decoded));
    }

    {
        std::string bad = encoded;
        detail::SnapshotHeader hdr{};
        std::memcpy(&hdr, bad.data(), sizeof(hdr));
        hdr.pathStructSize += 4;
        const auto* payload = reinterpret_cast<const uint8_t*>(bad.data()) + sizeof(hdr);
        hdr.checksum = detail::computeSnapshotChecksum(hdr, payload, bad.size() - sizeof(hdr));
        std::memcpy(bad.data(), &hdr, sizeof(hdr));
        CHECK(!deserializeSnapshot(bad, decoded));
    }

    {
        std::string bad = encoded;
        detail::SnapshotHeader hdr{};
        std::memcpy(&hdr, bad.data(), sizeof(hdr));
        hdr.flags |= (1u << 5);
        const auto* payload = reinterpret_cast<const uint8_t*>(bad.data()) + sizeof(hdr);
        hdr.checksum = detail::computeSnapshotChecksum(hdr, payload, bad.size() - sizeof(hdr));
        std::memcpy(bad.data(), &hdr, sizeof(hdr));
        CHECK(!deserializeSnapshot(bad, decoded));
    }

    {
        std::string bad = encoded;
        bad[bad.size() - 5] ^= 0x01;
        CHECK(!deserializeSnapshot(bad, decoded));
    }
}

static void testPhysicalRestoreOutcome() {
    CHECK(shouldFinalizeRestore(PhysicalRestoreOutcome::Restored));
    CHECK(shouldFinalizeRestore(PhysicalRestoreOutcome::NoPhysicalMonitor));
    CHECK(!shouldFinalizeRestore(PhysicalRestoreOutcome::Failed));

    IsolationStateMachine sm;
    TopologyData snap;
    snap.hadPhysical = true;
    snap.paths.push_back(makePath(1, 0, 10, 0, 1));
    CHECK(sm.beginActivation(snap));

    CHECK(sm.beginRestore());
    sm.completeRestore(shouldFinalizeRestore(PhysicalRestoreOutcome::Failed));
    CHECK(sm.phase() == IsolationPhase::Active);
    CHECK(sm.hasSnapshot());

    CHECK(sm.beginRestore());
    sm.completeRestore(shouldFinalizeRestore(PhysicalRestoreOutcome::NoPhysicalMonitor));
    CHECK(sm.phase() == IsolationPhase::Inactive);
    CHECK(!sm.hasSnapshot());

    CHECK(sm.beginActivation(snap));
    CHECK(sm.beginRestore());
    sm.completeRestore(shouldFinalizeRestore(PhysicalRestoreOutcome::Restored));
    CHECK(sm.phase() == IsolationPhase::Inactive);
    CHECK(!sm.hasSnapshot());
}

static void testStateMachineTransitions() {
    {
        IsolationStateMachine sm;
        CHECK(sm.phase() == IsolationPhase::Inactive);
        CHECK(!sm.isIsolated());
        CHECK(!sm.hasSnapshot());
        CHECK(!sm.beginRestore());

        TopologyData firstSnap;
        firstSnap.hadPhysical = true;
        firstSnap.virtualWasPreexisting = false;
        firstSnap.paths.push_back(makePath(1, 0, 10, 0, 1));

        CHECK(sm.beginActivation(firstSnap));
        CHECK(sm.phase() == IsolationPhase::Active);
        CHECK(sm.isIsolated());
        CHECK(sm.hasSnapshot());
        CHECK(sm.shouldRestorePhysicalTopology());
        CHECK(sm.shouldRemoveVirtualOnRestore(true));
        CHECK(!sm.shouldRemoveVirtualOnRestore(false));

        TopologyData secondSnap;
        secondSnap.hadPhysical = false;
        secondSnap.virtualWasPreexisting = true;
        CHECK(sm.beginActivation(secondSnap));
        CHECK(sm.isIsolated());
        CHECK(sm.snapshot()->hadPhysical == true);
        CHECK(sm.snapshot()->virtualWasPreexisting == false);
        CHECK(sm.snapshot()->paths.size() == 1);

        CHECK(sm.beginRestore());
        CHECK(sm.phase() == IsolationPhase::Restoring);
        CHECK(!sm.isIsolated());
        CHECK(!sm.beginRestore());
        CHECK(!sm.beginActivation(secondSnap));

        sm.completeRestore(false);
        CHECK(sm.phase() == IsolationPhase::Active);
        CHECK(sm.isIsolated());
        CHECK(sm.hasSnapshot());

        CHECK(sm.beginRestore());
        sm.completeRestore(true);
        CHECK(sm.phase() == IsolationPhase::Inactive);
        CHECK(!sm.isIsolated());
        CHECK(!sm.hasSnapshot());

        CHECK(!sm.beginRestore());
    }

    {
        IsolationStateMachine sm;
        TopologyData snap;
        snap.hadPhysical = true;
        CHECK(sm.beginActivation(snap));
        sm.rollbackActivation();
        CHECK(sm.phase() == IsolationPhase::Inactive);
        CHECK(!sm.hasSnapshot());
        CHECK(!sm.isIsolated());
    }

    {
        IsolationStateMachine sm;
        TopologyData persisted;
        persisted.hadPhysical = true;
        persisted.virtualWasPreexisting = false;
        persisted.paths.push_back(makePath(3, 0, 30, 0, 1));

        CHECK(sm.loadPersistedSnapshot(persisted));
        CHECK(sm.phase() == IsolationPhase::Active);
        CHECK(sm.isIsolated());
        CHECK(sm.shouldRestorePhysicalTopology());
        CHECK(sm.shouldRemoveVirtualOnRestore(true));

        TopologyData other;
        other.hadPhysical = false;
        CHECK(!sm.loadPersistedSnapshot(other));
        CHECK(sm.snapshot()->hadPhysical == true);

        CHECK(sm.beginRestore());
        sm.completeRestore(true);
        CHECK(sm.phase() == IsolationPhase::Inactive);
    }

    {
        IsolationStateMachine sm;
        TopologyData headless;
        headless.hadPhysical = false;
        headless.virtualWasPreexisting = false;
        CHECK(sm.beginActivation(headless));
        CHECK(!sm.shouldRestorePhysicalTopology());
        CHECK(!sm.shouldRemoveVirtualOnRestore(false));
    }

    {
        IsolationStateMachine sm;
        TopologyData preVirt;
        preVirt.hadPhysical = true;
        preVirt.virtualWasPreexisting = true;
        CHECK(sm.beginActivation(preVirt));
        CHECK(sm.shouldRestorePhysicalTopology());
        CHECK(!sm.shouldRemoveVirtualOnRestore(true));
    }
}

int main() {
    testDriverGuard();
    testTargetVirtualSize();
    testBuildVirtualOnlyTopology();
    testSnapshotSerialization();
    testPhysicalRestoreOutcome();
    testStateMachineTransitions();
    std::printf("test_display_isolation: %d checks passed\n", g_checks);
    return 0;
}
