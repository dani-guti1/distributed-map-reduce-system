#include "common.h"
#include <errno.h>
#include <limits.h>
#include <sys/socket.h>

// ************************ SENDING A COMPLETE PROTOCOL FIELD
int send_all(int socket_fd, const void *buffer, size_t byte_count) {
    const char *next_bytes = buffer;
    size_t remaining_bytes = byte_count;
    while (remaining_bytes > 0) {
        ssize_t sent_bytes = send(socket_fd, next_bytes, remaining_bytes, MSG_NOSIGNAL);
        if (sent_bytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (sent_bytes == 0) {
            errno = EIO;
            return -1;
        }
        next_bytes += sent_bytes;
        remaining_bytes -= (size_t) sent_bytes;
    }
    return 0;
}
// ******************************************************************************************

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
