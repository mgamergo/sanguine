// Runs one program against files and measures it. The kernel's own accounting (wait4) is the only
// exact source for CPU time and peak memory, and Blood's process API does not expose it yet.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { OK = 0, SIGNALLED = 1, TIMED_OUT = 2, NOT_STARTED = 3, FAILED = 4 };

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static void cap(int what, rlim_t soft, rlim_t hard) {
    struct rlimit r = { soft, hard };
    struct rlimit was;
    if (getrlimit(what, &was) == 0 && was.rlim_max != RLIM_INFINITY) {
        if (r.rlim_max == RLIM_INFINITY || r.rlim_max > was.rlim_max) r.rlim_max = was.rlim_max;
        if (r.rlim_cur == RLIM_INFINITY || r.rlim_cur > r.rlim_max) r.rlim_cur = r.rlim_max;
    }
    setrlimit(what, &r);
}

// `spec` is NUL-separated: directory, stdin path, stdout path, stderr path, then the argv.
// `data_mb` caps private memory and `rss_mb` stops a program that has more than that in use. 0 leaves either alone. `out` gets ending, code, cpu ms, wall ms and peak KB.
int64_t sg_run(const uint8_t *spec, size_t spec_len, uint64_t limit_ms, uint64_t data_mb, uint64_t rss_mb, uint64_t *out, size_t out_len) {
    if (out_len < 5) return -1;
    char *copy = malloc(spec_len + 1);
    if (!copy) return -1;
    memcpy(copy, spec, spec_len);
    copy[spec_len] = 0;
    char *parts[64];
    size_t n = 0;
    for (size_t at = 0; at < spec_len && n < 63;) {
        parts[n++] = copy + at;
        at += strlen(copy + at) + 1;
    }
    parts[n] = NULL;
    if (n < 5) { free(copy); return -1; }

    int gate[2];
    if (pipe2(gate, O_CLOEXEC) != 0) { free(copy); return -1; }
    uint64_t began = now_ms();
    pid_t pid = fork();
    if (pid < 0) { close(gate[0]); close(gate[1]); free(copy); return -1; }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        int in = open(parts[1], O_RDONLY);
        int o = open(parts[2], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int e = open(parts[3], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (in < 0 || o < 0 || e < 0 || chdir(parts[0]) != 0) goto dead;
        dup2(in, 0); dup2(o, 1); dup2(e, 2);
        rlim_t secs = (rlim_t)(limit_ms / 1000u + 2u);
        cap(RLIMIT_CPU, secs, secs + 1);
        cap(RLIMIT_FSIZE, 128u << 20, 128u << 20);
        cap(RLIMIT_CORE, 0, 0);
        cap(RLIMIT_STACK, RLIM_INFINITY, RLIM_INFINITY);
        if (data_mb) cap(RLIMIT_DATA, (rlim_t)data_mb << 20, (rlim_t)data_mb << 20);
        execvp(parts[4], parts + 4);
    dead:;
        int why = errno;
        (void)!write(gate[1], &why, sizeof why);
        _exit(127);
    }
    setpgid(pid, pid);
    close(gate[1]);
    int why = 0;
    ssize_t got;
    do { got = read(gate[0], &why, sizeof why); } while (got < 0 && errno == EINTR);
    close(gate[0]);
    free(copy);

    // The clock on the wall is only a net for programs that sleep. Judging goes by CPU time.
    uint64_t wall_limit = limit_ms * 2u + 1000u;
    int status = 0;
    struct rusage use;
    memset(&use, 0, sizeof use);
    bool late = false;
    clockid_t clock;
    bool has_clock = clock_getcpuclockid(pid, &clock) == 0;
    useconds_t nap = 200;
    char statm[32];
    snprintf(statm, sizeof statm, "/proc/%d/statm", (int)pid);
    int memory = rss_mb ? open(statm, O_RDONLY | O_CLOEXEC) : -1;
    uint64_t most = (rss_mb + 8u) * 1024u * 1024u / (uint64_t)sysconf(_SC_PAGESIZE);
    for (;;) {
        pid_t done = wait4(pid, &status, WNOHANG, &use);
        if (done == pid) break;
        if (done < 0 && errno != EINTR) { if (memory >= 0) close(memory); return -1; }
        struct timespec cpu;
        bool spent = has_clock && clock_gettime(clock, &cpu) == 0
            && (uint64_t)cpu.tv_sec * 1000u + (uint64_t)cpu.tv_nsec / 1000000u > limit_ms;
        if (!late && (spent || now_ms() - began > wall_limit)) { late = true; kill(-pid, SIGKILL); }
        char text[128];
        ssize_t n = memory >= 0 ? pread(memory, text, sizeof text - 1, 0) : 0;
        if (n > 0) {
            text[n] = 0;
            unsigned long long all = 0, held = 0;
            if (sscanf(text, "%llu %llu", &all, &held) == 2 && held > most) kill(-pid, SIGKILL);
        }
        usleep(nap);
        if (nap < 2000) nap += 100;
    }
    if (memory >= 0) close(memory);
    kill(-pid, SIGKILL);
    uint64_t cpu = (uint64_t)(use.ru_utime.tv_sec + use.ru_stime.tv_sec) * 1000u
        + (uint64_t)(use.ru_utime.tv_usec + use.ru_stime.tv_usec) / 1000u;
    out[2] = cpu;
    out[3] = now_ms() - began;
    out[4] = (uint64_t)use.ru_maxrss;
    out[1] = 0;
    if (got > 0) { out[0] = NOT_STARTED; out[1] = (uint64_t)why; return 0; }
    if (late || cpu > limit_ms || (WIFSIGNALED(status) && WTERMSIG(status) == SIGXCPU)) { out[0] = TIMED_OUT; return 0; }
    if (WIFSIGNALED(status)) { out[0] = SIGNALLED; out[1] = (uint64_t)WTERMSIG(status); return 0; }
    out[1] = (uint64_t)WEXITSTATUS(status);
    out[0] = out[1] ? FAILED : OK;
    return 0;
}

// Mesa's device-select layer crashes on virtual machines without a GPU, before the software
// renderer gets its turn. It has a switch, which only matters where no real GPU is there to select.
static bool linked_to(const char *path, const char *name) {
    char to[256];
    ssize_t n = readlink(path, to, sizeof to - 1);
    if (n <= 0) return false;
    to[n] = 0;
    const char *last = strrchr(to, '/');
    return strcmp(last ? last + 1 : to, name) == 0;
}

static bool real_gpu(void) {
    for (int i = 128; i < 136; i++) {
        char bus[64], driver[64];
        snprintf(bus, sizeof bus, "/sys/class/drm/renderD%d/device/subsystem", i);
        snprintf(driver, sizeof driver, "/sys/class/drm/renderD%d/device/driver", i);
        if (linked_to(bus, "pci") && !linked_to(driver, "virtio-pci")) return true;
    }
    return false;
}

// Everything Sanguine writes is for its person only: code, notes and the CSES key.
int64_t sg_start(void) {
    umask(077);
    if (!real_gpu()) setenv("NODEVICE_SELECT", "1", 0);
    return 0;
}

// Starts a program on its own, with nobody waiting for it.
static int64_t detach(const char *program, char *const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0) _exit(0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execvp(program, argv);
        _exit(127);
    }
    if (pid < 0) return -1;
    waitpid(pid, NULL, 0);
    return 0;
}

