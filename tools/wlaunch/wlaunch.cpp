// wlaunch: trusted sandbox launcher (plays the role of the partition manager / init).
// Order: join cgroup -> pin CPUs -> drop to user/groups -> no_new_privs -> seccomp -> exec.
// Usage: wlaunch [--cgroup DIR] [--cpus 0,1] [--user NAME] [--groups g1,g2] [--seccomp app|trusted|none]
//                [--rlimit-nofile N] -- /path/prog args...
// Requirement trace: REQ-ISO-001..005.
#include <grp.h>
#include <pwd.h>
#include <sched.h>
#include <seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

[[noreturn]] void die(const char* what) {
    std::fprintf(stderr, "wlaunch: %s: %s\n", what, std::strerror(errno));
    std::exit(126);
}

bool joinCgroup(const char* dir) {
    char path[512];
    if (std::snprintf(path, sizeof(path), "%s/cgroup.procs", dir) >= static_cast<int>(sizeof(path))) {
        return false;
    }
    FILE* f = std::fopen(path, "w");
    if (f == nullptr) {
        return false;
    }
    const int ok = std::fprintf(f, "%d\n", static_cast<int>(getpid()));
    return (std::fclose(f) == 0) && (ok > 0);
}

bool pinCpus(const char* list) {
    cpu_set_t set;
    CPU_ZERO(&set);
    const char* p = list;
    for (int guard = 0; guard < 256 && *p != '\0'; guard++) {
        char* end = nullptr;
        const long c = std::strtol(p, &end, 10);
        if (end == p || c < 0 || c >= CPU_SETSIZE) {
            return false;
        }
        CPU_SET(static_cast<size_t>(c), &set);
        p = (*end == ',') ? end + 1 : end;
    }
    return sched_setaffinity(0, sizeof(set), &set) == 0;
}

bool dropTo(const char* user, const char* groups) {
    struct passwd* pw = getpwnam(user);
    if (pw == nullptr) {
        return false;
    }
    gid_t gl[16];
    int n = 0;
    gl[n++] = pw->pw_gid;
    if (groups != nullptr) {
        char buf[256];
        (void)std::snprintf(buf, sizeof(buf), "%s", groups);
        char* save = nullptr;
        for (char* tok = strtok_r(buf, ",", &save); tok != nullptr && n < 16; tok = strtok_r(nullptr, ",", &save)) {
            const struct group* g = getgrnam(tok);
            if (g == nullptr) {
                return false;
            }
            gl[n++] = g->gr_gid;
        }
    }
    if (setgroups(static_cast<size_t>(n), gl) != 0) return false;
    if (setresgid(pw->pw_gid, pw->pw_gid, pw->pw_gid) != 0) return false;
    if (setresuid(pw->pw_uid, pw->pw_uid, pw->pw_uid) != 0) return false;
    // verify the drop is irreversible
    if (setuid(0) == 0) return false;
    return true;
}

// Deny-list: syscalls an application never needs and that could be used to escape or tamper.
const int DENY_COMMON[] = {
    SCMP_SYS(ptrace), SCMP_SYS(process_vm_readv), SCMP_SYS(process_vm_writev), SCMP_SYS(mount),
    SCMP_SYS(umount2), SCMP_SYS(pivot_root), SCMP_SYS(chroot), SCMP_SYS(bpf), SCMP_SYS(perf_event_open),
    SCMP_SYS(kexec_load), SCMP_SYS(kexec_file_load), SCMP_SYS(init_module), SCMP_SYS(finit_module),
    SCMP_SYS(delete_module), SCMP_SYS(setuid), SCMP_SYS(setgid), SCMP_SYS(setreuid), SCMP_SYS(setregid),
    SCMP_SYS(setresuid), SCMP_SYS(setresgid), SCMP_SYS(setgroups), SCMP_SYS(capset), SCMP_SYS(unshare),
    SCMP_SYS(setns), SCMP_SYS(keyctl), SCMP_SYS(add_key), SCMP_SYS(request_key), SCMP_SYS(reboot),
    SCMP_SYS(swapon), SCMP_SYS(swapoff), SCMP_SYS(iopl), SCMP_SYS(ioperm), SCMP_SYS(open_by_handle_at),
    SCMP_SYS(name_to_handle_at), SCMP_SYS(userfaultfd), SCMP_SYS(personality), SCMP_SYS(acct),
    SCMP_SYS(settimeofday), SCMP_SYS(clock_settime), SCMP_SYS(clock_adjtime), SCMP_SYS(adjtimex),
    SCMP_SYS(sethostname), SCMP_SYS(setdomainname), SCMP_SYS(mknod), SCMP_SYS(mknodat),
};

