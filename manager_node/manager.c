#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <pthread.h>
#include "common_srv.h"
#include "manager.h"
#include "common.h"
#include "srv_addr_arr.h"




// información que se la pasa el thread creado
typedef struct thread_info {
    int socket; // socket de conexion cliente-servidor
    struct sockaddr_in client_addr; // direccion IP y puerto del cliente

} thread_info;


srv_addr_arr *workers_list; // declaro afuera para que sea una variable global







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
    ssize_t received_bytes = recv(worker_socket, &worker_port_in_network_order,
                                 sizeof(worker_port_in_network_order), MSG_WAITALL);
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
    if (write(worker_socket, &registration_confirmation,
              sizeof(registration_confirmation)) != sizeof(registration_confirmation)) {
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
            if (write(client_socket, &unavailable_address,
                      sizeof(unavailable_address)) != sizeof(unavailable_address)) {
                perror("[MANAGER] Failed to send unavailable worker address");
                return -1;
            }
            continue;
        }

        if (write(client_socket, &worker_ip_in_network_order,
                  sizeof(worker_ip_in_network_order)) != sizeof(worker_ip_in_network_order)) {
            perror("[MANAGER] Failed to send reserved worker IP");
            return -1;
        }
        if (write(client_socket, &worker_port_in_network_order,
                  sizeof(worker_port_in_network_order)) != sizeof(worker_port_in_network_order)) {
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
    // Preserve the existing one-read contract, including unexpected data/errors.
    printf("[MANAGER] Reservation held for client socket %d; waiting for job end.\n",
           client_socket);
    char client_message;
    ssize_t received_bytes = recv(client_socket, &client_message, sizeof(client_message), 0);
    if (received_bytes == 0) {
        printf("[MANAGER] Client socket %d disconnected; releasing its reservation.\n",
               client_socket);
    } else if (received_bytes < 0) {
        perror("[MANAGER] Reservation wait failed; releasing reserved workers");
    } else {
        fprintf(stderr, "[MANAGER] Unexpected data from client socket %d; ending reservation wait.\n",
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
    int requested_worker_count;
    // The existing client sends this count in host byte order. Keep compatibility;
    // converting it requires a coordinated protocol change in map.c.
    ssize_t received_bytes = recv(client_socket, &requested_worker_count,
                                 sizeof(requested_worker_count), MSG_WAITALL);
    if (received_bytes != sizeof(requested_worker_count)) {
        fprintf(stderr, "[MANAGER] Incomplete reservation request on client socket %d (received %zd bytes).\n",
                client_socket, received_bytes);
        return;
    }
    printf("[MANAGER] Client socket %d requested %d workers.\n",
           client_socket, requested_worker_count);

    int reserved_worker_ids[requested_worker_count];
    if (srv_addr_arr_alloc(worker_registry, requested_worker_count, reserved_worker_ids) < 0) {
        printf("[MANAGER] Reservation denied for client socket %d: cannot reserve %d workers.\n",
               client_socket, requested_worker_count);
        const unsigned int unavailable_address = INADDR_NONE;
        if (write(client_socket, &unavailable_address,
                  sizeof(unavailable_address)) != sizeof(unavailable_address)) {
            perror("[MANAGER] Failed to send reservation denial");
        }
        return;
    }
    printf("[MANAGER] Reserved %d workers for client socket %d.\n",
           requested_worker_count, client_socket);

    if (send_reserved_worker_addresses(client_socket, worker_registry,
                                       requested_worker_count, reserved_worker_ids) < 0) {
        return;
    }
    wait_for_reservation_owner(client_socket);
    release_reserved_workers(client_socket, worker_registry,
                             requested_worker_count, reserved_worker_ids);
}
// ************* END OF WORKER RESERVATION LIFECYCLE
// ********************************************************************


// ********************************************************************************************
// ************************************ FUNCION DEL THREAD ************************************
// ************************** SOLO RECIBE UNA PETICION POR CONEXION ***************************
// ********************************************************************************************
void *connection_handler(void *arg){
    char id;
    int res;
    thread_info *thinf = arg; // argumento recibido


    // ************** PRIMERO RECIBO EL IDENTIFICADOR PARA SABER QUE CLIENTE ES (MAESTRO O TRABAJADOR) Y QUE HACER **************
    if ((res=recv(thinf->socket, &id, sizeof(char), MSG_WAITALL))!=sizeof(char)) {
        if (res!=0) perror("[MANAGER] Failed to receive request identifier");
        close(thinf->socket);
        return NULL;
    }

    printf("[MANAGER] Request identifier received: %c.\n", id);
    



    // ************************ HANDLING A WORKER REGISTRATION REQUEST
    if (id == 'W') {
        handle_worker_registration(thinf->socket, thinf->client_addr.sin_addr.s_addr,
                                   workers_list);

        // Registration uses a short-lived connection. The handler releases its
        // resources after both successful and failed registration attempts.
        close(thinf->socket);
        free(thinf);
        printf("[MANAGER] Worker registration connection closed.\n");
        return NULL;
    }
    // ******************************************************************************************


    // ************************ HANDLING A WORKER RESERVATION REQUEST
    else if (id == 'M') {
        handle_worker_reservation(thinf->socket, workers_list);
        // The reservation helper borrows the connection; this handler owns it.
        printf("[MANAGER] Closing reservation connection for client socket %d.\n",
               thinf->socket);
        close(thinf->socket);
        free(thinf);
        return NULL;
    }
    // ******************************************************************************************


    // ***************** SI EL CLIENTE NO ES NINGUNA DE LAS DOS *****************
    else{
        fprintf(stderr, "[Manager] Error en el Identificador Recibido: %c. \nNo es ni Trabajador (W), ni Maestro (M)", id);
        close(thinf->socket);
        free(thinf);
        return NULL;
    }


    // ******* CODIGO COMUN FINAL ******** //

    close(thinf->socket);
    free(thinf);
    printf("AAAAAAAAAAAA conexión del cliente cerrada\n\n");
    return NULL;
}
// ********************************************************************************************
// ************************************ FUNCION DEL THREAD ************************************
// ************************** SOLO RECIBE UNA PETICION POR CONEXION ***************************
// ****************************************** -FIN- *******************************************
// ********************************************************************************************







int main(int argc, char *argv[]) {
    if (argc!=2) {
        fprintf(stderr, "Usage: %s port\n", argv[0]);
        return 1;
    }

    int s, s_conec;
    unsigned int addr_size;
    struct sockaddr_in clnt_addr;

    workers_list = srv_addr_arr_create(); // Creo la estructura que almacena la informacion de contacto de los trabajadores (srv_addr_arr *)

    // inicializa el socket y lo prepara para aceptar conexiones
    if ((s=create_socket_srv(atoi(argv[1]), NULL)) < 0) return 1;

    // prepara atributos adecuados para crear thread "detached"
    pthread_t thid;
    pthread_attr_t atrib_th;      // declara una estructura de atributos 
    pthread_attr_init(&atrib_th); // inicializa la estructura con valores por defecto
    pthread_attr_setdetachstate(&atrib_th, PTHREAD_CREATE_DETACHED); // modifica el atributo para que el hilo sea detached
    while(1) {
        addr_size=sizeof(clnt_addr); // inicializamos addr_size en cada vuelta del bucle porque accept() puede modificarla, y si no se inicializa de nuevo, la siguiente llamada a accept() va a tener basura del anterior. Por eso, por seguridad lo reinicializamos en cada vuelta para el correcto funcionamiento de la llamada a accept()
        // acepta la conexión
        if ((s_conec=accept(s, (struct sockaddr *)&clnt_addr, &addr_size))<0){
            perror("error en accept");
            close(s);
            return 1;
        }
        printf("[MANAGER] Client connected from %s:%u.\n",
                inet_ntoa(clnt_addr.sin_addr), (unsigned int) ntohs(clnt_addr.sin_port));
        // crea el thread de servicio
        thread_info *thinf = malloc(sizeof(thread_info)); // aquí, con este puntero a thread_info, se arregla el tema de que en la siguiente iteracion se sobreescriba, afectando así a todos los threads que lo tendrían comun y cambiado cada vez
        thinf->socket=s_conec;
        thinf->client_addr= clnt_addr;
        pthread_create(&thid, &atrib_th, connection_handler, thinf);
    }
    close(s); // cierra el socket general
    return 0;
}


