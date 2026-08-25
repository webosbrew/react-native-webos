// Where the webOS NDK's 2010-era glibc headers stop and modern C++ code expects more.
//
// The NDK targets glibc 2.12.2, which is why binaries built with it run on every webOS
// release back to 1.2 - and also why some constants and wrappers modern code assumes are
// simply absent from the headers. The TV's kernel (4.4 on webOS 6) has the syscalls; only
// the userspace side is missing.
//
// This header is force-included into every translation unit - see cmake/flags.cmake.
#pragma once

// struct mmsghdr is behind __USE_GNU in glibc 2.12, and this header arrives ahead of
// everything else, so the feature macro has to be set here.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include <sys/socket.h>

// MADV_HUGEPAGE and MADV_NOHUGEPAGE are Linux 2.6.38; glibc 2.12 predates them. Hermes
// calls madvise() with the first unconditionally on Linux.
#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif
#ifndef MADV_NOHUGEPAGE
#define MADV_NOHUGEPAGE 15
#endif

// glibc grew sendmmsg() in 2.14. folly's NetOps.cpp takes its address in a static_assert,
// so a declaration is not enough - webos_compat.c defines it over the syscall.
#ifdef __cplusplus
extern "C"
#endif
int sendmmsg(int fd, struct mmsghdr *msgvec, unsigned int vlen, int flags);
