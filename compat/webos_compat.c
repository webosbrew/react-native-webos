#include <sys/syscall.h>
#include <unistd.h>

#include "webos_compat.h"

#ifndef __NR_sendmmsg
#define __NR_sendmmsg 374 /* arm */
#endif

int sendmmsg(int fd, struct mmsghdr *msgvec, unsigned int vlen, int flags) {
    return (int)syscall(__NR_sendmmsg, fd, msgvec, vlen, flags);
}
