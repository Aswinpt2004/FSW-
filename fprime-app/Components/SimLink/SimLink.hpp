// ======================================================================
// \title  SimLink.hpp
// \brief  Simulator bridge: sensors in, lockstep control-chain driver, uplink relay.
// ======================================================================
#ifndef Warden_SimLink_HPP
#define Warden_SimLink_HPP

#include <Os/Task.hpp>
#include "Components/SimLink/SimLinkComponentAc.hpp"

namespace Warden {

class SimLink final : public SimLinkComponentBase {
  public:
    explicit SimLink(const char* const compName);
    ~SimLink() override;

    //! Configure socket path and identity tag (process-level), before start()
    void configure(const char* sockPath, const char* tag);

    //! Start the receive thread
    void start(FwTaskPriorityType priority, FwSizeType stackSize);

    //! Block until the simulator connection closes (end of run)
    void join();

  private:
    void cmdResponseIn_handler(FwIndexType portNum, FwOpcodeType opCode, U32 cmdSeq,
                               const Fw::CmdResponse& response) override;

    static void taskEntry(void* ptr);
    void run();
    bool connectSim();
    void handleSensor(const U8* buf, U32 tick);
    void handleUplink(const U8* buf, FwSizeType len);

    Os::Task m_task;
    char m_path[108];
    char m_tag[16];
    I32 m_fd;
    U32 m_uplinks;
    U32 m_bad;
};

}  // namespace Warden
#endif
