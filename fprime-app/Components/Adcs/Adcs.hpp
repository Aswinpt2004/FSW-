// ======================================================================
// \title  Adcs.hpp
// ======================================================================
#ifndef Warden_Adcs_HPP
#define Warden_Adcs_HPP

#include "Components/Adcs/AdcsComponentAc.hpp"

namespace Warden {

class Adcs final : public AdcsComponentBase {
  public:
    explicit Adcs(const char* const compName);
    ~Adcs() override;

    //! Load the persistent gyro calibration file (persistent state, see recovery manifest)
    void loadCalibration(const char* path);

  private:
    void sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) override;
    void schedIn_handler(FwIndexType portNum, U32 context) override;
    void ADCS_SET_MODE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, const Warden::AdcsMode& mode) override;
    void ADCS_THRUSTER_FIRE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, F32 seconds) override;
    void ADCS_DEPLOY_cmdHandler(FwOpcodeType opCode, U32 cmdSeq) override;
    void parameterUpdated(FwPrmIdType id) override;

    void applyFaults(U32 tick);
    void setMode(AdcsMode mode);

    SensorData m_s;
    bool m_haveSensors;
    AdcsMode m_mode;
    U32 m_calmTicks;
    bool m_desatActive;
    F32 m_bias[3];
    bool m_hogStarted;
};

}  // namespace Warden
#endif
