#include <stdio.h>
#include <stdlib.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <sys/stat.h>
#include "worker.h"
#include "manager.h"
#include "common.h"
#include "common_cln.h"
#include <string.h>
#include <netdb.h>
#include <sys/uio.h>
#include <dirent.h>
#include <limits.h>
#include <errno.h>

// ************* REPRESENTO CADA FICHERO DE ENTRADA Y SUS BLOQUES
typedef struct input_entry {
    // La ruta permite abrir el fichero; los bloques indican cuántas tareas aporta.
    char *path;
    int blocks;
} input_entry;
// ********************************************************************


// ************************ LIBERO LA LISTA DE FICHEROS DE ENTRADA
static void free_inputs(input_entry *files, size_t count) {
    // Cada ruta tiene su propia reserva de memoria.
    for (size_t i = 0; i < count; i++) free(files[i].path);
    free(files);
}
// ******************************************************************************************


// ********************************************************************
// ************* INCORPORO UN FICHERO A LA LISTA DE ENTRADA
static int add_input(input_entry **files, size_t *count, int *total,
                     const char *path, off_t size, int blocksize) {
    // Los ficheros vacíos no generan tareas.
    if (size == 0) return 0;
    // Redondeo hacia arriba para incluir el último bloque incompleto.
    off_t blocks = size / blocksize + (size % blocksize != 0);
    // Compruebo que el total siga siendo representable como int.
    if (blocks > INT_MAX - *total) {
        fprintf(stderr, "demasiados bloques de entrada\n");
        return -1;
    }
    // Conservo una copia de la ruta: el llamador puede liberar la original.
    char *copy = strdup(path);
    if (!copy) return -1;
    // Amplío la lista; si falla, libero únicamente la copia recién creada.
    input_entry *grown = realloc(*files, (*count + 1) * sizeof(**files));
    if (!grown) { free(copy); return -1; }
    // Registro el fichero y actualizo el número de ficheros y de tareas.
    *files = grown;
    grown[*count].path = copy;
    grown[*count].blocks = (int) blocks;
    (*count)++;
    *total += (int) blocks;
    return 0;
}
// ************* HASTA AQUI LA INCORPORACION DEL FICHERO
// ********************************************************************


// ************************ TRADUZCO UNA TAREA GLOBAL A FICHERO Y BLOQUE LOCAL
static const char *task_input(const input_entry *files, int task, int *block) {
    size_t i = 0;
    // Descuento los bloques de los ficheros anteriores hasta localizar la tarea.
    while (task >= files[i].blocks) task -= files[i++].blocks;
    // El resto es el bloque dentro del fichero: la numeración vuelve a cero.
    *block = task;
    return files[i].path;
}
// ******************************************************************************************


// *************************************************************************************
// ********************* RECOJO LOS FICHEROS QUE GENERARAN TAREAS **********************
// *************************************************************************************
static int collect_inputs(const char *path, int is_directory, int blocksize,
                          input_entry **files, size_t *count, int *total) {
    struct stat st;
    // Si la entrada es un fichero, lo incorporo directamente.
    if (!is_directory) {
        if (stat(path, &st) < 0) return -1;
        return add_input(files, count, total, path, st.st_size, blocksize);
    }
    // Si es un directorio, abro su listado sin recorrer subdirectorios.
    DIR *dir = opendir(path);
    if (!dir) { perror("opendir entrada"); return -1; }
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(dir)) != NULL) {
        // Descarto las referencias al propio directorio y a su padre.
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        // Construyo directorio/nombre, reservando también '/' y el terminador nulo.
        size_t length = strlen(path) + strlen(entry->d_name) + 2;
        char *full_path = malloc(length);
        if (!full_path) { result = -1; break; }
        snprintf(full_path, length, "%s/%s", path, entry->d_name);
        // Consulto el tipo y tamaño antes de decidir si genera tareas.
        if (stat(full_path, &st) < 0) {
            perror("stat entrada");
            result = -1;
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            // Solo incorporo ficheros regulares no vacíos y accesibles para lectura.
            if (access(full_path, R_OK) < 0) {
                perror("acceso a fichero de entrada");
                result = -1;
            } else {
                result = add_input(files, count, total, full_path, st.st_size, blocksize);
            }
        }
        // La lista conserva su propia copia; esta ruta temporal ya no hace falta.
        // Los subdirectorios y otros tipos de entrada no se incorporan.
        free(full_path);
        if (result < 0) break;
    }
    // Cierro el listado tanto al finalizar como si se interrumpió por un error.
    closedir(dir);
    return result;
}
// ************* HASTA AQUI LA RECOGIDA DE FICHEROS DE ENTRADA
// ********************************************************************


