// Shared protocol utilities for the manager, workers, and map client.

#ifndef _COMMON_H
#define _COMMON_H        1

#include <stddef.h>
#include <sys/types.h>

// Read byte_count bytes from a blocking stream socket, retrying EINTR.
// Return byte_count on completion, fewer bytes on EOF, or -1 on other errors
// with errno preserved (EINVAL if byte_count exceeds SSIZE_MAX).
// On error, buffer may contain a partial field; callers must not use that field.
// The caller owns the socket and writable buffer; this function logs nothing.
// A zero byte_count returns zero without accessing the socket or buffer.
ssize_t receive_all(int socket_fd, void *buffer, size_t byte_count);

// Send all byte_count bytes on a blocking stream socket, retrying EINTR and
// partial sends. MSG_NOSIGNAL prevents SIGPIPE when the peer disconnects.
// Return 0 on completion or -1 with errno on failure (EIO if send returns zero).
// Failure may follow a partial send; callers must not retry the entire field.
// The caller owns the socket and readable buffer; this function logs nothing.
// A zero byte_count succeeds without accessing the socket or buffer.
int send_all(int socket_fd, const void *buffer, size_t byte_count);

#endif // _COMMON_H
