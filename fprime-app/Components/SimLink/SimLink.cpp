// ======================================================================
// \title  SimLink.cpp
// \brief  Simulator bridge implementation (Unix SOCK_SEQPACKET, fixed frames from warden/wire.h)
// ======================================================================
#include "Components/SimLink/SimLink.hpp"

#include <Os/RawTime.hpp>
#include <warden/wire.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

namespace Warden {

namespace {
constexpr U32 CONNECT_ATTEMPTS = 600U;  // 60 s at 100 ms
}

SimLink::SimLink(const char* const compName)
    : SimLinkComponentBase(compName), m_path{}, m_tag{}, m_fd(-1), m_uplinks(0U), m_bad(0U) {}

SimLink::~SimLink() {
    if (this->m_fd >= 0) {
        (void)::close(this->m_fd);
    }
}

void SimLink::configure(const char* sockPath, const char* tag) {
    (void)std::strncpy(this->m_path, sockPath, sizeof(this->m_path) - 1U);
    (void)std::strncpy(this->m_tag, tag, sizeof(this->m_tag) - 1U);
}

void SimLink::start(FwTaskPriorityType priority, FwSizeType stackSize) {
    Os::TaskString name("SimLinkRx");
    Os::Task::Arguments args(name, SimLink::taskEntry, this, priority, stackSize);
    const Os::Task::Status stat = this->m_task.start(args);
    FW_ASSERT(stat == Os::Task::OP_OK, static_cast<FwAssertArgType>(stat));
}

void SimLink::join() {
    (void)this->m_task.join();
}

void SimLink::taskEntry(void* ptr) {
    FW_ASSERT(ptr != nullptr);
    static_cast<SimLink*>(ptr)->run();
}

bool SimLink::connectSim() {
    for (U32 attempt = 0U; attempt < CONNECT_ATTEMPTS; attempt++) {
        const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET, 0);
        if (fd < 0) {
            return false;
        }
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        (void)std::strncpy(addr.sun_path, this->m_path, sizeof(addr.sun_path) - 1U);
        if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
            wd_hello_t hello;
            std::memset(&hello, 0, sizeof(hello));
            hello.h.magic = WD_MAGIC;
            hello.h.version = WD_VERSION;
            hello.h.type = WD_T_HELLO;
            hello.h.length = static_cast<U16>(sizeof(hello));
            (void)std::strncpy(hello.tag, this->m_tag, WD_TAG_LEN);
            hello.role = WD_R_SENSOR_SUB;
            if (::send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(hello))) {
                this->m_fd = fd;
                Fw::LogStringArg tagArg(this->m_tag);
                this->log_ACTIVITY_HI_SimConnected(tagArg);
                return true;
            }
        }
        (void)::close(fd);
        (void)::usleep(100000U);
    }
    return false;
}

void SimLink::run() {
    if (!this->connectSim()) {
        return;
    }
    U8 buf[WD_MAX_FRAME];
    // Bounded by the simulator run length: the loop ends when the simulator closes the socket.
    for (;;) {
        const ssize_t n = ::recv(this->m_fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) {
                continue;
            }
            this->log_WARNING_HI_SimLost();
            break;
        }
        if (static_cast<size_t>(n) < sizeof(wd_hdr_t)) {
            this->tlmWrite_BadFrames(++this->m_bad);
            continue;
        }
        wd_hdr_t h;
        std::memcpy(&h, buf, sizeof(h));
        if (h.magic != WD_MAGIC || h.version != WD_VERSION || h.length != static_cast<U16>(n)) {
            this->tlmWrite_BadFrames(++this->m_bad);
            continue;
        }
        if (h.type == WD_T_SENSOR && h.length == sizeof(wd_sensor_t)) {
            this->handleSensor(buf, h.tick);
        } else if (h.type == WD_T_UPLINK && h.length == sizeof(wd_uplink_t)) {
            this->handleUplink(buf, static_cast<FwSizeType>(n));
        } else {
            this->tlmWrite_BadFrames(++this->m_bad);
        }
    }
    (void)::close(this->m_fd);
    this->m_fd = -1;
}

void SimLink::handleSensor(const U8* buf, U32 tick) {
    wd_sensor_t s;
    std::memcpy(&s, buf, sizeof(s));
    SensorData d;
    d.set_tick(tick);
    d.set_t(s.t_sim);
    d.set_gyro(Vec3({s.gyro[0], s.gyro[1], s.gyro[2]}));
    d.set_mag(Vec3({s.mag[0], s.mag[1], s.mag[2]}));
    d.set_sun(Vec3({s.sun[0], s.sun[1], s.sun[2]}));
    d.set_wheelSpeed(Vec3({s.wheel_speed[0], s.wheel_speed[1], s.wheel_speed[2]}));
    d.set_soc(s.soc);
    d.set_battTemp(s.batt_temp);
    d.set_sunValid(s.sun_valid != 0U);
    d.set_eclipse(s.eclipse != 0U);
    d.set_payloadOn(s.payload_on != 0U);
    for (FwIndexType i = 0; i < this->getNum_sensorsOut_OutputPorts(); i++) {
        if (this->isConnected_sensorsOut_OutputPort(i)) {
            this->sensorsOut_out(i, d);
        }
    }
    for (FwIndexType i = 0; i < this->getNum_ctrlOut_OutputPorts(); i++) {
        if (this->isConnected_ctrlOut_OutputPort(i)) {
            this->ctrlOut_out(i, tick);
        }
    }
    if (this->isConnected_cycleOut_OutputPort(0)) {
        Os::RawTime now;
        (void)now.now();
        this->cycleOut_out(0, now);
    }
    if ((tick % 5U) == 0U) {
        this->tlmWrite_Tick(tick);
    }
}

void SimLink::handleUplink(const U8* buf, FwSizeType len) {
    wd_uplink_t u;
    std::memcpy(&u, buf, sizeof(u));
    (void)len;
    if (u.len == 0U || u.len > WD_UPLINK_MAX || !this->isConnected_cmdOut_OutputPort(0)) {
        this->tlmWrite_BadFrames(++this->m_bad);
        return;
    }
    Fw::ComBuffer com;
    if (com.setBuff(u.data, u.len) != Fw::FW_SERIALIZE_OK) {
        this->tlmWrite_BadFrames(++this->m_bad);
        return;
    }
    this->cmdOut_out(0, com, 0U);
    this->tlmWrite_UplinkCount(++this->m_uplinks);
}

void SimLink::cmdResponseIn_handler(FwIndexType portNum, FwOpcodeType opCode, U32 cmdSeq,
                                    const Fw::CmdResponse& response) {
    (void)portNum;
    (void)opCode;
    (void)cmdSeq;
    (void)response;
}

}  // namespace Warden
