// ======================================================================
// \title  GuardLink.cpp
// ======================================================================
#include "Components/GuardLink/GuardLink.hpp"

#include <warden/wire.h>

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace Warden {

namespace {
const char* const PORT_TAGS[4] = {"adcs", "power", "thermal", "payload"};
constexpr U32 MAX_DRAIN = 64U;
constexpr U32 RETRY_TICKS = 5U;
}  // namespace

GuardLink::GuardLink(const char* const compName)
    : GuardLinkComponentBase(compName),
      m_direct(false),
      m_path{},
      m_dlPath{},
      m_tag{},
      m_fd(-1),
      m_dlFd(-1),
      m_tick(0U),
      m_seq(0U),
      m_ref(0U),
      m_rejected(0U),
      m_retryCountdown(0U),
      m_lostReported(false) {}

GuardLink::~GuardLink() {
    if (this->m_fd >= 0) {
        (void)::close(this->m_fd);
    }
    if (this->m_dlFd >= 0) {
        (void)::close(this->m_dlFd);
    }
}

void GuardLink::configure(bool direct, const char* guardPath, const char* downlinkPath, const char* tag) {
    this->m_direct = direct;
    (void)std::strncpy(this->m_path, guardPath, sizeof(this->m_path) - 1U);
    (void)std::strncpy(this->m_dlPath, downlinkPath, sizeof(this->m_dlPath) - 1U);
    (void)std::strncpy(this->m_tag, tag, sizeof(this->m_tag) - 1U);
}

void GuardLink::fillHeader(void* hdr, U8 type, U16 len, U16 flags) {
    wd_hdr_t h;
    h.magic = WD_MAGIC;
    h.version = WD_VERSION;
    h.type = type;
    h.length = len;
    h.flags = flags;
    h.seq = ++this->m_seq;
    h.tick = this->m_tick;
    std::memcpy(hdr, &h, sizeof(h));
}

I32 GuardLink::connectTo(const char* path, U8 role) {
    const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0) {
        return -1;
    }
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 50000;  // bounded send: a stalled peer cannot block the control tick forever
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    (void)std::strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1U);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        (void)::close(fd);
        return -1;
    }
    wd_hello_t hello;
    std::memset(&hello, 0, sizeof(hello));
    this->fillHeader(&hello, WD_T_HELLO, static_cast<U16>(sizeof(hello)), 0U);
    (void)std::strncpy(hello.tag, this->m_tag, WD_TAG_LEN);
    hello.role = role;
    if (::send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) != static_cast<ssize_t>(sizeof(hello))) {
        (void)::close(fd);
        return -1;
    }
    return fd;
}

bool GuardLink::ensureConnected() {
    if (this->m_fd >= 0) {
        return true;
    }
    if (this->m_retryCountdown > 0U) {
        this->m_retryCountdown--;
        return false;
    }
    this->m_fd = this->connectTo(this->m_path, this->m_direct ? static_cast<U8>(WD_R_BUS_CLIENT)
                                                              : static_cast<U8>(WD_R_APP));
    if (this->m_fd < 0) {
        this->m_retryCountdown = RETRY_TICKS;
        return false;
    }
    this->m_lostReported = false;
    if (!this->m_direct && this->m_dlFd < 0 && this->m_dlPath[0] != '\0') {
        this->m_dlFd = this->connectTo(this->m_dlPath, static_cast<U8>(WD_R_APP));
    }
    return true;
}

bool GuardLink::sendFrame(const void* frame, size_t len) {
    if (!this->ensureConnected()) {
        return false;  // fail closed: no path to actuators without the guard
    }
    const ssize_t n = ::send(this->m_fd, frame, len, MSG_NOSIGNAL);
    if (n != static_cast<ssize_t>(len)) {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return false;  // backpressure from the guard: drop this request
        }
        (void)::close(this->m_fd);
        this->m_fd = -1;
        if (!this->m_lostReported) {
            this->log_WARNING_HI_GuardLost();
            this->m_lostReported = true;
        }
        return false;
    }
    return true;
}

U32 GuardLink::actIn_handler(FwIndexType portNum, U16 cmd, F32 a0, F32 a1, F32 a2, F32 a3, U16 flags) {
    FW_ASSERT(portNum >= 0 && portNum < 4, static_cast<FwAssertArgType>(portNum));
    wd_act_req_t r;
    std::memset(&r, 0, sizeof(r));
    this->fillHeader(&r, WD_T_ACT_REQ, static_cast<U16>(sizeof(r)), flags);
    r.cmd = cmd;
    (void)std::strncpy(r.tag, PORT_TAGS[portNum], WD_TAG_LEN);
    r.args[0] = a0;
    r.args[1] = a1;
    r.args[2] = a2;
    r.args[3] = a3;
    r.ref = ++this->m_ref;
    (void)this->sendFrame(&r, sizeof(r));
    return r.ref;
}

