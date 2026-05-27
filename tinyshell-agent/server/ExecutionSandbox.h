#pragma once

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/resource.h>
#include <unistd.h>

#if defined(__linux__)
#include <cstddef>
#include <csignal>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <vector>
#define TSH_HAVE_LINUX_SANDBOX 1
#endif

namespace tsh {

class ExecutionSandbox {
public:
  enum class Profile {
    HttpExec,
    Pty,
  };

  static void apply_http_child() noexcept { apply(Profile::HttpExec); }
  static void apply_pty_child() noexcept { apply(Profile::Pty); }

private:
  static void apply(Profile profile) noexcept {
    apply_resource_limits(profile);
#if defined(TSH_HAVE_LINUX_SANDBOX)
    apply_linux_isolation(profile);
#endif
    sanitize_environment();
  }

  static void apply_resource_limits(Profile profile) noexcept {
    const rlim_t cpu_default = profile == Profile::Pty ? 60 : 20;
    const rlim_t mem_default_mb = profile == Profile::Pty ? 256 : 128;
    const rlim_t nproc_default = profile == Profile::Pty ? 32 : 8;
    const rlim_t nofile_default = profile == Profile::Pty ? 128 : 64;
    const rlim_t fsize_default_mb = profile == Profile::Pty ? 32 : 8;

    set_limit(RLIMIT_CPU, read_env("TSH_EXEC_RLIMIT_CPU_SEC", cpu_default));
    set_limit(RLIMIT_AS,
              read_env("TSH_EXEC_RLIMIT_MEM_MB", mem_default_mb) * 1024UL *
                  1024UL);
    set_limit(RLIMIT_NPROC, read_env("TSH_EXEC_RLIMIT_NPROC", nproc_default));
    set_limit(RLIMIT_NOFILE,
              read_env("TSH_EXEC_RLIMIT_NOFILE", nofile_default));
    set_limit(RLIMIT_FSIZE,
              read_env("TSH_EXEC_RLIMIT_FSIZE_MB", fsize_default_mb) *
                  1024UL * 1024UL);
    set_limit(RLIMIT_CORE, 0);
  }

  static void set_limit(int resource, rlim_t value) noexcept {
    struct rlimit rl {};
    rl.rlim_cur = value;
    rl.rlim_max = value;
    if (setrlimit(resource, &rl) != 0) {
      std::cerr << "[ExecutionSandbox] setrlimit(" << resource
                << ") failed: " << std::strerror(errno) << "\n";
    }
  }

  static rlim_t read_env(const char *name, rlim_t fallback) noexcept {
    const char *value = std::getenv(name);
    if (!value)
      return fallback;
    char *end = nullptr;
    const unsigned long long parsed = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0)
      return fallback;
    return static_cast<rlim_t>(parsed);
  }

  static bool env_enabled(const char *name) noexcept {
    const char *value = std::getenv(name);
    return value && (std::strcmp(value, "1") == 0 ||
                     std::strcmp(value, "true") == 0 ||
                     std::strcmp(value, "yes") == 0);
  }

