// Manager node: keeps the registry of available workers and lends them to map
// clients. Every connection is served by its own detached thread and carries
// exactly one request: a worker registration or a worker reservation.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "common_srv.h"
#include "manager.h"
#include "srv_addr_arr.h"

// Write a dotted IPv4 address into the caller's buffer, or "unknown" on failure.
// inet_ntoa would return a static buffer shared by every thread, and connection
// threads log concurrently, so each caller supplies its own storage.
static void format_ipv4_address(struct in_addr address, char text[INET_ADDRSTRLEN]) {
    if (inet_ntop(AF_INET, &address, text, INET_ADDRSTRLEN) == NULL) {
        snprintf(text, INET_ADDRSTRLEN, "unknown");
    }
}

// ---------------------------------------------------------------------------
// Worker registration
// ---------------------------------------------------------------------------

// The caller has already consumed the request byte and keeps the socket.
static void handle_worker_registration(int worker_socket,
                                       unsigned int worker_ip_in_network_order,
                                       srv_addr_arr *worker_registry) {
    struct in_addr worker_address = { .s_addr = worker_ip_in_network_order };
    char worker_ip[INET_ADDRSTRLEN];
    format_ipv4_address(worker_address, worker_ip);
    printf("[MANAGER] Registration requested by worker at %s; waiting for its task port.\n",
           worker_ip);

    // The IP comes from the connection itself, but the port the worker listens
    // on for tasks is not the one it connected from, so the worker sends it.
    unsigned short worker_port_in_network_order;
    ssize_t received_bytes = receive_all(worker_socket, &worker_port_in_network_order,
                                        sizeof(worker_port_in_network_order));
    if (received_bytes != sizeof(worker_port_in_network_order)) {
        if (received_bytes < 0) {
            perror("[MANAGER] Failed to receive worker task port");
        } else {
            fprintf(stderr,
                    "[MANAGER] Incomplete registration from %s: received %zd of %zu port bytes.\n",
                    worker_ip, received_bytes, sizeof(worker_port_in_network_order));
        }
        return;
    }

    if (worker_port_in_network_order == 0) {
        fprintf(stderr, "[MANAGER] Registration rejected for worker at %s: task port must not be zero.\n",
                worker_ip);
        return;
    }

    printf("[MANAGER] Task endpoint received: %s:%u; adding worker to registry.\n",
           worker_ip, (unsigned int) ntohs(worker_port_in_network_order));

    if (srv_addr_arr_add(worker_registry, worker_ip_in_network_order,
                         worker_port_in_network_order) == -1) {
        fprintf(stderr, "[MANAGER] Failed to register worker at %s:%u.\n",
                worker_ip, (unsigned int) ntohs(worker_port_in_network_order));
        return;
    }
    printf("[MANAGER] Worker registered at %s:%u; sending confirmation.\n",
           worker_ip, (unsigned int) ntohs(worker_port_in_network_order));

    // If this send fails the worker stays registered anyway: the supplied
    // registry API has no operation to remove an entry.
    const char registration_confirmation = MANAGER_REGISTRATION_CONFIRMED;
    if (send_all(worker_socket, &registration_confirmation,
                 sizeof(registration_confirmation)) < 0) {
        perror("[MANAGER] Failed to send worker registration confirmation");
        return;
    }
    printf("[MANAGER] Registration confirmation sent to worker at %s:%u.\n",
           worker_ip, (unsigned int) ntohs(worker_port_in_network_order));
}

// ---------------------------------------------------------------------------
// Worker reservation
//
// A map client asks for N workers, receives their task endpoints and keeps the
// connection open while its job runs. The workers stay reserved until that
// connection closes, and are then released for other clients.
// ---------------------------------------------------------------------------

// The denial marker takes the place of a worker IP; no port follows it.
static void send_reservation_denial(int client_socket) {
    const unsigned int denial_marker = MANAGER_RESERVATION_DENIED;
    if (send_all(client_socket, &denial_marker, sizeof(denial_marker)) < 0) {
        perror("[MANAGER] Failed to send reservation denial");
    }
}

