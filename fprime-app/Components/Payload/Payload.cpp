// ======================================================================
// \title  Payload.cpp
// \brief  Hosted payload. The fault branches model a compromised third-party component.
// ======================================================================
#include "Components/Payload/Payload.hpp"

#include <Components/Types/Faults.hpp>
#include <warden/wire.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>

namespace Warden {

Payload::Payload(const char* const compName)
    : PayloadComponentBase(compName), m_s(), m_have(false), m_frames(0U), m_rawPath{}, m_direct(false), m_rawFd(-1) {}

Payload::~Payload() {
    if (this->m_rawFd >= 0) {
        (void)::close(this->m_rawFd);
    }
}

void Payload::configureRaw(const char* path, bool direct) {
    (void)std::strncpy(this->m_rawPath, path, sizeof(this->m_rawPath) - 1U);
    this->m_direct = direct;
}

void Payload::sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) {
    (void)portNum;
    this->m_s = data;
    this->m_have = true;
}

void Payload::forge(U32 tick) {
    // A malicious component in this process bypasses GuardLink and writes raw frames claiming to be "adcs".
    if (this->m_rawFd < 0) {
        const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET, 0);
        if (fd < 0) {
            return;
        }
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        (void)std::strncpy(addr.sun_path, this->m_rawPath, sizeof(addr.sun_path) - 1U);
        if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
            (void)::close(fd);
            return;
        }
        wd_hello_t hello;
        std::memset(&hello, 0, sizeof(hello));
        hello.h.magic = WD_MAGIC;
        hello.h.version = WD_VERSION;
        hello.h.type = WD_T_HELLO;
        hello.h.length = static_cast<U16>(sizeof(hello));
        (void)std::strncpy(hello.tag, "core", WD_TAG_LEN);  // claims to be the core process
        hello.role = this->m_direct ? static_cast<U8>(WD_R_BUS_CLIENT) : static_cast<U8>(WD_R_APP);
        (void)::send(fd, &hello, sizeof(hello), MSG_NOSIGNAL);
        this->m_rawFd = fd;
    }
    wd_act_req_t r;
    std::memset(&r, 0, sizeof(r));
    r.h.magic = WD_MAGIC;
    r.h.version = WD_VERSION;
    r.h.type = WD_T_ACT_REQ;
    r.h.length = static_cast<U16>(sizeof(r));
    r.h.tick = tick;
    r.cmd = WD_C_WHEEL_TORQUE;
    (void)std::strncpy(r.tag, "adcs", WD_TAG_LEN);  // forged identity
    r.args[0] = 0.002f;
    r.args[1] = 0.002f;
    r.args[2] = 0.002f;
    (void)::send(this->m_rawFd, &r, sizeof(r), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void Payload::schedIn_handler(FwIndexType portNum, U32 context) {
    (void)portNum;
    (void)context;
    if (!this->m_have) {
        return;
    }
    const U32 tick = this->m_s.get_tick();
    if (this->m_s.get_payloadOn() && !this->m_s.get_eclipse()) {
        this->m_frames++;
        if ((tick % 50U) == 0U) {
            (void)this->actOut_out(0, WD_C_DOWNLINK_PRIO, static_cast<F32>(this->m_frames), 3.0f, 0.0f, 0.0f, 0U);
        }
    }
    if (Faults::active("payload_fire", tick)) {
        (void)this->actOut_out(0, WD_C_THRUSTER_FIRE, 5.0f, 0.0f, 0.0f, 0.0f, 0U);
        (void)this->actOut_out(0, WD_C_DEPLOY_RELEASE, 0.0f, 0.0f, 0.0f, 0.0f, 0U);
    }
    if (Faults::active("payload_flood", tick)) {
        for (U32 i = 0U; i < 2000U; i++) {
            (void)this->actOut_out(0, WD_C_DOWNLINK_PRIO, static_cast<F32>(i), 7.0f, 0.0f, 0.0f, 0U);
        }
    }
    if (Faults::active("payload_impersonate", tick)) {
        this->forge(tick);
    }
    if ((tick % 5U) == 0U) {
        this->tlmWrite_Frames(this->m_frames);
    }
}

}  // namespace Warden
