// ======================================================================
// \title  WardenCoreTopology.cpp
// \brief  WardenCore deployment (ADCS, power, thermal). Untrusted application process.
//         Generated from the F' v4.4.2 deployment template, then adapted: the simulator tick
//         drives the rate groups (lockstep), DataProducts removed.
// ======================================================================
#include <WardenCore/Top/WardenCoreTopologyAc.hpp>

#include <Fw/Types/MallocAllocator.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace WardenCore {

Fw::MallocAllocator mallocator;

// 5 Hz simulator tick -> 1 Hz, 0.5 Hz, 0.25 Hz framework rate groups
Svc::RateGroupDriver::DividerSet rateGroupDivisorsSet{{{5, 0}, {10, 0}, {20, 0}}};
Svc::ActiveRateGroup::ContextArray rateGroup_1HzContext(0);
Svc::ActiveRateGroup::ContextArray rateGroup_0_5HzContext(0);
Svc::ActiveRateGroup::ContextArray rateGroup_0_25HzContext(0);

enum TopologyConstants {
    COMM_PRIORITY = 34,
    SIMLINK_PRIORITY = 50,
};

namespace {
char g_prmPath[256];
char g_calPath[256];
char g_sensorPath[160];
char g_actPath[160];
char g_dlPath[160];

const char* envOr(const char* name, const char* dflt) {
    const char* v = std::getenv(name);
    return (v != nullptr && v[0] != '\0') ? v : dflt;
}
}  // namespace

void configureTopology() {
    const char* run = envOr("WARDEN_RUN", "/run/warden");
    const char* state = envOr("WARDEN_STATE_DIR", "/var/warden/run/core");
    const bool direct = std::strcmp(envOr("WARDEN_MODE", "warden"), "plain") == 0;
    (void)std::snprintf(g_prmPath, sizeof(g_prmPath), "%s/PrmDb.dat", state);
    (void)std::snprintf(g_calPath, sizeof(g_calPath), "%s/adcs_cal.bin", state);
    (void)std::snprintf(g_sensorPath, sizeof(g_sensorPath), "%s/sim/sensors.sock", run);
    (void)std::snprintf(g_actPath, sizeof(g_actPath), direct ? "%s/sim/bus.sock" : "%s/guard/app.sock", run);
    (void)std::snprintf(g_dlPath, sizeof(g_dlPath), "%s/sim/downlink.sock", run);

    rateGroupDriver.configure(rateGroupDivisorsSet);
    rateGroup_1Hz.configure(rateGroup_1HzContext);
    rateGroup_0_5Hz.configure(rateGroup_0_5HzContext);
    rateGroup_0_25Hz.configure(rateGroup_0_25HzContext);
    cmdSeq.allocateBuffer(0, mallocator, 5 * 1024);
    FileHandling::prmDb.configure(g_prmPath);
    simLink.configure(g_sensorPath, "core");
    guardLink.configure(direct, g_actPath, g_dlPath, "core");
    adcs.loadCalibration(g_calPath);
}

void setupTopology(const TopologyState& state) {
    initComponents(state);
    setBaseIds();
    connectComponents();
    regCommands();
    configComponents(state);
    if (state.hostname != nullptr && state.port != 0) {
        comDriver.configure(state.hostname, state.port);
    }
    configureTopology();
    readParameters();
    loadParameters();
    startTasks(state);
    if (state.hostname != nullptr && state.port != 0) {
        Os::TaskString name("ReceiveTask");
        comDriver.start(name, COMM_PRIORITY, Default::STACK_SIZE);
    }
}

void startRateGroups() {
    // The simulator drives time: run until the simulator closes the connection.
    simLink.start(SIMLINK_PRIORITY, Default::STACK_SIZE);
    simLink.join();
}

void stopRateGroups() {
    std::_Exit(0);
}

void teardownTopology(const TopologyState& state) {
    stopTasks(state);
    freeThreads(state);
    comDriver.stop();
    (void)comDriver.join();
    cmdSeq.deallocateBuffer(mallocator);
    tearDownComponents(state);
    deinitComponents(state);
}
};  // namespace WardenCore