// Starts this program again with NUL-separated arguments.
int64_t sg_again(const uint8_t *spec, size_t spec_len) {
    char *copy = malloc(spec_len + 1);
    if (!copy) return -1;
    memcpy(copy, spec, spec_len);
    copy[spec_len] = 0;
    char *argv[16] = { "sanguine" };
    size_t n = 1;
    for (size_t at = 0; at < spec_len && n < 15;) { argv[n++] = copy + at; at += strlen(copy + at) + 1; }
    int64_t ok = detach("/proc/self/exe", argv);
    free(copy);
    return ok;
}

// Shows a web page in the person's browser, which must not get the limits of a judged program.
int64_t sg_open(const uint8_t *url, size_t len) {
    char page[2048];
    if (len >= sizeof page) return -1;
    memcpy(page, url, len);
    page[len] = 0;
    char *argv[] = { "xdg-open", page, NULL };
    return detach("xdg-open", argv);
}

// A descriptor that turns readable when a file in the folder changes, so the window can sleep until then.
int64_t sg_watch(const uint8_t *dir, size_t len) {
    char path[4096];
    if (len >= sizeof path) return -1;
    memcpy(path, dir, len);
    path[len] = 0;
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return -1;
    if (inotify_add_watch(fd, path, IN_MODIFY) < 0) { close(fd); return -1; }
    return fd;
}

int64_t sg_drain(int64_t fd) {
    char buf[4096];
    while (read((int)fd, buf, sizeof buf) > 0) {}
    return 0;
}
