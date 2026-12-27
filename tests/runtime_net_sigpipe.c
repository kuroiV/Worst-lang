#include "worst_rt.h"

#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>

int main(void) {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return 2;

    if (close(fds[1]) != 0) {
        close(fds[0]);
        return 3;
    }

    const uint8_t byte = 0x42;
    const int64_t sent = worst_net_send((int64_t)fds[0], &byte, 1);
    close(fds[0]);

    /* A broken peer must be reported as an I/O error, not SIGPIPE. */
    return sent == -1 ? 0 : 1;
}
