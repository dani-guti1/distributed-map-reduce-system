// Client socket helpers: create a TCP socket and connect it to a server.
// Supplied by the course.

#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>

// Shared by both public functions: create a socket and connect to the server.
static int create_socket_cln(const struct sockaddr *dir, int dirlen) {
    int s;
    if ((s=socket(PF_INET, SOCK_STREAM, IPPROTO_TCP)) < 0) {
        perror("Could not create client socket"); return -1;
    }
    if (connect(s, dir, dirlen) < 0) {
        perror("Could not connect to server"); close(s); return -1;
    }
    return s;
}
// Resolve the server name, then create a socket and connect to it.
int create_socket_cln_by_name(const char *host, const char *port) {
    // IPv4 only.
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res;
    // getaddrinfo reports its own error code rather than setting errno.
    int lookup_error = getaddrinfo(host, port, &hints, &res);
    if (lookup_error != 0) {
        fprintf(stderr, "Could not resolve server %s:%s: %s\n",
                host, port, gai_strerror(lookup_error));
        return -1;
    }
    int s=create_socket_cln(res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    return s;
}
// Create a socket and connect to an IP and port given in network byte order.
int create_socket_cln_by_addr(unsigned int ip, unsigned short port) {
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_port=port, .sin_addr={ip}};
    return create_socket_cln((struct sockaddr *)&addr, sizeof(addr));
}
