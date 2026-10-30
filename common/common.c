#include "common.h"
#include <errno.h>
#include <limits.h>
#include <sys/socket.h>

// ************************ RECEIVING A COMPLETE PROTOCOL FIELD
ssize_t receive_all(int socket_fd, void *buffer, size_t byte_count) {
    if (byte_count > SSIZE_MAX) {
        errno = EINVAL;
        return -1;
    }

    char *destination = buffer;
    size_t total_received = 0;
    while (total_received < byte_count) {
        ssize_t received_bytes = recv(socket_fd, destination + total_received,
                                      byte_count - total_received, 0);
        if (received_bytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (received_bytes == 0) {
            break;
        }
        total_received += (size_t) received_bytes;
    }
    return (ssize_t) total_received;
}
// ******************************************************************************************
