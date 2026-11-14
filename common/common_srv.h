// Server socket helpers, used by the manager and the workers.
// create_socket_srv was supplied by the course; accept_connection was added.

#ifndef _COMMON_SRV_H
#define _COMMON_SRV_H        1

#include <sys/socket.h>

// Accept a connection, retrying EINTR and restoring the address buffer capacity.
// Use valid address/length pointers as for accept, or NULL/NULL to omit the peer.
// Return an owned connected descriptor, or -1 with accept's errno on other errors.
// The caller owns the listener and address storage; this function logs nothing.
int accept_connection(int listening_socket, struct sockaddr *client_address,
                      socklen_t *client_address_size);

// Create a listening TCP socket bound to a port. Two modes:
//    - req_port 0 lets the OS choose the port, which is returned in
//      alloc_port in network byte order.
//    - A nonzero req_port, in host byte order, requests that port;
//      alloc_port may then be NULL.
// Return the socket, or -1 after printing the error.
int create_socket_srv(unsigned short req_port, unsigned short *alloc_port);

#endif // _COMMON_SRV_H
