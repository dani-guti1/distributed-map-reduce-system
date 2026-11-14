// Client socket helpers: create a TCP socket and connect it to a server.
// Used by the master and the workers. Supplied by the course.

#ifndef _COMMON_CLN_H
#define _COMMON_CLN_H        1

// Resolve the server name, then create a socket and connect to it.
int create_socket_cln_by_name(const char *host, const char *port);

// Create a socket and connect to an IP and port given in network byte order.
int create_socket_cln_by_addr(unsigned int ip, unsigned short port);

#endif // _COMMON_CLN_H

