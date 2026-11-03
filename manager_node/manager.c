#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include "common_srv.h"
#include "manager.h"
#include "common.h"
#include "srv_addr_arr.h"

// ************************ PER-CONNECTION THREAD CONTEXT
// Each thread owns its context and socket. The registry is borrowed and shared
// for the manager's lifetime; its API synchronizes registry operations internally.
typedef struct connection_context {
    int client_socket;
    struct sockaddr_in client_address;
    srv_addr_arr *worker_registry;
} connection_context;
// ******************************************************************************************


// ********************************************************************
// ************* WORKER REGISTRATION
// The caller has consumed W (worker identification) and retains ownership of
// the socket and registry. K acknowledges that the worker has been registered.
static void handle_worker_registration(int worker_socket,
                                       unsigned int worker_ip_in_network_order,
                                       srv_addr_arr *worker_registry) {
    struct in_addr worker_address = { .s_addr = worker_ip_in_network_order };
    char worker_ip[INET_ADDRSTRLEN];
    // Use a local buffer because multiple registration threads can log at once.
    if (inet_ntop(AF_INET, &worker_address, worker_ip, sizeof(worker_ip)) == NULL) {
        snprintf(worker_ip, sizeof(worker_ip), "unknown");
    }
    printf("[MANAGER] Registration requested by worker at %s; waiting for its task port.\n",
           worker_ip);

    // The connection supplies the IP, but the worker announces its task server
    // port separately. The registry requires both values in network byte order.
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

    // Registration precedes confirmation. If sending fails, the entry remains:
    // the supplied registry API has no operation to remove a registered worker.
    const char registration_confirmation = 'K';
    if (send_all(worker_socket, &registration_confirmation,
                 sizeof(registration_confirmation)) < 0) {
        perror("[MANAGER] Failed to send worker registration confirmation");
        return;
    }
    printf("[MANAGER] Registration confirmation sent to worker at %s:%u.\n",
           worker_ip, (unsigned int) ntohs(worker_port_in_network_order));
}
// ************* END OF WORKER REGISTRATION
// ********************************************************************


