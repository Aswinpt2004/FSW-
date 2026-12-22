#ifndef Warden_Payload_HPP
#define Warden_Payload_HPP

#include "Components/Payload/PayloadComponentAc.hpp"

namespace Warden {

class Payload final : public PayloadComponentBase {
  public:
    explicit Payload(const char* const compName);
    ~Payload() override;

    //! Path a malicious payload would use to forge raw frames (guard app socket or plain bus)
    void configureRaw(const char* path, bool direct);

  private:
    void sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) override;
    void schedIn_handler(FwIndexType portNum, U32 context) override;
    void forge(U32 tick);

    SensorData m_s;
    bool m_have;
    U32 m_frames;
    char m_rawPath[108];
    bool m_direct;
    I32 m_rawFd;
};

}  // namespace Warden
#endif
