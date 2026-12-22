/*
 * Copyright (c) 2026 Sean Kurtz
 * z/OS platform layer for samurai (64-bit ASCII, no zoslib).
 *
 * Key z/OS process-economics and runtime design:
 *  - Native z/OS spawn() with fd_map (zero fork(), zero address-space copy,
 *    honors _BPX_SHAREAS / _BPX_SPAWN_SCRIPT / STEPLIB automatically).
 *  - Single cached /dev/null descriptor reused across all spawns.
 *  - Zero-syscall online CPU count from MVS control blocks:
 *    PSA (+0x10) -> CVT (+0x294) -> CSD (+0x0A, CSDCPUOL).
 *  - Automatic conversion enabled at startup (__ae_autoconvert_state),
 *    ISO8859-1 tagging for text outputs (.ninja_log, rspfiles), binary tagging
 *    for .ninja_deps, and writer-aware pipe tagging so both EBCDIC (/bin/sh,
 *    ar, c89) and ASCII (ibm-clang, zopen tools) children emit readable text.
 *  - Never retags or reconverts inherited stdin, stdout, or stderr.
 *
 * See LICENSE for copyright details.
 */
#ifdef __MVS__
#include <_Nascii.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include "graph.h"
#include "os.h"
#include "util.h"

extern char **environ;

static constexpr unsigned short CCSID_LATIN1 = 819;
static constexpr unsigned short CCSID_EBCDIC = 1047;
static constexpr unsigned short CCSID_UTF8 = 1208;
static constexpr unsigned short CCSID_BINARY = 65535;

/* Cached /dev/null fd kept >= 3 without FD_CLOEXEC so spawn()'s fd_map can
 * map it onto child fd 0 with zero fcntl(F_DUPFD) calls. Because spawn() is
 * always called with fd_count = 3, fds >= 3 are closed in the child. */
static int devnull_fd = -1;

static void cvt_on(int fd, short pccsid, short fccsid) {
    struct f_cnvrt cv = {};
    bool pair = !fccsid || fccsid == (short)CCSID_LATIN1 ||
                fccsid == (short)CCSID_EBCDIC;
    cv.cvtcmd = pair ? SETCVTON : SETCVTALL;
    cv.pccsid = pccsid;
    cv.fccsid = fccsid;
    (void)fcntl(fd, F_CONTROL_CVT, &cv);
}

static void cvt_off(int fd) {
    struct f_cnvrt cv = {};
    cv.cvtcmd = SETCVTOFF;
    (void)fcntl(fd, F_CONTROL_CVT, &cv);
}

static void tag_text(int fd, unsigned short ccsid) {
    struct file_tag t = {};
    t.ft_ccsid = ccsid;
    t.ft_txtflag = 1;
    (void)fcntl(fd, F_SETTAG, &t);
}

static void tag_binary(int fd) {
    struct file_tag t = {};
    t.ft_ccsid = CCSID_BINARY;
    t.ft_txtflag = 0;
    (void)fcntl(fd, F_SETTAG, &t);
}

void osinit(void) {
    if (__ae_autoconvert_state(_CVTSTATE_QUERY) == _CVTSTATE_OFF)
        (void)__ae_autoconvert_state(_CVTSTATE_ON);

    int fd = open("/dev/null", O_RDONLY);
    if (fd >= 0 && fd < 3) {
        int moved = fcntl(fd, F_DUPFD, 3);
        close(fd);
        fd = moved;
    }
    devnull_fd = fd;
}

void osgetcwd(char *buf, size_t len) {
    if (!getcwd(buf, len))
        fatal("getcwd:");
}

void oschdir(const char *dir) {
    if (chdir(dir) < 0)
        fatal("chdir %s:", dir);
}

int osmkdirs(struct string *path, bool parent) {
    int ret = 0;
    struct stat st;
    char *end = path->s + path->n;
    char *s;

    for (s = end - (parent ? 1 : 0); s > path->s; --s) {
        if (*s != '/' && *s)
            continue;
        *s = '\0';
        if (stat(path->s, &st) == 0)
            break;
        if (errno != ENOENT) {
            warn("stat %s:", path->s);
            ret = -1;
            break;
        }
    }
    if (s > path->s && s < end)
        *s = '/';
    while (++s <= end - (parent ? 1 : 0)) {
        if (*s != '\0')
            continue;
        if (ret == 0 && mkdir(path->s, 0777) < 0 && errno != EEXIST) {
            warn("mkdir %s:", path->s);
            ret = -1;
        }
        if (s < end)
            *s = '/';
    }

    return ret;
}

int64_t osmtime(const char *name) {
    struct stat st;

    if (stat(name, &st) < 0) {
        if (errno != ENOENT)
            fatal("stat %s:", name);
        return MTIME_MISSING;
    }
    /* z/OS struct stat carries 1-second resolution in st_mtime. */
    return (int64_t)st.st_mtime * 1'000'000'000LL;
}