static int file_info(const char *f, int *is_reg_file, int *is_dir, int *is_readable, int *is_writable, int *is_executable, size_t *fsize) {
    struct stat st;
    if (stat(f, &st) == -1) return -1;
    if (is_reg_file) *is_reg_file = S_ISREG(st.st_mode);
    if (is_dir) *is_dir = S_ISDIR(st.st_mode);
    if (is_readable) *is_readable = access(f, R_OK) == 0;
    if (is_writable) *is_writable = access(f, W_OK) == 0;
    if (is_executable) *is_executable = access(f, X_OK) == 0;
    if (fsize) *fsize = st.st_size;
    return 0;
}

int mayor(int arr[], int tamano) {
    int mayor = arr[0];
    for (int i = 1; i < tamano; i++) {
        if (arr[i] > mayor) {
            mayor = arr[i];
        }
    }
    return mayor;
}

void eliminarElemento(int arr[], int *size, int elem) {
    
    int posicion;

    // Buscar la posicion del elemento
    for(posicion=0; posicion < *size && arr[posicion] != elem; posicion++);

    // Si no se encontro el elemento salir con error
    if(posicion == *size){
        fprintf(stderr, "error en eliminarElemento(): elemento no existe en el array\n"); 
        return; 
    }

    // Mover los elementos posteriores una posición hacia adelante
    for (int i = posicion; i < *size - 1; i++) {
        arr[i] = arr[i + 1];
    }

    // Reducir el tamaño del array
    (*size)--;
}

// ************************ ENVIO TODOS LOS BYTES SIN TERMINAR POR SIGPIPE
static int send_all(int socket, const void *data, size_t length) {
    const char *bytes = data;
    while (length > 0) {
        ssize_t sent = send(socket, bytes, length, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) return -1;
        bytes += sent;
        length -= sent;
    }
    return 0;
}
// ******************************************************************************************


// ********************************************************************
// ************* TASK TRANSMISSION
// Prepared task data borrows strings from configuration and the input list.
// Those owners must remain alive until transmission finishes.
struct map_task {
    const char *program;
    const char *input_file;
    const char *output_directory;
    int block_size;
    int block_index;
    int argument_count;
    char **arguments;
};