// Send an IP and a port per reserved worker, both already in network byte
// order as the registry stores them. Return 0 after the last endpoint, or -1.
static int send_reserved_worker_addresses(int client_socket,
                                         const srv_addr_arr *worker_registry,
                                         int worker_count,
                                         const int *reserved_worker_ids) {
    for (int index = 0; index < worker_count; index++) {
        unsigned int worker_ip_in_network_order;
        unsigned short worker_port_in_network_order;
        int worker_id = reserved_worker_ids[index];
        if (srv_addr_arr_get(worker_registry, worker_id,
                             &worker_ip_in_network_order,
                             &worker_port_in_network_order) < 0) {
            fprintf(stderr, "[MANAGER] Cannot read address for worker %d (client socket %d).\n",
                    worker_id, client_socket);
            // Endpoints may already have been sent; the denial tells the client
            // to discard the whole reply.
            send_reservation_denial(client_socket);
            return -1;
        }

        if (send_all(client_socket, &worker_ip_in_network_order,
                     sizeof(worker_ip_in_network_order)) < 0) {
            perror("[MANAGER] Failed to send reserved worker IP");
            return -1;
        }
        if (send_all(client_socket, &worker_port_in_network_order,
                     sizeof(worker_port_in_network_order)) < 0) {
            perror("[MANAGER] Failed to send reserved worker port");
            return -1;
        }
        printf("[MANAGER] Address sent for worker %d (task port %u, client socket %d).\n",
               worker_id, (unsigned int) ntohs(worker_port_in_network_order), client_socket);
    }
    return 0;
}

// Block until the client closes the connection, which marks the end of its job.
// Stray data is not treated as a completion signal. Reading one byte at a time
// keeps receive_all from waiting for more data than the client sends.
static void wait_for_reservation_owner(int client_socket) {
    printf("[MANAGER] Reservation held for client socket %d; waiting for job end.\n",
           client_socket);
    while (1) {
        char client_message;
        ssize_t received_bytes = receive_all(client_socket, &client_message,
                                            sizeof(client_message));
        if (received_bytes == 0) {
            printf("[MANAGER] Client socket %d disconnected; releasing its reservation.\n",
                   client_socket);
            return;
        }
        if (received_bytes < 0) {
            perror("[MANAGER] Reservation wait failed; releasing reserved workers");
            return;
        }
        fprintf(stderr, "[MANAGER] Unexpected data from client socket %d; retaining reservation and waiting for disconnect.\n",
                client_socket);
    }
}

// Releasing changes availability, not registration: the workers can be
// reserved again by later clients.
static void release_reserved_workers(int client_socket,
                                     srv_addr_arr *worker_registry,
                                     int worker_count,
                                     const int *reserved_worker_ids) {
    if (srv_addr_arr_free(worker_registry, worker_count, reserved_worker_ids) < 0) {
        fprintf(stderr, "[MANAGER] Failed to release %d workers for client socket %d.\n",
                worker_count, client_socket);
        return;
    }
    printf("[MANAGER] Released %d workers for client socket %d; available for new reservations.\n",
           worker_count, client_socket);
}

