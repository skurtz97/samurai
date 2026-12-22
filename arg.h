/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_ARG_H
#define SAMU_ARG_H

extern const char *argv0;

#define ARGBEGIN                                                               \
    for (;;) {                                                                 \
        if (argc > 0)                                                          \
            ++argv, --argc;                                                    \
        if (argc == 0 || (*argv)[0] != '-')                                    \
            break;                                                             \
        if ((*argv)[1] == '-' && !(*argv)[2]) {                                \
            ++argv, --argc;                                                    \
            break;                                                             \
        }                                                                      \
        for (char *opt_ = &(*argv)[1], done_ = 0; !done_ && *opt_; ++opt_) {   \
            switch (*opt_)

#define ARGEND                                                                 \
    }                                                                          \
    }

#define EARGF(x)                                                               \
    (done_ = 1, *++opt_   ? opt_                                               \
                : argv[1] ? (--argc, *++argv)                                  \
                          : ((x), abort(), (char *)nullptr))

#endif /* SAMU_ARG_H */