// ********************************************************************
// ************* RESERVED WORKER ADDRESSES
// Addresses are already in network byte order. INADDR_NONE is the existing
// protocol's failure marker; the client expects an IP before each port.
static int send_reserved_worker_addresses(int client_socket,
                                         srv_addr_arr *worker_registry,
                                         int worker_count,
                                         const int *reserved_worker_ids) {
    const unsigned int unavailable_address = INADDR_NONE;
    for (int index = 0; index < worker_count; index++) {
        unsigned int worker_ip_in_network_order;
        unsigned short worker_port_in_network_order;
        int worker_id = reserved_worker_ids[index];
        if (srv_addr_arr_get(worker_registry, worker_id,
                             &worker_ip_in_network_order,
                             &worker_port_in_network_order) < 0) {
            fprintf(stderr, "[MANAGER] Cannot read address for worker %d (client socket %d).\n",
                    worker_id, client_socket);
            if (send_all(client_socket, &unavailable_address,
                         sizeof(unavailable_address)) < 0) {
                perror("[MANAGER] Failed to send unavailable worker address");
                return -1;
            }
            // INADDR_NONE ends the reply; the caller releases the entire reservation.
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
// ************* END OF RESERVED WORKER ADDRESSES
// ********************************************************************


// ************************ WAITING FOR THE RESERVATION OWNER
static void wait_for_reservation_owner(int client_socket) {
    // The client keeps this connection open for the lifetime of its job.
    // Unexpected data is not a completion signal; only connection termination
    // ends ownership. Read one byte at a time so receive_all only retries EINTR.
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
// ******************************************************************************************


// ************************ RELEASING RESERVED WORKERS
static void release_reserved_workers(int client_socket,
                                     srv_addr_arr *worker_registry,
                                     int worker_count,
                                     const int *reserved_worker_ids) {
    // Release changes availability, not registration: later clients can reserve
    // these workers again. The caller owns the array of registry identifiers.
    if (srv_addr_arr_free(worker_registry, worker_count, reserved_worker_ids) < 0) {
        fprintf(stderr, "[MANAGER] Failed to release %d workers for client socket %d.\n",
                worker_count, client_socket);
        return;
    }
    printf("[MANAGER] Released %d workers for client socket %d; available for new reservations.\n",
           worker_count, client_socket);
}
// ******************************************************************************************


// ********************************************************************
// ************* WORKER RESERVATION LIFECYCLE
// The caller has consumed M (Master) and owns the connection. Unlike registration,
// a successful reservation remains associated with this connection until job end.
static void handle_worker_reservation(int client_socket, srv_addr_arr *worker_registry) {
    // The reservation count is a 32-bit field in network byte order.
    uint32_t worker_count_in_network_order;
    ssize_t received_bytes = receive_all(client_socket, &worker_count_in_network_order,
                                        sizeof(worker_count_in_network_order));
    if (received_bytes != sizeof(worker_count_in_network_order)) {
        fprintf(stderr, "[MANAGER] Incomplete reservation request on client socket %d (received %zd bytes).\n",
                client_socket, received_bytes);
        return;
    }
    // Allow ample capacity while bounding the per-request VLA to 1024 * sizeof(int)
    // bytes (4 KiB on the current platform). This is a local resource policy, not
    // a TCP limit or a guarantee that workers are available.
    const uint32_t maximum_worker_count = 1024;
    uint32_t decoded_worker_count = ntohl(worker_count_in_network_order);
    // Validate before narrowing to int: negative wire values decode above the limit.
    if (decoded_worker_count == 0 || decoded_worker_count > maximum_worker_count) {
        fprintf(stderr, "[MANAGER] Reservation rejected for client socket %d: worker count %u is outside 1..%u.\n",
                client_socket, (unsigned int) decoded_worker_count,
                (unsigned int) maximum_worker_count);
        const unsigned int unavailable_address = INADDR_NONE;
        if (send_all(client_socket, &unavailable_address, sizeof(unavailable_address)) < 0) {
            perror("[MANAGER] Failed to send invalid worker count rejection");
        }
        return;
    }
    int requested_worker_count = (int) decoded_worker_count;
    printf("[MANAGER] Client socket %d requested %d workers.\n",
           client_socket, requested_worker_count);

    int reserved_worker_ids[requested_worker_count];
    if (srv_addr_arr_alloc(worker_registry, requested_worker_count, reserved_worker_ids) < 0) {
        printf("[MANAGER] Reservation denied for client socket %d: cannot reserve %d workers.\n",
               client_socket, requested_worker_count);
        const unsigned int unavailable_address = INADDR_NONE;
        if (send_all(client_socket, &unavailable_address,
                     sizeof(unavailable_address)) < 0) {
            perror("[MANAGER] Failed to send reservation denial");
        }
        return;
    }
    printf("[MANAGER] Reserved %d workers for client socket %d.\n",
           requested_worker_count, client_socket);

    // Hold the reservation only after sending every endpoint successfully.
    // Lookup or send failure still requires releasing all reserved workers.
    if (send_reserved_worker_addresses(client_socket, worker_registry,
                                       requested_worker_count, reserved_worker_ids) == 0) {
        wait_for_reservation_owner(client_socket);
    }
    release_reserved_workers(client_socket, worker_registry,
                             requested_worker_count, reserved_worker_ids);
}
// ************* END OF WORKER RESERVATION LIFECYCLE
// ********************************************************************


// ********************************************************************
// ************* CONNECTION REQUEST DISPATCH
// One connection carries one request. Registration finishes immediately, while
// reservation keeps this thread occupied until the client's job ends.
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
        case 'W': // for Worker
            handle_worker_registration(connection->client_socket,
                                       connection->client_address.sin_addr.s_addr,
                                       connection->worker_registry);
            break;
        case 'M': // for Master
            handle_worker_reservation(connection->client_socket,
                                      connection->worker_registry);
            break;
        default:
            fprintf(stderr, "[MANAGER] Unknown request identifier 0x%02x on client socket %d; expected W or M.\n",
                    (unsigned int) (unsigned char) request_type, connection->client_socket);
            break;
    }

    // Both service helpers borrow the connection; the handler owns its cleanup.
    close(connection->client_socket);
    free(connection);
    if (request_type == 'W') {
        printf("[MANAGER] Worker registration connection closed.\n");
    } else {
        printf("[MANAGER] Client request connection closed.\n");
    }
    return NULL;
}
// ************* END OF CONNECTION REQUEST DISPATCH
// ********************************************************************


// ************************ STARTING A CONNECTION THREAD
static void start_connection_thread(int client_socket,
                                    const struct sockaddr_in *client_address,
                                    srv_addr_arr *worker_registry,
                                    const pthread_attr_t *thread_attributes) {
    // Copy the address: accept() reuses its local storage on the next iteration.
    // On successful thread creation, ownership of the context and socket passes
    // to the handler. Until then, this function owns both resources.
    connection_context *connection = malloc(sizeof(*connection));
    if (connection == NULL) {
        perror("[MANAGER] Failed to allocate connection context");
        close(client_socket);
        return;
    }
    connection->client_socket = client_socket;
    connection->client_address = *client_address;
    connection->worker_registry = worker_registry;

    pthread_t connection_thread;
    int thread_error = pthread_create(&connection_thread, thread_attributes,
                                      handle_client_connection, connection);
    if (thread_error != 0) {
        // pthread_create returns its error code directly, without setting errno.
        fprintf(stderr, "[MANAGER] Failed to create connection thread for client socket %d: %s.\n",
                client_socket, strerror(thread_error));
        close(client_socket);
        free(connection);
        return;
    }
}
// ******************************************************************************************


// ************************ CONFIGURING DETACHED THREADS
// Return 0 with initialized detached attributes owned by the caller, or -1.
// Failed initialization must not be followed by configuration or destruction.
static int initialize_thread_attributes(pthread_attr_t *thread_attributes) {
    // Detached threads release their runtime resources when they exit, so the
    // accept loop does not need to join long-lived reservation threads.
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
// ******************************************************************************************


// ********************************************************************
// ************* ACCEPTING CLIENT CONNECTIONS
static int serve_client_connections(int listening_socket, srv_addr_arr *worker_registry) {
    pthread_attr_t thread_attributes;
    if (initialize_thread_attributes(&thread_attributes) < 0) {
        return 1;
    }

    while (1) {
        struct sockaddr_in client_address;
        // accept() writes the address length, so reset it for every connection.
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
        printf("[MANAGER] Client connected from %s:%u.\n",
               inet_ntoa(client_address.sin_addr), (unsigned int) ntohs(client_address.sin_port));
        start_connection_thread(client_socket, &client_address, worker_registry,
                                &thread_attributes);
    }
}
// ************* END OF ACCEPTING CLIENT CONNECTIONS
// ********************************************************************



// ************* MANAGER STARTUP
int main(int argument_count, char *arguments[]) {
    if (argument_count != 2) {
        fprintf(stderr, "[MANAGER] Usage: %s port\n", arguments[0]);
        return 1;
    }

    // The supplied registry has no destructor. It lives until process exit,
    // including while detached threads are handling active reservations.
    // TODO: Check registry creation for NULL before starting to accept clients.
    // TODO: Add registry destruction after coordinating service-thread shutdown
    // when the protected registry API supports it; it currently has no destructor.
    srv_addr_arr *worker_registry = srv_addr_arr_create();
    // Preserve the existing atoi-based port interpretation in this refactor.
    // TODO: Replace atoi with checked parsing and validate the range 0..65535;
    // invalid text, negative values, and overflow must not silently select another port.
    unsigned short requested_port = atoi(arguments[1]);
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
// ********************************************************************
