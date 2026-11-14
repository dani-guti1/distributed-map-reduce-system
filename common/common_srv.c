// Server socket helpers. create_socket_srv was supplied by the course;
// accept_connection was added.

#include <sys/socket.h>
#include <netinet/in.h>
#include <stdio.h>
#include <unistd.h>
#include "common_srv.h"
#include <errno.h>

int accept_connection(int listening_socket, struct sockaddr *client_address,
                      socklen_t *client_address_size) {
    socklen_t address_capacity = client_address_size != NULL ? *client_address_size : 0;
    int client_socket;
    do {
        // accept may modify the length even when an attempt does not succeed.
        if (client_address_size != NULL) {
            *client_address_size = address_capacity;
        }
        client_socket = accept(listening_socket, client_address, client_address_size);
    } while (client_socket < 0 && errno == EINTR);
    return client_socket;
}

int create_socket_srv(unsigned short req_port, unsigned short *alloc_port) {
    int s;
    struct sockaddr_in addr;
    unsigned int td=sizeof(addr);
    int opcion=1;

    if ((s=socket(PF_INET, SOCK_STREAM, IPPROTO_TCP)) < 0) {
        perror("Could not create server socket"); return -1;
    }

    // Allow reusing the port immediately when the server restarts.
    if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opcion, sizeof(opcion))<0){
        perror("Could not enable address reuse"); close(s); return -1;
    }

    // Bind to the requested port on every local address (0: the OS chooses).
    addr.sin_addr.s_addr=INADDR_ANY;
    addr.sin_port=htons(req_port);
    addr.sin_family=PF_INET;
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("Could not bind server socket"); close(s); return -1;
    }

    // Report the assigned port, in network byte order, if requested.
    if (alloc_port) {
        if (getsockname(s, (struct sockaddr *) &addr, &td)<0) {
            perror("Could not read assigned port"); close(s); return -1;
        }
        *alloc_port = addr.sin_port;
    }

    // Up to 5 connections may wait to be accepted.
    if (listen(s, 5) < 0) {
        perror("Could not listen on server socket"); close(s); return -1;
    }
    return s;
}