// The caller has already consumed the request byte and keeps the socket.
static void handle_worker_reservation(int client_socket, srv_addr_arr *worker_registry) {
    uint32_t worker_count_in_network_order;
    ssize_t received_bytes = receive_all(client_socket, &worker_count_in_network_order,
                                        sizeof(worker_count_in_network_order));
    if (received_bytes != sizeof(worker_count_in_network_order)) {
        fprintf(stderr, "[MANAGER] Incomplete reservation request on client socket %d (received %zd bytes).\n",
                client_socket, received_bytes);
        return;
    }

    // A local policy that bounds the identifier array below to 4 KiB of stack.
    const uint32_t maximum_worker_count = 1024;
    uint32_t decoded_worker_count = ntohl(worker_count_in_network_order);
    // Validate before narrowing to int: negative wire values decode above the limit.
    if (decoded_worker_count == 0 || decoded_worker_count > maximum_worker_count) {
        fprintf(stderr, "[MANAGER] Reservation rejected for client socket %d: worker count %u is outside 1..%u.\n",
                client_socket, (unsigned int) decoded_worker_count,
                (unsigned int) maximum_worker_count);
        send_reservation_denial(client_socket);
        return;
    }
    int requested_worker_count = (int) decoded_worker_count;
    printf("[MANAGER] Client socket %d requested %d workers.\n",
           client_socket, requested_worker_count);

    int reserved_worker_ids[requested_worker_count];
    if (srv_addr_arr_alloc(worker_registry, requested_worker_count, reserved_worker_ids) < 0) {
        printf("[MANAGER] Reservation denied for client socket %d: cannot reserve %d workers.\n",
               client_socket, requested_worker_count);
        send_reservation_denial(client_socket);
        return;
    }
    printf("[MANAGER] Reserved %d workers for client socket %d.\n",
           requested_worker_count, client_socket);

    // Hold the workers only if the client received every endpoint; release
    // them in every case once the reservation is over.
    if (send_reserved_worker_addresses(client_socket, worker_registry,
                                       requested_worker_count, reserved_worker_ids) == 0) {
        wait_for_reservation_owner(client_socket);
    }
    release_reserved_workers(client_socket, worker_registry,
                             requested_worker_count, reserved_worker_ids);
}

// ---------------------------------------------------------------------------
// Client connections
// ---------------------------------------------------------------------------

// Each thread owns its context and socket. The registry is shared by every
// thread for the manager's lifetime; its API synchronizes access internally.
typedef struct connection_context {
    int client_socket;
    struct sockaddr_in client_address;
    srv_addr_arr *worker_registry;
} connection_context;

// Thread entry point. Registration finishes immediately, while a reservation
// keeps this thread busy until the client's job ends.
static void *handle_client_connection(void *argument) {
    connection_context *connection = argument;
    char request_type;
    ssize_t received_bytes = receive_all(connection->client_socket, &request_type,
                                        sizeof(request_type));
    if (received_bytes != sizeof(request_type)) {
        if (received_bytes != 0) {
            perror("[MANAGER] Failed to receive request identifier");
        } else {
            printf("[MANAGER] Client socket %d disconnected before sending a request.\n",
                   connection->client_socket);
        }
        close(connection->client_socket);
        free(connection);
        return NULL;
    }
    printf("[MANAGER] Request identifier received: %c.\n", request_type);

    switch (request_type) {
        case MANAGER_REQUEST_WORKER_REGISTRATION:
            handle_worker_registration(connection->client_socket,
                                       connection->client_address.sin_addr.s_addr,
                                       connection->worker_registry);
            break;
        case MANAGER_REQUEST_WORKER_RESERVATION:
            handle_worker_reservation(connection->client_socket,
                                      connection->worker_registry);
            break;
        default:
            fprintf(stderr, "[MANAGER] Unknown request identifier 0x%02x on client socket %d; expected W or M.\n",
                    (unsigned int) (unsigned char) request_type, connection->client_socket);
            break;
    }

    close(connection->client_socket);
    free(connection);
    if (request_type == MANAGER_REQUEST_WORKER_REGISTRATION) {
        printf("[MANAGER] Worker registration connection closed.\n");
    } else {
        printf("[MANAGER] Client request connection closed.\n");
    }
    return NULL;
}

// Hand the accepted socket to a new thread. Once the thread starts, it owns the
// socket and the context; if starting it fails, both are released here.
static void start_connection_thread(int client_socket,
                                    const struct sockaddr_in *client_address,
                                    srv_addr_arr *worker_registry,
                                    const pthread_attr_t *thread_attributes) {
    connection_context *connection = malloc(sizeof(*connection));
    if (connection == NULL) {
        perror("[MANAGER] Failed to allocate connection context");
        close(client_socket);
        return;
    }
    connection->client_socket = client_socket;
    // Copy the address: the accept loop reuses its storage for the next client.
    connection->client_address = *client_address;
    connection->worker_registry = worker_registry;

    pthread_t connection_thread;
    int thread_error = pthread_create(&connection_thread, thread_attributes,
                                      handle_client_connection, connection);
    if (thread_error != 0) {
        // pthread functions return their error code instead of setting errno.
        fprintf(stderr, "[MANAGER] Failed to create connection thread for client socket %d: %s.\n",
                client_socket, strerror(thread_error));
        close(client_socket);
        free(connection);
    }
}

