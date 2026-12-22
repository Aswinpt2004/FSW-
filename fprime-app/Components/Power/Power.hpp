#ifndef Warden_Power_HPP
#define Warden_Power_HPP

#include "Components/Power/PowerComponentAc.hpp"

namespace Warden {

class Power final : public PowerComponentBase {
  public:
    explicit Power(const char* const compName);
    ~Power() override;

  private:
    void sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) override;
    void schedIn_handler(FwIndexType portNum, U32 context) override;
    void parameterUpdated(FwPrmIdType id) override;

    SensorData m_s;
    bool m_have;
    bool m_payloadOn;
};

}  // namespace Warden
#endif
