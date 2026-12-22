// ======================================================================
// \title  GuardLink.hpp
// \brief  Application-side client of the WARDEN guard (or the plain bus in baseline mode)
// ======================================================================
#ifndef Warden_GuardLink_HPP
#define Warden_GuardLink_HPP

#include "Components/GuardLink/GuardLinkComponentAc.hpp"

namespace Warden {

class GuardLink final : public GuardLinkComponentBase {
  public:
    explicit GuardLink(const char* const compName);
    ~GuardLink() override;

    //! guardPath: guard app socket (WARDEN) or bus socket (plain); downlinkPath: radio model socket
    void configure(bool direct, const char* guardPath, const char* downlinkPath, const char* tag);

  private:
    U32 actIn_handler(FwIndexType portNum, U16 cmd, F32 a0, F32 a1, F32 a2, F32 a3, U16 flags) override;
    void sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) override;
    void schedIn_handler(FwIndexType portNum, U32 context) override;
    void GUARD_DIRECTIVE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, U32 counter, U8 directive, U32 arg, U64 macHi,
                                    U64 macLo) override;
    void CORE_REBOOT_cmdHandler(FwOpcodeType opCode, U32 cmdSeq) override;

    bool ensureConnected();
    I32 connectTo(const char* path, U8 role);
    bool sendFrame(const void* frame, size_t len);
    void drainReplies();
    void fillHeader(void* hdr, U8 type, U16 len, U16 flags);

    bool m_direct;
    char m_path[108];
    char m_dlPath[108];
    char m_tag[16];
    I32 m_fd;
    I32 m_dlFd;
    U32 m_tick;
    U32 m_seq;
    U32 m_ref;
    U32 m_rejected;
    U32 m_retryCountdown;
    bool m_lostReported;
};

}  // namespace Warden
#endif
