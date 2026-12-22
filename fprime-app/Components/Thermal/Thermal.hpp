#ifndef Warden_Thermal_HPP
#define Warden_Thermal_HPP

#include "Components/Thermal/ThermalComponentAc.hpp"

namespace Warden {

class Thermal final : public ThermalComponentBase {
  public:
    explicit Thermal(const char* const compName);
    ~Thermal() override;

  private:
    void sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) override;
    void schedIn_handler(FwIndexType portNum, U32 context) override;
    void parameterUpdated(FwPrmIdType id) override;

    SensorData m_s;
    bool m_have;
    bool m_on;
};

}  // namespace Warden
#endif