  static void sanitize_environment() noexcept {
    clearenv();
    setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
    setenv("LANG", "C", 1);
    setenv("LC_ALL", "C", 1);
    setenv("HOME", "/", 1);
    setenv("TERM", "xterm-256color", 1);
  }

#if defined(TSH_HAVE_LINUX_SANDBOX)
  static void apply_linux_isolation(Profile profile) noexcept {
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
      std::cerr << "[ExecutionSandbox] no_new_privs failed: "
                << std::strerror(errno) << "\n";
      _exit(126);
    }
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    (void)prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);

    apply_namespaces(profile);

    if (!install_seccomp(profile)) {
      std::cerr << "[ExecutionSandbox] seccomp install failed: "
                << std::strerror(errno) << "\n";
      _exit(126);
    }
  }

  static void apply_namespaces(Profile profile) noexcept {
    int flags = CLONE_NEWNS | CLONE_NEWIPC | CLONE_NEWUTS;
    if (profile == Profile::Pty && env_enabled("TSH_EXEC_UNSHARE_NET"))
      flags |= CLONE_NEWNET;

    if (unshare(flags) != 0) {
      if (env_enabled("TSH_REQUIRE_NAMESPACES")) {
        std::cerr << "[ExecutionSandbox] namespace isolation failed: "
                  << std::strerror(errno) << "\n";
        _exit(126);
      }
      return;
    }

    (void)mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr);
  }

  static bool seccomp_arch(unsigned int *arch) noexcept {
#if defined(__x86_64__)
    *arch = AUDIT_ARCH_X86_64;
    return true;
#elif defined(__aarch64__)
    *arch = AUDIT_ARCH_AARCH64;
    return true;
#elif defined(__i386__)
    *arch = AUDIT_ARCH_I386;
    return true;
#else
    (void)arch;
    return false;
#endif
  }

  static void allow_syscall(std::vector<sock_filter> *filter,
                            unsigned int nr) {
    filter->push_back(
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1));
    filter->push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
  }

  static void add_common_syscalls(std::vector<sock_filter> *filter) {
#ifdef __NR_read
    allow_syscall(filter, __NR_read);
#endif
#ifdef __NR_write
    allow_syscall(filter, __NR_write);
#endif
#ifdef __NR_readv
    allow_syscall(filter, __NR_readv);
#endif
#ifdef __NR_writev
    allow_syscall(filter, __NR_writev);
#endif
#ifdef __NR_close
    allow_syscall(filter, __NR_close);
#endif
#ifdef __NR_close_range
    allow_syscall(filter, __NR_close_range);
#endif
#ifdef __NR_fstat
    allow_syscall(filter, __NR_fstat);
#endif
#ifdef __NR_newfstatat
    allow_syscall(filter, __NR_newfstatat);
#endif
#ifdef __NR_stat
    allow_syscall(filter, __NR_stat);
#endif
#ifdef __NR_lstat
    allow_syscall(filter, __NR_lstat);
#endif
#ifdef __NR_statx
    allow_syscall(filter, __NR_statx);
#endif
#ifdef __NR_openat
    allow_syscall(filter, __NR_openat);
#endif
#ifdef __NR_access
    allow_syscall(filter, __NR_access);
#endif
#ifdef __NR_faccessat
    allow_syscall(filter, __NR_faccessat);
#endif
#ifdef __NR_faccessat2
    allow_syscall(filter, __NR_faccessat2);
#endif
#ifdef __NR_readlink
    allow_syscall(filter, __NR_readlink);
#endif
#ifdef __NR_readlinkat
    allow_syscall(filter, __NR_readlinkat);
#endif
#ifdef __NR_getdents
    allow_syscall(filter, __NR_getdents);
#endif
#ifdef __NR_getdents64
    allow_syscall(filter, __NR_getdents64);
#endif
#ifdef __NR_lseek
    allow_syscall(filter, __NR_lseek);
#endif
#ifdef __NR_pread64
    allow_syscall(filter, __NR_pread64);
#endif
#ifdef __NR_mmap
    allow_syscall(filter, __NR_mmap);
#endif
#ifdef __NR_mprotect
    allow_syscall(filter, __NR_mprotect);
#endif
#ifdef __NR_munmap
    allow_syscall(filter, __NR_munmap);
#endif
#ifdef __NR_mremap
    allow_syscall(filter, __NR_mremap);
#endif
#ifdef __NR_madvise
    allow_syscall(filter, __NR_madvise);
#endif
#ifdef __NR_brk
    allow_syscall(filter, __NR_brk);
#endif
#ifdef __NR_arch_prctl
    allow_syscall(filter, __NR_arch_prctl);
#endif
#ifdef __NR_set_tid_address
    allow_syscall(filter, __NR_set_tid_address);
#endif
#ifdef __NR_set_robust_list
    allow_syscall(filter, __NR_set_robust_list);
#endif
#ifdef __NR_rseq
    allow_syscall(filter, __NR_rseq);
#endif
#ifdef __NR_futex
    allow_syscall(filter, __NR_futex);
#endif
#ifdef __NR_getrandom
    allow_syscall(filter, __NR_getrandom);
#endif
#ifdef __NR_prlimit64
    allow_syscall(filter, __NR_prlimit64);
#endif
#ifdef __NR_getrlimit
    allow_syscall(filter, __NR_getrlimit);
#endif
#ifdef __NR_setrlimit
    allow_syscall(filter, __NR_setrlimit);
#endif
#ifdef __NR_exit
    allow_syscall(filter, __NR_exit);
#endif
#ifdef __NR_exit_group
    allow_syscall(filter, __NR_exit_group);
#endif
#ifdef __NR_execve
    allow_syscall(filter, __NR_execve);
#endif
#ifdef __NR_execveat
    allow_syscall(filter, __NR_execveat);
#endif
#ifdef __NR_uname
    allow_syscall(filter, __NR_uname);
#endif
#ifdef __NR_getcwd
    allow_syscall(filter, __NR_getcwd);
#endif
#ifdef __NR_chdir
    allow_syscall(filter, __NR_chdir);
#endif
#ifdef __NR_getpid
    allow_syscall(filter, __NR_getpid);
#endif
#ifdef __NR_getppid
    allow_syscall(filter, __NR_getppid);
#endif
#ifdef __NR_gettid
    allow_syscall(filter, __NR_gettid);
#endif
#ifdef __NR_getuid
    allow_syscall(filter, __NR_getuid);
#endif
#ifdef __NR_geteuid
    allow_syscall(filter, __NR_geteuid);
#endif
#ifdef __NR_getgid
    allow_syscall(filter, __NR_getgid);
#endif
#ifdef __NR_getegid
    allow_syscall(filter, __NR_getegid);
#endif
#ifdef __NR_getgroups
    allow_syscall(filter, __NR_getgroups);
#endif
#ifdef __NR_getpgrp
    allow_syscall(filter, __NR_getpgrp);
#endif
#ifdef __NR_clock_gettime
    allow_syscall(filter, __NR_clock_gettime);
#endif
#ifdef __NR_gettimeofday
    allow_syscall(filter, __NR_gettimeofday);
#endif
#ifdef __NR_time
    allow_syscall(filter, __NR_time);
#endif
#ifdef __NR_nanosleep
    allow_syscall(filter, __NR_nanosleep);
#endif
#ifdef __NR_poll
    allow_syscall(filter, __NR_poll);
#endif
#ifdef __NR_ppoll
    allow_syscall(filter, __NR_ppoll);
#endif
#ifdef __NR_select
    allow_syscall(filter, __NR_select);
#endif
#ifdef __NR_pselect6
    allow_syscall(filter, __NR_pselect6);
#endif
#ifdef __NR_ioctl
    allow_syscall(filter, __NR_ioctl);
#endif
#ifdef __NR_dup
    allow_syscall(filter, __NR_dup);
#endif
#ifdef __NR_dup2
    allow_syscall(filter, __NR_dup2);
#endif
#ifdef __NR_dup3
    allow_syscall(filter, __NR_dup3);
#endif
#ifdef __NR_pipe
    allow_syscall(filter, __NR_pipe);
#endif
#ifdef __NR_pipe2
    allow_syscall(filter, __NR_pipe2);
#endif
#ifdef __NR_fcntl
    allow_syscall(filter, __NR_fcntl);
#endif
#ifdef __NR_rt_sigaction
    allow_syscall(filter, __NR_rt_sigaction);
#endif
#ifdef __NR_rt_sigprocmask
    allow_syscall(filter, __NR_rt_sigprocmask);
#endif
#ifdef __NR_rt_sigreturn
    allow_syscall(filter, __NR_rt_sigreturn);
#endif
#ifdef __NR_sigaltstack
    allow_syscall(filter, __NR_sigaltstack);
#endif
#ifdef __NR_wait4
    allow_syscall(filter, __NR_wait4);
#endif
#ifdef __NR_waitid
    allow_syscall(filter, __NR_waitid);
#endif
#ifdef __NR_sysinfo
    allow_syscall(filter, __NR_sysinfo);
#endif
#ifdef __NR_statfs
    allow_syscall(filter, __NR_statfs);
#endif
#ifdef __NR_fstatfs
    allow_syscall(filter, __NR_fstatfs);
#endif
#ifdef __NR_getxattr
    allow_syscall(filter, __NR_getxattr);
#endif
#ifdef __NR_lgetxattr
    allow_syscall(filter, __NR_lgetxattr);
#endif
#ifdef __NR_fgetxattr
    allow_syscall(filter, __NR_fgetxattr);
#endif
#ifdef __NR_listxattr
    allow_syscall(filter, __NR_listxattr);
#endif
#ifdef __NR_llistxattr
    allow_syscall(filter, __NR_llistxattr);
#endif
#ifdef __NR_flistxattr
    allow_syscall(filter, __NR_flistxattr);
#endif
#ifdef __NR_sched_yield
    allow_syscall(filter, __NR_sched_yield);
#endif
  }

  static void add_pty_syscalls(std::vector<sock_filter> *filter) {
#ifdef __NR_clone
    allow_syscall(filter, __NR_clone);
#endif
#ifdef __NR_clone3
    allow_syscall(filter, __NR_clone3);
#endif
#ifdef __NR_fork
    allow_syscall(filter, __NR_fork);
#endif
#ifdef __NR_vfork
    allow_syscall(filter, __NR_vfork);
#endif
#ifdef __NR_setpgid
    allow_syscall(filter, __NR_setpgid);
#endif
#ifdef __NR_setsid
    allow_syscall(filter, __NR_setsid);
#endif
#ifdef __NR_kill
    allow_syscall(filter, __NR_kill);
#endif
#ifdef __NR_tgkill
    allow_syscall(filter, __NR_tgkill);
#endif
    if (env_enabled("TSH_PTY_ALLOW_NETWORK")) {
#ifdef __NR_socket
      allow_syscall(filter, __NR_socket);
#endif
#ifdef __NR_connect
      allow_syscall(filter, __NR_connect);
#endif
#ifdef __NR_bind
      allow_syscall(filter, __NR_bind);
#endif
#ifdef __NR_listen
      allow_syscall(filter, __NR_listen);
#endif
#ifdef __NR_accept
      allow_syscall(filter, __NR_accept);
#endif
#ifdef __NR_accept4
      allow_syscall(filter, __NR_accept4);
#endif
#ifdef __NR_getsockopt
      allow_syscall(filter, __NR_getsockopt);
#endif
#ifdef __NR_setsockopt
      allow_syscall(filter, __NR_setsockopt);
#endif
#ifdef __NR_getsockname
      allow_syscall(filter, __NR_getsockname);
#endif
#ifdef __NR_getpeername
      allow_syscall(filter, __NR_getpeername);
#endif
#ifdef __NR_sendto
      allow_syscall(filter, __NR_sendto);
#endif
#ifdef __NR_recvfrom
      allow_syscall(filter, __NR_recvfrom);
#endif
#ifdef __NR_sendmsg
      allow_syscall(filter, __NR_sendmsg);
#endif
#ifdef __NR_recvmsg
      allow_syscall(filter, __NR_recvmsg);
#endif
#ifdef __NR_shutdown
      allow_syscall(filter, __NR_shutdown);
#endif
    }
  }

  static bool install_seccomp(Profile profile) noexcept {
    unsigned int arch = 0;
    if (!seccomp_arch(&arch))
      return !env_enabled("TSH_REQUIRE_SECCOMP");

    std::vector<sock_filter> filter;
    filter.reserve(256);
    filter.push_back(
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
                 static_cast<unsigned int>(offsetof(struct seccomp_data, arch))));
    filter.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0));
    filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    filter.push_back(
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS,
                 static_cast<unsigned int>(offsetof(struct seccomp_data, nr))));

    add_common_syscalls(&filter);
    if (profile == Profile::Pty)
      add_pty_syscalls(&filter);

    filter.push_back(
        BPF_STMT(BPF_RET | BPF_K,
                 SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)));

    struct sock_fprog prog {};
    prog.len = static_cast<unsigned short>(filter.size());
    prog.filter = filter.data();
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog) == 0;
  }
#endif
};

} // namespace tsh
