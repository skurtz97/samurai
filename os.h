/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_OS_H
#define SAMU_OS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct string;

/* platform startup initialization (z/OS autoconvert, cached /dev/null) */
void osinit(void);

/* queries the current working directory */
void osgetcwd(char *, size_t);

/* changes the working directory to the given path */
void oschdir(const char *);

/* creates all the parent directories of the given path */
int osmkdirs(struct string *, bool);

/* queries the mtime of a file in nanoseconds since the UNIX epoch */
int64_t osmtime(const char *);

/* queries the number of online processors */
long osnproc(void);

/* creates a child output pipe, tagged for the writer on z/OS */
int ospipe(int fd[2], const char *writer_path);

/* spawn a child process directly at path with argv, envp (nullptr = environ),
 * and stdout/stderr mapped to outfd (-1 = inherit console) */
pid_t osspawn(const char *path, char *const argv[], char *const envp[],
              int outfd);

/* create or update modification time of a file (in-process touch builtin) */
int ostouch(const char *path);

/* tag newly created text/binary files and configure text reads on z/OS */
void osfiletag_text(int fd);
void osfiletag_binary(int fd);
void osfileopen_text(int fd);

/* human-readable signal description (z/OS libc has no strsignal) */
const char *osstrsignal(int sig);

#endif /* SAMU_OS_H */