void GuardLink::sensorsIn_handler(FwIndexType portNum, const Warden::SensorData& data) {
    (void)portNum;
    this->m_tick = data.get_tick();
}

void GuardLink::drainReplies() {
    if (this->m_fd < 0) {
        return;
    }
    U8 buf[WD_MAX_FRAME];
    for (U32 i = 0U; i < MAX_DRAIN; i++) {
        const ssize_t n = ::recv(this->m_fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0) {
            if (n == 0) {
                (void)::close(this->m_fd);
                this->m_fd = -1;
            }
            return;
        }
        if (static_cast<size_t>(n) < sizeof(wd_hdr_t)) {
            continue;
        }
        wd_hdr_t h;
        std::memcpy(&h, buf, sizeof(h));
        if (h.magic != WD_MAGIC || h.length != static_cast<U16>(n)) {
            continue;
        }
        if (h.type == WD_T_VERDICT && h.length == sizeof(wd_verdict_t)) {
            wd_verdict_t v;
            std::memcpy(&v, buf, sizeof(v));
            if (v.verdict == WD_V_ARMED) {
                this->log_ACTIVITY_HI_Armed(v.cmd, v.nonce);
            } else if (v.verdict != WD_V_ALLOW && v.verdict != WD_V_EXECUTED) {
                this->tlmWrite_Rejected(++this->m_rejected);
                this->log_WARNING_LO_VerdictNotAllow(v.cmd, v.verdict, v.rule);
            }
        } else if (h.type == WD_T_STATUS && h.length == sizeof(wd_status_t)) {
            wd_status_t s;
            std::memcpy(&s, buf, sizeof(s));
            this->tlmWrite_GuardModeTlm(static_cast<GuardMode::T>(s.mode));
            this->tlmWrite_Violations(s.violations);
            this->tlmWrite_ArmedNonce(s.armed_nonce);
            this->tlmWrite_AuditSeq(s.audit_seq);
            // relay the (MAC-protected) status to the radio downlink model
            if (this->m_dlFd >= 0) {
                (void)::send(this->m_dlFd, buf, static_cast<size_t>(n), MSG_NOSIGNAL | MSG_DONTWAIT);
            }
        }
    }
}

void GuardLink::schedIn_handler(FwIndexType portNum, U32 context) {
    (void)portNum;
    (void)context;
    wd_end_tick_t e;
    std::memset(&e, 0, sizeof(e));
    this->fillHeader(&e, WD_T_END_TICK, static_cast<U16>(sizeof(e)), 0U);
    (void)std::strncpy(e.tag, this->m_tag, WD_TAG_LEN);
    (void)this->sendFrame(&e, sizeof(e));
    this->drainReplies();
    if (this->m_direct) {
        this->tlmWrite_GuardModeTlm(GuardMode::DIRECT);
    } else if (this->m_fd < 0) {
        this->tlmWrite_GuardModeTlm(GuardMode::DISCONNECTED);
    }
}

void GuardLink::GUARD_DIRECTIVE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, U32 counter, U8 directive, U32 arg,
                                           U64 macHi, U64 macLo) {
    if (this->m_direct) {
        this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::INVALID_OPCODE);
        return;
    }
    wd_directive_t d;
    std::memset(&d, 0, sizeof(d));
    this->fillHeader(&d, WD_T_DIRECTIVE, static_cast<U16>(sizeof(d)), 0U);
    d.counter = counter;
    d.directive = directive;
    d.arg = arg;
    for (U32 i = 0U; i < 8U; i++) {
        d.mac[i] = static_cast<U8>((macHi >> (56U - 8U * i)) & 0xFFU);
        d.mac[8U + i] = static_cast<U8>((macLo >> (56U - 8U * i)) & 0xFFU);
    }
    const bool ok = this->sendFrame(&d, sizeof(d));
    this->cmdResponse_out(opCode, cmdSeq, ok ? Fw::CmdResponse::OK : Fw::CmdResponse::EXECUTION_ERROR);
}

void GuardLink::CORE_REBOOT_cmdHandler(FwOpcodeType opCode, U32 cmdSeq) {
    this->log_WARNING_HI_Rebooting();
    this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::OK);
    // The supervisor restarts the process; recovery verification runs before restart (WARDEN mode).
    std::_Exit(3);
}

}  // namespace Warden