// Send the supplied task fields for initial assignments, new tasks and retries.
// The caller prepares the fields and owns task selection, socket cleanup and retries.
static int send_task(int worker_socket, const struct map_task *task) {
    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA ****************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_program = strlen(task->program) + 1; // para incluir el \n
    len_program = htonl(len_program); // lo paso a formato red
    if (send_all(worker_socket, &len_program, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el PROGRAMA"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA
    // no se usa & porque ya es un puntero
    if (send_all(worker_socket, task->program, strlen(task->program) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el PROGRAMA"); return -1;
    }
    // *****************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL FICHERO DE ENTRADA *************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_input_file = strlen(task->input_file) + 1; // para incluir el \n
    len_input_file = htonl(len_input_file); // lo paso a formato red
    if (send_all(worker_socket, &len_input_file, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el INPUT FILE"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL INPUT FILE
    // no se usa & porque ya es un puntero
    if (send_all(worker_socket, task->input_file, strlen(task->input_file) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el INPUT FILE"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL DIRECTORIO DE SALIDA *************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_output_dir = strlen(task->output_directory) + 1; // para incluir el \n
    len_output_dir = htonl(len_output_dir); // lo paso a formato red
    if (send_all(worker_socket, &len_output_dir, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el OUTPUT DIRECTORY"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL OUTPUT DIRECTORY
    // no se usa & porque ya es un puntero
    if (send_all(worker_socket, task->output_directory, strlen(task->output_directory) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el OUTPUT DIRECTORY"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL TAMANO DE BLOQUE ****************************
    int block_size_network_order = htonl(task->block_size); // lo paso a formato red
    if (send_all(worker_socket, &block_size_network_order, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del TAMANO DE BLOQUE"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NUMERO DE BLOQUE ****************************
    // Envío el bloque relativo al fichero, no el índice global de la tarea.
    int num_bloque = task->block_index;
    num_bloque = htonl(num_bloque); // lo paso a formato red
    if (send_all(worker_socket, &num_bloque, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE BLOQUE"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NÚMERO DE ARGUMENTOS DE PROGRAM *************
    int argument_count_network_order = htonl(task->argument_count); // lo paso a formato red
    if (send_all(worker_socket, &argument_count_network_order, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE ARGUMENTOS"); return -1;
    }
    // *********************************************************************************************



    // ************************ BUCLE DE ENVIO DE ARGUMENTOS ***************************************
    for(int i=0; i < task->argument_count; i++){
        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO ********************
        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
        int len_argumento = strlen(task->arguments[i]) + 1; // Include the terminating NUL.
        len_argumento = htonl(len_argumento); // lo paso a formato red
        if (send_all(worker_socket, &len_argumento, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el ARGUMENTO"); return -1;
        }
        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO
        // no se usa & porque ya es un puntero
        if (send_all(worker_socket, task->arguments[i], strlen(task->arguments[i]) + 1)<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el ARGUMENTO"); return -1;
        }
        // *****************************************************************************************
    }
    // *********************************************************************************************

    return 0;
}
// ************* END OF TASK TRANSMISSION
// ********************************************************************

// ********************************************************************
// ************* COMMAND-LINE CONFIGURATION

// Strings and the argument array borrow storage from argv for the whole run.
// The configuration owns no allocations and does not require cleanup.
struct map_config {
    const char *manager_host;
    const char *manager_port;
    int worker_count;
    int block_size;
    const char *input_path;
    int input_is_directory;
    const char *output_directory;
    const char *program_path;
    int program_argument_count;
    char **program_arguments;
};

// Preserve the existing type/access checks. Record the input type before
// inspecting the output directory, so directory input keeps its own state.
static int validate_map_paths(struct map_config *config) {
    int is_regular_file, is_directory, is_readable, is_writable, is_executable;
    int result = file_info(config->input_path, &is_regular_file, &is_directory,
                           &is_readable, NULL, NULL, NULL);
    if (result == -1 || (!is_regular_file && !is_directory) || !is_readable) {
        fprintf(stderr, "[MAP] Invalid input path: %s.\n", config->input_path);
        return -1;
    }
    config->input_is_directory = is_directory;

    result = file_info(config->output_directory, NULL, &is_directory,
                       NULL, &is_writable, NULL, NULL);
    if (result == -1 || !is_directory || !is_writable) {
        fprintf(stderr, "[MAP] Invalid output directory: %s.\n", config->output_directory);
        return -1;
    }

    result = file_info(config->program_path, &is_regular_file, NULL,
                       NULL, NULL, &is_executable, NULL);
    if (result == -1 || !is_regular_file || !is_executable) {
        fprintf(stderr, "[MAP] Invalid processing program: %s.\n", config->program_path);
        return -1;
    }
    return 0;
}

// Return 0 for a usable configuration or -1 after reporting invalid arguments.
// The caller must not use partially populated configuration on failure.
static int parse_map_arguments(int argc, char *argv[], struct map_config *config) {
    if (argc < 8) {
        fprintf(stderr, "[MAP] Usage: %s manager_host manager_port worker_count "
                "block_size input_path output_directory program [args...]\n", argv[0]);
        return -1;
    }

    config->manager_host = argv[1];
    config->manager_port = argv[2];
    // TODO: Replace atoi with checked conversion to reject trailing text and
    // out-of-range numbers; validation changes are deferred from this extraction.
    config->worker_count = atoi(argv[3]);
    config->block_size = atoi(argv[4]);
    config->input_path = argv[5];
    config->output_directory = argv[6];
    config->program_path = argv[7];
    // Arguments after the executable name belong to the processing program.
    config->program_argument_count = argc - 8;
    config->program_arguments = argv + 8;

    if (config->worker_count < 1) {
        fprintf(stderr, "[MAP] Invalid worker count: %s.\n", argv[3]);
        return -1;
    }
    if (config->block_size < 1) {
        fprintf(stderr, "[MAP] Invalid block size: %s.\n", argv[4]);
        return -1;
    }
    return validate_map_paths(config);
}

// ************* END OF COMMAND-LINE CONFIGURATION
// ********************************************************************

// ********************************************************************
// ************* WORKER RESERVATION REQUEST

// Return an open manager socket after the request writes, or -1 on failure.
// The caller must read the reply to learn whether the reservation was granted,
// then keep this socket open for the job; closing it releases the reservation.
static int request_worker_reservation(const struct map_config *config) {
    int manager_socket = create_socket_cln_by_name(config->manager_host,
                                                  config->manager_port);
    if (manager_socket < 0) {
        return -1;
    }

    printf("[MAP] Requesting %d workers from manager %s:%s.\n",
           config->worker_count, config->manager_host, config->manager_port);

    // The manager expects 'M' followed by a native-order int, unlike task fields.
    // TODO: Ensure complete writes and handle EINTR/SIGPIPE, using the existing
    // send_all helper where appropriate; transport fixes need a separate increment.
    char reservation_identifier = 'M';
    if (write(manager_socket, &reservation_identifier, sizeof(char)) < 0) {
        perror("[MAP] Could not send worker reservation identifier");
        close(manager_socket);
        return -1;
    }
    if (write(manager_socket, &config->worker_count, sizeof(int)) < 0) {
        perror("[MAP] Could not send requested worker count");
        close(manager_socket);
        return -1;
    }

    // Transfer ownership to the caller only after both write checks succeed.
    return manager_socket;
}

// ************* END OF WORKER RESERVATION REQUEST
// ********************************************************************

// ********************************************************************
// ************* WORKER ENDPOINT RECEPTION

// Keep both fields in network byte order for create_socket_cln_by_addr.
struct worker_endpoint {
    unsigned int address_in_network_order;
    unsigned short port_in_network_order;
};

// Borrow the manager socket. Return 0 for one complete endpoint, or -1 for
// denial/receive failure. The caller must not use a partially received endpoint.
static int receive_worker_endpoint(int manager_socket, struct worker_endpoint *endpoint) {
    // TODO: Handle interrupted/short reads explicitly; MSG_WAITALL can return
    // early. This extraction preserves the existing single-recv checks.
    ssize_t received_bytes = recv(manager_socket, &endpoint->address_in_network_order,
                                  sizeof(endpoint->address_in_network_order), MSG_WAITALL);
    if (received_bytes != sizeof(endpoint->address_in_network_order)) {
        if (received_bytes < 0) {
            perror("[MAP] Could not receive worker IP address");
        } else {
            fprintf(stderr, "[MAP] Incomplete worker IP address: received %zd of %zu bytes.\n",
                    received_bytes, sizeof(endpoint->address_in_network_order));
        }
        return -1;
    }

    // A denial consists only of INADDR_NONE; no port follows this marker.
    if (endpoint->address_in_network_order == INADDR_NONE) {
        fprintf(stderr, "[MAP] Manager denied the worker reservation.\n");
        return -1;
    }

    received_bytes = recv(manager_socket, &endpoint->port_in_network_order,
                          sizeof(endpoint->port_in_network_order), MSG_WAITALL);
    if (received_bytes != sizeof(endpoint->port_in_network_order)) {
        if (received_bytes < 0) {
            perror("[MAP] Could not receive worker port");
        } else {
            fprintf(stderr, "[MAP] Incomplete worker port: received %zd of %zu bytes.\n",
                    received_bytes, sizeof(endpoint->port_in_network_order));
        }
        return -1;
    }

    struct in_addr worker_address = { .s_addr = endpoint->address_in_network_order };
    printf("[MAP] Worker endpoint received: %s:%u.\n",
           inet_ntoa(worker_address), ntohs(endpoint->port_in_network_order));
    return 0;
}

// ************* END OF WORKER ENDPOINT RECEPTION
// ********************************************************************

// ********************************************************************
// ************* RESERVED WORKER CONNECTION

// Return an open worker socket owned by the caller, or -1 if unreachable.
// This operation does not consume or assign a task.
static int connect_reserved_worker(const struct worker_endpoint *endpoint,
                                   int worker_number) {
    int worker_socket = create_socket_cln_by_addr(endpoint->address_in_network_order,
                                                  endpoint->port_in_network_order);
    if (worker_socket < 0) {
        printf("[MAP] Reserved worker %d is unreachable; excluded from this job.\n",
               worker_number);
        return -1;
    }

    printf("[MAP] Reserved worker %d connected on socket %d.\n",
           worker_number, worker_socket);
    return worker_socket;
}

// ************* END OF RESERVED WORKER CONNECTION
// ********************************************************************

// ********************************************************************
// ************* TASK CONSTRUCTION

// The scheduler supplies a valid global index from the collected input tasks.
// Building a task neither advances scheduling counters nor changes the retry queue.
static struct map_task build_task(const struct map_config *config,
                                  const input_entry *files, int task_index) {
    int block_index;
    const char *input_path = task_input(files, task_index, &block_index);
    struct map_task task = {
        .program = config->program_path,
        .input_file = input_path,
        .output_directory = config->output_directory,
        .block_size = config->block_size,
        .block_index = block_index,
        .argument_count = config->program_argument_count,
        .arguments = config->program_arguments
    };
    return task;
}

// ************* END OF TASK CONSTRUCTION
// ********************************************************************

// ********************************************************************
// ************* TASK SCHEDULING

// Borrows main's storage. Only entries from head through count are pending.
// Capacity stays equal to the reservation size, even as workers disconnect.
struct pending_task_queue {
    int *entries;
    int capacity;
    int head;
    int count;
};

// Append at the tail so older failed tasks keep their retry priority.
// Requires available capacity: each discarded worker contributes at most one
// pending task, and the queue has one slot per originally reserved worker.
static void enqueue_pending_task(struct pending_task_queue *pending_tasks, int task_index) {
    int tail_index = (pending_tasks->head + pending_tasks->count) % pending_tasks->capacity;
    pending_tasks->entries[tail_index] = task_index;
    pending_tasks->count++;
}

// Consume the oldest pending task before advancing through unassigned input.
// Return -1 without changing counters when no task is available. This selects
// work only: the caller builds, sends and records the assignment afterwards.
static int select_next_task(struct pending_task_queue *pending_tasks, int total_tasks,
                            int *unassigned_task_count, int worker_socket) {
    if (pending_tasks->count > 0) {
        int task_index = pending_tasks->entries[pending_tasks->head];
        pending_tasks->head = (pending_tasks->head + 1) % pending_tasks->capacity;
        pending_tasks->count--;
        printf("[MAP] Reassigning pending task %d in FIFO order to socket %d.\n",
               task_index + 1, worker_socket);
        return task_index;
    }

    if (*unassigned_task_count > 0) {
        int task_index = total_tasks - *unassigned_task_count;
        (*unassigned_task_count)--;
        printf("[MAP] Assigning new task %d to socket %d.\n", task_index + 1, worker_socket);
        return task_index;
    }

    printf("[MAP] Worker available and connected on socket %d.\n", worker_socket);
    return -1;
}

// ************* END OF TASK SCHEDULING
// ********************************************************************

// ********************************************************************
// ************* WORKER EXECUTION TRACKING

enum worker_connection_state {
    WORKER_DISCONNECTED,
    WORKER_AVAILABLE,
    WORKER_BUSY
};

struct worker_connection_and_task {
    // Owns an open socket until disconnected; -1 marks a closed descriptor.
    int socket;
    enum worker_connection_state state;
    // Meaningful only while WORKER_BUSY; state determines whether a task exists.
    int assigned_task_index;
};

// Release an admitted connection and remove it from the active count once.
// The caller handles any unfinished task before disconnecting the worker.
// Already disconnected records are unchanged, including the active count.
static void disconnect_worker(struct worker_connection_and_task *worker,
                              int *active_worker_count) {
    if (worker->state == WORKER_DISCONNECTED) {
        return;
    }

    close(worker->socket);
    worker->socket = -1;
    worker->state = WORKER_DISCONNECTED;
    (*active_worker_count)--;
}

// Wait for readable sockets, which may indicate a reply or a disconnection.
// Requires at least one connected worker with a descriptor valid for fd_set.
// Borrows worker records without modifying them. On success, ready_sockets
// contains only readable sockets; on failure, return -1 and preserve errno.
static int wait_for_worker_responses(const struct worker_connection_and_task *workers,
                                     int worker_record_count, fd_set *ready_sockets) {
    int ready_count;
    do {
        // select modifies the set, so rebuild it before every attempt.
        FD_ZERO(ready_sockets);
        int highest_socket = -1;
        for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
            const struct worker_connection_and_task *worker = &workers[worker_index];
            if (worker->state == WORKER_DISCONNECTED) {
                continue;
            }
            // Available workers remain monitored to detect their disconnection.
            FD_SET(worker->socket, ready_sockets);
            if (worker->socket > highest_socket) {
                highest_socket = worker->socket;
            }
        }
        ready_count = select(highest_socket + 1, ready_sockets, NULL, NULL, NULL);
    } while (ready_count < 0 && errno == EINTR);

    return ready_count;
}

// ************* END OF WORKER EXECUTION TRACKING
// ********************************************************************

int main(int argc, char *argv[]) {
    struct map_config config;
    if (parse_map_arguments(argc, argv, &config) < 0) {
        return 1;
    }

    // Keep scheduling state separate from the original command-line configuration.
    int nworkers = config.worker_count;
    const char *input_file = config.input_path;

    // ********************************************************************
    // ************* PREPARO LOS FICHEROS Y EL NUMERO TOTAL DE TAREAS
    input_entry *files = NULL;
    size_t file_count = 0;
    int num_blocks = 0;
    // La misma lista sirve para una entrada individual o para un directorio.
    if (collect_inputs(input_file, config.input_is_directory, config.block_size,
                       &files, &file_count, &num_blocks) < 0) {
        free_inputs(files, file_count);
        return 1;
    }
    // Sin bloques no hay trabajo: termino sin reservar trabajadores.
    if (num_blocks == 0) {
        free_inputs(files, file_count);
        return 0;
    }
    // ************* HASTA AQUI LA PREPARACION DE LAS TAREAS DE ENTRADA
    // ********************************************************************


    int manager_socket = request_worker_reservation(&config);
    if (manager_socket < 0) {
        // TODO: Free the collected input paths on reservation-request failure;
        // the existing cleanup gap is deferred from this structural increment.
        return 1;
    }

    // ********************************************************************
    // ************* WORKER RECORDS AND PENDING TASK STORAGE
    // Only records admitted after a successful initial send are used.
    struct worker_connection_and_task workers[nworkers];
    // Each discarded worker contributes at most one pending task.
    int pending_task_storage[nworkers];
    struct pending_task_queue pending_tasks = {
        .entries = pending_task_storage,
        .capacity = nworkers,
        .head = 0,
        .count = 0
    };
    // ************* END OF WORKER RECORDS AND PENDING TASK STORAGE
    // ********************************************************************


    // ********************************************************************
    // ************* RESERVED WORKERS AND ADMITTED CONNECTIONS
    // Consume all reserved endpoints, including those whose connection fails.
    int reserved_worker_count = nworkers;
    // Counts admitted records; disconnected records remain in the array later.
    int worker_record_count = 0;
    // ************* END OF RESERVED WORKERS AND ADMITTED CONNECTIONS
    // ********************************************************************


    // ************* EL TOTAL SUMA LOS BLOQUES DE TODOS LOS FICHEROS DE ENTRADA

    // ************* QUIERO SEPARAR DOS VARIABLES QUE INICIAN CON EL MISMO CONTENIDO
    // ************* PERO UNA NO SE VA A MODIFICAR (num_blocks), Y OTRA SI (unassigned_task_count)
    int unassigned_task_count = num_blocks;




    // ********************************************************************
    // ************* INITIAL TASK DISPATCH

    for (int reserved_index = 0; reserved_index < reserved_worker_count; reserved_index++) {
        struct worker_endpoint endpoint;
        // Consume every reserved endpoint, even when no initial tasks remain.
        if (receive_worker_endpoint(manager_socket, &endpoint) < 0) {
            // TODO: Free input paths and close already connected workers on this
            // early exit; resource cleanup is deferred from this extraction.
            close(manager_socket);
            printf("[MAP] Manager connection closed after reservation reply failure.\n");
            return 2;
        }
        if (unassigned_task_count == 0) {
            continue;
        }

        int worker_socket = connect_reserved_worker(&endpoint, reserved_index + 1);
        if (worker_socket < 0) {
            // Connection failure leaves the next task available for another worker.
            continue;
        }

        int task_index = num_blocks - unassigned_task_count;
        struct map_task task = build_task(&config, files, task_index);
        printf("[MAP] Sending initial task %d: input=%s; block=%d; socket=%d.\n",
               task_index + 1, task.input_file, task.block_index, worker_socket);
        if (send_task(worker_socket, &task) < 0) {
            // Once attempted, the task enters the retry queue if sending fails.
            enqueue_pending_task(&pending_tasks, task_index);
            printf("[MAP] Initial task %d queued for retry after send failure.\n", task_index + 1);
            close(worker_socket);
        } else {
            // Admit the connection with its first task awaiting confirmation.
            workers[worker_record_count++] = (struct worker_connection_and_task) {
                .socket = worker_socket,
                .state = WORKER_BUSY,
                .assigned_task_index = task_index
            };
        }
        unassigned_task_count--;
    }

    // ************* END OF INITIAL TASK DISPATCH
    // ********************************************************************

    // ********************************************************************
    // ************* COMPRUEBO SI HAY TRABAJADORES PARA CONTINUAR EL TRABAJO
    // No llamo a mayor() ni a select() con una lista vacía de trabajadores.
    if (worker_record_count == 0) {
        printf("[MAP] SIN TRABAJADORES DISPONIBLES. TERMINO CON CODIGO 3.\n");
        // El cierre permite al manager liberar toda la reserva del trabajo.
        close(manager_socket);
        free_inputs(files, file_count);
        return 3;
    }
    // El reparto posterior utiliza únicamente los sockets realmente conectados.
    nworkers = worker_record_count;
    printf("[MAP] REPARTO INICIAL COMPLETADO: %d TRABAJADORES CONECTADOS; %d TAREAS POR ASIGNAR.\n", nworkers, unassigned_task_count);
    // ************* HASTA AQUI LA COMPROBACION DEL REPARTO INICIAL
    // ********************************************************************

    // *************************************************************************************
    // ***************** CONFIRMO TAREAS Y REASIGNO LAS PENDIENTES EN FIFO *******************
    // *************************************************************************************
    // Keep record positions stable when workers become disconnected.
    int active_worker_count = worker_record_count;
    int tareas_completadas = 0;
    int resultado = 0;
    while (tareas_completadas < num_blocks) {
        if (active_worker_count == 0) {
            printf("[MAP] SIN TRABAJADORES DISPONIBLES Y CON TRABAJO INCOMPLETO. TERMINO CON CODIGO 3.\n");
            resultado = 3;
            break;
        }

        fd_set ready_sockets;
        if (wait_for_worker_responses(workers, worker_record_count, &ready_sockets) < 0) {
            perror("[MAP] Could not wait for worker responses");
            resultado = 1;
            break;
        }

        for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
            struct worker_connection_and_task *worker = &workers[worker_index];
            int socket = worker->socket;
            if (worker->state == WORKER_DISCONNECTED || !FD_ISSET(socket, &ready_sockets)) {
                continue;
            }
            char respuesta;
            ssize_t recibidos = recv(socket, &respuesta, sizeof(respuesta), MSG_WAITALL);
            if (recibidos < 0 && errno == EINTR) continue;

            // ********************************************************************
            // ************* DETECTO UNA CAIDA Y GUARDO SU TAREA SIN CONFIRMAR
            if (recibidos <= 0) {
                if (worker->state == WORKER_BUSY) {
                    int task_index = worker->assigned_task_index;
                    enqueue_pending_task(&pending_tasks, task_index);
                    printf("[MAP] TRABAJADOR CAIDO (SOCKET %d). TAREA %d GUARDADA EN FIFO; PENDIENTES: %d.\n", socket, task_index + 1, pending_tasks.count);
                } else {
                    printf("[MAP] TRABAJADOR DISPONIBLE DESCONECTADO (SOCKET %d), SIN TAREA ASIGNADA.\n", socket);
                }
                disconnect_worker(worker, &active_worker_count);
                continue;
            }
            // ************* HASTA AQUI LA DETECCION DE CAIDAS Y EL REGISTRO FIFO
            // ********************************************************************

            // Accept completion only for a busy worker acknowledging its assigned task.
            if (respuesta != 'K' || worker->state != WORKER_BUSY) {
                fprintf(stderr, "[MAP] RESPUESTA INESPERADA DEL TRABAJADOR (SOCKET %d).\n", socket);
                resultado = 1;
                break;
            }
            printf("[MAP] TAREA %d CONFIRMADA POR EL TRABAJADOR (SOCKET %d).\n", worker->assigned_task_index + 1, socket);
            tareas_completadas++;
            worker->state = WORKER_AVAILABLE;

            int next_task_index = select_next_task(&pending_tasks, num_blocks,
                                                    &unassigned_task_count, socket);
            if (next_task_index < 0) {
                // Keep the worker connected while other tasks remain in flight.
                continue;
            }

            struct map_task task = build_task(&config, files, next_task_index);
            worker->assigned_task_index = next_task_index;
            worker->state = WORKER_BUSY;
            if (send_task(socket, &task) < 0) {
                // A failed send queues the task again and disconnects this worker.
                enqueue_pending_task(&pending_tasks, next_task_index);
                printf("[MAP] CAIDA DURANTE EL ENVIO. TAREA %d GUARDADA EN FIFO.\n", next_task_index + 1);
                disconnect_worker(worker, &active_worker_count);
            }
            // ************* HASTA AQUI LA SELECCION Y EL ENVIO DE LA SIGUIENTE TAREA
            // ********************************************************************
        }
        if (resultado != 0) break;
    }
    // ************* HASTA AQUI LA CONFIRMACION Y REASIGNACION DE TAREAS
    // ********************************************************************

    // Close remaining connections after processing finishes, including idle workers.
    for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
        struct worker_connection_and_task *worker = &workers[worker_index];
        disconnect_worker(worker, &active_worker_count);
    }
    close(manager_socket);
    free_inputs(files, file_count);
    if (resultado == 0) printf("[MAP] TODAS LAS TAREAS COMPLETADAS Y CONFIRMADAS.\n");
    return resultado;
}
