/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef NO_POSIX_SPAWN
#include <spawn.h>
#endif
#include "graph.h"
#include "os.h"
#include "util.h"

extern char **environ;

static int devnull_fd = -1;

void osinit(void) {
    devnull_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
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
#ifdef __APPLE__
    return (int64_t)st.st_mtime * 1'000'000'000LL + st.st_mtimensec;
#elifdef __sun
    return (int64_t)st.st_mtim.__tv_sec * 1'000'000'000LL +
           st.st_mtim.__tv_nsec;
#else
    return (int64_t)st.st_mtim.tv_sec * 1'000'000'000LL + st.st_mtim.tv_nsec;
#endif
}

long osnproc(void) {
#ifdef _SC_NPROCESSORS_ONLN
    return sysconf(_SC_NPROCESSORS_ONLN);
#else
    return 1;
#endif
}

int ospipe(int fd[2], const char *writer_path) {
    (void)writer_path;
    if (pipe(fd) < 0)
        return -1;
    if (fcntl(fd[0], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(fd[1], F_SETFD, FD_CLOEXEC) != 0) {
        int saved = errno;
        close(fd[0]);
        close(fd[1]);
        errno = saved;
        return -1;
    }
    return 0;
}

pid_t osspawn(const char *path, char *const argv[], char *const envp[],
              int outfd) {
    char *const *child_env = envp ? envp : environ;

#ifdef NO_POSIX_SPAWN
    pid_t pid = fork();
    switch (pid) {
    case 0:
        if (outfd != -1) {
            int fd0 =
                devnull_fd >= 0 ? devnull_fd : open("/dev/null", O_RDONLY);
            if (fd0 == -1)
                _exit(1);
            int fds[3] = {fd0, outfd, outfd};
            for (int i = 0; i <= 2; ++i) {
                if (dup2(fds[i], i) == -1)
                    _exit(1);
            }
        }
        execve(path, argv, child_env);
        _exit(127);
    default:
        return pid;
    case -1:
        warn("fork:");
        return -1;
    }
#else
    pid_t pid = -1;
    posix_spawn_file_actions_t actions;

    if ((errno = posix_spawn_file_actions_init(&actions))) {
        warn("posix_spawn_file_actions_init:");
        goto err0;
    }
    if (outfd != -1) {
        if (devnull_fd >= 0) {
            if ((errno = posix_spawn_file_actions_adddup2(&actions, devnull_fd,
                                                          0))) {
                warn("posix_spawn_file_actions_adddup2:");
                goto err1;
            }
        } else {
            if ((errno = posix_spawn_file_actions_addopen(
                     &actions, 0, "/dev/null", O_RDONLY, 0))) {
                warn("posix_spawn_file_actions_addopen:");
                goto err1;
            }
        }
        if ((errno = posix_spawn_file_actions_adddup2(&actions, outfd, 1))) {
            warn("posix_spawn_file_actions_adddup2:");
            goto err1;
        }
        if ((errno = posix_spawn_file_actions_adddup2(&actions, outfd, 2))) {
            warn("posix_spawn_file_actions_adddup2:");
            goto err1;
        }
    }
    if ((errno = posix_spawn(&pid, path, &actions, nullptr, argv, child_env))) {
        warn("posix_spawn %s:", path);
        goto err1;
    }
    posix_spawn_file_actions_destroy(&actions);
    return pid;

err1:
    posix_spawn_file_actions_destroy(&actions);
err0:
    return -1;
#endif
}

int ostouch(const char *path) {
    if (utimensat(AT_FDCWD, path, nullptr, 0) == 0)
        return 0;
    if (errno != ENOENT)
        return -1;
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0)
        return -1;
    return close(fd);
}

void osfiletag_text(int fd) {
    (void)fd;
}

void osfiletag_binary(int fd) {
    (void)fd;
}

void osfileopen_text(int fd) {
    (void)fd;
}

const char *osstrsignal(int sig) {
    return strsignal(sig);
}