static uintptr_t rd_ptr31(uintptr_t addr) {
    uint32_t v = 0;
    memcpy(&v, (const void *)addr, sizeof(v));
    return (uintptr_t)(v & 0x7fff'ffffu);
}

static uint16_t rd_u16(uintptr_t addr) {
    uint16_t v = 0;
    memcpy(&v, (const void *)addr, sizeof(v));
    return v;
}

long osnproc(void) {
    /*
     * Problem-state MVS control block read (verified on z/OS 3.1/3.2):
     *   PSA + 0x010 = FLCCVT   (31-bit pointer to CVT)
     *   CVT + 0x294 = CVTCSD   (31-bit pointer to CSD)
     *   CSD + 0x00A = CSDCPUOL (16-bit count of online CPs; valid if bit 0 = 0)
     */
    uintptr_t cvt = rd_ptr31(0x10u);
    if (cvt != 0) {
        uintptr_t csd = rd_ptr31(cvt + 0x294u);
        if (csd != 0) {
            uint16_t ol = rd_u16(csd + 0x0Au);
            if ((ol & 0x8000u) == 0 && ol > 0)
                return (long)ol;
        }
    }
    return 1;
}

static bool is_ebcdic_writer(const char *path) {
    static const char *const dirs[] = {"/bin/", "/usr/bin/", "/usr/sbin/"};
    if (!path)
        return false;
    for (size_t i = 0; i < COUNTOF(dirs); ++i) {
        if (strncmp(path, dirs[i], strlen(dirs[i])) == 0)
            return true;
    }
    return false;
}

int ospipe(int fd[2], const char *writer_path) {
    if (pipe(fd) < 0)
        return -1;
    if (fcntl(fd[0], F_SETFD, FD_CLOEXEC) != 0) {
        int saved = errno;
        close(fd[0]);
        close(fd[1]);
        errno = saved;
        return -1;
    }
    /*
     * Tag the pipe before either end is used so a waiting reader cannot
     * settle a deferred tag in the writer's place. Enable SETCVTON with
     * pccsid=0, fccsid=0 on both ends so ASCII and EBCDIC children convert
     * cleanly even when _BPXK_AUTOCVT=OFF.
     */
    unsigned short ccsid =
        is_ebcdic_writer(writer_path) ? CCSID_EBCDIC : CCSID_LATIN1;
    tag_text(fd[1], ccsid);
    cvt_on(fd[0], 0, 0);
    cvt_on(fd[1], 0, 0);
    return 0;
}

pid_t osspawn(const char *path, char *const argv[], char *const envp[],
              int outfd) {
    int fd_map[3];
    struct inheritance inh = {};
    char *const *child_env = envp ? envp : environ;

    if (outfd != -1) {
        fd_map[0] = devnull_fd >= 0 ? devnull_fd : SPAWN_FDCLOSED;
        fd_map[1] = outfd;
        fd_map[2] = outfd;
    } else {
        fd_map[0] = 0;
        fd_map[1] = 1;
        fd_map[2] = 2;
    }

    pid_t pid = spawn(path, 3, fd_map, &inh, (const char **)argv,
                      (const char **)child_env);
    if (pid == -1)
        warn("spawn %s:", path);
    return pid;
}

int ostouch(const char *path) {
    if (utime(path, nullptr) == 0)
        return 0;
    if (errno != ENOENT)
        return -1;
    int fd = open(path, O_WRONLY | O_CREAT, 0666);
    if (fd < 0)
        return -1;
    return close(fd);
}

void osfiletag_text(int fd) {
    if (fd < 0)
        return;
#if defined(__CHARSET_LIB) && (__CHARSET_LIB == 1)
    tag_text(fd, CCSID_LATIN1);
    cvt_on(fd, 0, 0);
#else
    (void)fd;
#endif
}

void osfiletag_binary(int fd) {
    if (fd < 0)
        return;
#if defined(__CHARSET_LIB) && (__CHARSET_LIB == 1)
    tag_binary(fd);
    cvt_off(fd);
#else
    (void)fd;
#endif
}

void osfileopen_text(int fd) {
    if (fd < 0)
        return;
#if defined(__CHARSET_LIB) && (__CHARSET_LIB == 1)
    struct stat st;
    if (fstat(fd, &st) != 0)
        return;
    unsigned short ccsid = st.st_tag.ft_ccsid;
    if (st.st_tag.ft_txtflag && ccsid != 0 && ccsid != CCSID_LATIN1 &&
        ccsid != CCSID_UTF8) {
        cvt_on(fd, 0, (short)ccsid);
    }
#else
    (void)fd;
#endif
}

const char *osstrsignal(int sig) {
    static const struct {
        int sig;
        const char *text;
    } table[] = {
        {SIGHUP, "Hangup"},       {SIGINT, "Interrupt"},
        {SIGQUIT, "Quit"},        {SIGTERM, "Terminated"},
        {SIGKILL, "Killed"},      {SIGPIPE, "Broken pipe"},
        {SIGALRM, "Alarm clock"},
    };
    for (size_t i = 0; i < COUNTOF(table); ++i) {
        if (table[i].sig == sig)
            return table[i].text;
    }
    static char buf[32];
    snprintf(buf, sizeof(buf), "Signal %d", sig);
    return buf;
}
#endif /* __MVS__ */