// Detached threads release their resources when they exit, so the accept loop
// never has to join long-lived reservation threads. Return 0 with attributes
// the caller must destroy, or -1 with nothing left to clean up.
static int initialize_thread_attributes(pthread_attr_t *thread_attributes) {
    int attribute_error = pthread_attr_init(thread_attributes);
    if (attribute_error != 0) {
        fprintf(stderr, "[MANAGER] Failed to initialize thread attributes: %s.\n",
                strerror(attribute_error));
        return -1;
    }

    attribute_error = pthread_attr_setdetachstate(thread_attributes, PTHREAD_CREATE_DETACHED);
    if (attribute_error != 0) {
        fprintf(stderr, "[MANAGER] Failed to configure detached threads: %s.\n",
                strerror(attribute_error));
        int destroy_error = pthread_attr_destroy(thread_attributes);
        if (destroy_error != 0) {
            fprintf(stderr, "[MANAGER] Failed to destroy thread attributes after configuration failure: %s.\n",
                    strerror(destroy_error));
        }
        return -1;
    }
    return 0;
}

// Accept clients forever, one thread each. Return 1 only if setup or accept fails.
static int serve_client_connections(int listening_socket, srv_addr_arr *worker_registry) {
    pthread_attr_t thread_attributes;
    if (initialize_thread_attributes(&thread_attributes) < 0) {
        return 1;
    }

    while (1) {
        struct sockaddr_in client_address;
        // accept() overwrites the length, so reset it for every connection.
        socklen_t client_address_size = sizeof(client_address);
        int client_socket = accept_connection(listening_socket,
                                              (struct sockaddr *) &client_address,
                                              &client_address_size);
        if (client_socket < 0) {
            perror("[MANAGER] Failed to accept client connection");
            int destroy_error = pthread_attr_destroy(&thread_attributes);
            if (destroy_error != 0) {
                fprintf(stderr, "[MANAGER] Failed to destroy thread attributes after accept failure: %s.\n",
                        strerror(destroy_error));
            }
            return 1;
        }
        char client_ip[INET_ADDRSTRLEN];
        format_ipv4_address(client_address.sin_addr, client_ip);
        printf("[MANAGER] Client connected from %s:%u.\n",
               client_ip, (unsigned int) ntohs(client_address.sin_port));
        start_connection_thread(client_socket, &client_address, worker_registry,
                                &thread_attributes);
    }
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "[MANAGER] Usage: %s port\n", argv[0]);
        return 1;
    }

    unsigned short requested_port;
    if (parse_port(argv[1], &requested_port) < 0) {
        fprintf(stderr, "[MANAGER] Port must be decimal digits in the range 0..65535.\n");
        return 1;
    }

    // TODO: Destroy the registry after coordinating service-thread shutdown. Not
    // possible yet: the protected srv_addr_arr API provides no destructor, so the
    // registry lives until process exit.
    srv_addr_arr *worker_registry = srv_addr_arr_create();
    if (worker_registry == NULL) {
        fprintf(stderr, "[MANAGER] Failed to create worker registry.\n");
        return 1;
    }
    int listening_socket = create_socket_srv(requested_port, NULL);
    if (listening_socket < 0) {
        fprintf(stderr, "[MANAGER] Failed to initialize listening socket for requested port %u.\n",
                (unsigned int) requested_port);
        return 1;
    }
    printf("[MANAGER] Listening socket ready (requested port %u); accepting client connections.\n",
           (unsigned int) requested_port);

    int exit_status = serve_client_connections(listening_socket, worker_registry);
    close(listening_socket);
    return exit_status;
}
