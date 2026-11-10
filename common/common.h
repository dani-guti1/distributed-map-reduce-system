// Shared protocol utilities for the manager, the master and the workers.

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

// Parse a nonempty ASCII decimal port in 0..65535; signs/whitespace are invalid.
// Return 0 on success or -1 on invalid input; no logging or errno contract.
// Leading zeros are allowed. Optional port receives host byte order only on success;
// pass NULL to validate only. A NULL text is invalid. Caller owns both arguments.
int parse_port(const char *text, unsigned short *port);

#endif // _COMMON_H