bool applySeccomp(const char* profile) {
    if (std::strcmp(profile, "none") == 0) {
        return true;
    }
    scmp_filter_ctx ctx = seccomp_init(SCMP_ACT_ALLOW);
    if (ctx == nullptr) {
        return false;
    }
    bool ok = true;
    for (const int sc : DENY_COMMON) {
        ok = ok && (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), sc, 0) == 0);
    }
    // No raw/packet/netlink sockets for anyone; applications get Unix and loopback TCP (GDS link) only.
    ok = ok && (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                                 SCMP_A0(SCMP_CMP_EQ, 17 /* AF_PACKET */)) == 0);
    ok = ok && (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                                 SCMP_A0(SCMP_CMP_EQ, 16 /* AF_NETLINK */)) == 0);
    if (std::strcmp(profile, "trusted") == 0) {
        // trusted processes additionally may not create inet sockets at all
        ok = ok && (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                                     SCMP_A0(SCMP_CMP_EQ, 2 /* AF_INET */)) == 0);
        ok = ok && (seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1,
                                     SCMP_A0(SCMP_CMP_EQ, 10 /* AF_INET6 */)) == 0);
    }
    ok = ok && (seccomp_load(ctx) == 0);
    seccomp_release(ctx);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    const char* cg = nullptr;
    const char* cpus = nullptr;
    const char* user = nullptr;
    const char* groups = nullptr;
    const char* profile = "app";
    long nofile = 256;
    int i = 1;
    for (; i < argc; i++) {
        if (std::strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (i + 1 >= argc) {
            std::fprintf(stderr, "wlaunch: missing value for %s\n", argv[i]);
            return 2;
        }
        if (std::strcmp(argv[i], "--cgroup") == 0) cg = argv[++i];
        else if (std::strcmp(argv[i], "--cpus") == 0) cpus = argv[++i];
        else if (std::strcmp(argv[i], "--user") == 0) user = argv[++i];
        else if (std::strcmp(argv[i], "--groups") == 0) groups = argv[++i];
        else if (std::strcmp(argv[i], "--seccomp") == 0) profile = argv[++i];
        else if (std::strcmp(argv[i], "--rlimit-nofile") == 0) nofile = std::strtol(argv[++i], nullptr, 10);
        else {
            std::fprintf(stderr, "wlaunch: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (i >= argc) {
        std::fprintf(stderr, "wlaunch: no program\n");
        return 2;
    }
    if (cg != nullptr && !joinCgroup(cg)) die("cgroup");
    if (cpus != nullptr && !pinCpus(cpus)) die("cpus");
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = 0;
    if (setrlimit(RLIMIT_CORE, &rl) != 0) die("rlimit core");
    rl.rlim_cur = rl.rlim_max = static_cast<rlim_t>(nofile);
    if (setrlimit(RLIMIT_NOFILE, &rl) != 0) die("rlimit nofile");
    if (user != nullptr && !dropTo(user, groups)) die("drop privileges");
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) die("no_new_privs");
    if (!applySeccomp(profile)) die("seccomp");
    execv(argv[i], &argv[i]);
    die("exec");
}
