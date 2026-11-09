#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#include "common.h"
#include "common_cln.h"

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

// Optional output pointers let callers request only the properties they need.
static int file_info(const char *path, int *is_regular_file, int *is_directory,
                     int *is_readable, int *is_writable, int *is_executable,
                     size_t *file_size) {
    struct stat file_status;
    if (stat(path, &file_status) == -1) {
        return -1;
    }
    if (is_regular_file) {
        *is_regular_file = S_ISREG(file_status.st_mode);
    }
    if (is_directory) {
        *is_directory = S_ISDIR(file_status.st_mode);
    }
    if (is_readable) {
        *is_readable = access(path, R_OK) == 0;
    }
    if (is_writable) {
        *is_writable = access(path, W_OK) == 0;
    }
    if (is_executable) {
        *is_executable = access(path, X_OK) == 0;
    }
    if (file_size) {
        *file_size = file_status.st_size;
    }
    return 0;
}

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

// Accept a complete decimal value in 1..INT_MAX; write the result only on success.
// Preserve atoi's leading whitespace and optional sign syntax for valid values.
static int parse_positive_integer(const char *text, int *value) {
    char *conversion_end;
    errno = 0;
    long parsed_value = strtol(text, &conversion_end, 10);
    if (conversion_end == text || *conversion_end != '\0' || errno == ERANGE ||
        parsed_value < 1 || parsed_value > INT_MAX) {
        return -1;
    }

    *value = (int) parsed_value;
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

    if (parse_port(argv[2], NULL) < 0) {
        fprintf(stderr, "[MAP] Manager port must be decimal digits in the range 0..65535.\n");
        return -1;
    }
    config->manager_host = argv[1];
    config->manager_port = argv[2];
    if (parse_positive_integer(argv[3], &config->worker_count) < 0) {
        fprintf(stderr, "[MAP] Invalid worker count: %s.\n", argv[3]);
        return -1;
    }
    if (parse_positive_integer(argv[4], &config->block_size) < 0) {
        fprintf(stderr, "[MAP] Invalid block size: %s.\n", argv[4]);
        return -1;
    }
    config->input_path = argv[5];
    config->output_directory = argv[6];
    config->program_path = argv[7];
    // Arguments after the executable name belong to the processing program.
    config->program_argument_count = argc - 8;
    config->program_arguments = argv + 8;

    return validate_map_paths(config);
}

// ************* END OF COMMAND-LINE CONFIGURATION
// ********************************************************************

// ********************************************************************
// ************* INPUT COLLECTION

typedef struct input_entry {
    // Owns the path; block_count is the number of tasks contributed by this file.
    char *path;
    int block_count;
} input_entry;

static void free_inputs(input_entry *files, size_t file_count) {
    // Each path has its own allocation, independent of the entry array.
    for (ssize_t file_index = 0; file_index < file_count; file_index++) {
        free(files[file_index].path);
    }
    free(files);
}

static int add_input(input_entry **files, size_t *file_count, int *total_task_count,
                     const char *path, off_t file_size, int block_size) {
    // Empty files generate no tasks.
    if (file_size == 0) {
        return 0;
    }
    // Round up to include a final block smaller than block_size.
    off_t block_count = file_size / block_size + (file_size % block_size != 0);
    if (block_count > INT_MAX - *total_task_count) {
        fprintf(stderr, "[MAP] Too many input blocks; task count exceeds INT_MAX.\n");
        return -1;
    }

    // The input list owns a copy, so the caller may release the original path.
    char *path_copy = strdup(path);
    if (!path_copy) {
        return -1;
    }
    input_entry *resized_files = realloc(*files, (*file_count + 1) * sizeof(**files));
    if (!resized_files) {
        free(path_copy);
        return -1;
    }
    *files = resized_files;
    resized_files[*file_count].path = path_copy;
    resized_files[*file_count].block_count = (int) block_count;
    (*file_count)++;
    *total_task_count += (int) block_count;
    return 0;
}

static int collect_inputs(const char *path, int is_directory, int block_size,
                          input_entry **files, size_t *file_count, int *total_task_count) {
    struct stat file_status;
    if (!is_directory) {
        if (stat(path, &file_status) < 0) {
            return -1;
        }
        return add_input(files, file_count, total_task_count, path, file_status.st_size,
                         block_size);
    }

    // Inspect only immediate entries; subdirectories do not generate tasks.
    DIR *directory = opendir(path);
    if (!directory) {
        perror("[MAP] Could not open input directory");
        return -1;
    }
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(directory)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        // Reserve space for the separator and terminating NUL as well.
        size_t path_length = strlen(path) + strlen(entry->d_name) + 2;
        char *full_path = malloc(path_length);
        if (!full_path) {
            result = -1;
            break;
        }
        snprintf(full_path, path_length, "%s/%s", path, entry->d_name);
        if (stat(full_path, &file_status) < 0) {
            perror("[MAP] Could not inspect input entry");
            result = -1;
        } else if (S_ISREG(file_status.st_mode) && file_status.st_size > 0) {
            // Only readable, nonempty regular files are added.
            if (access(full_path, R_OK) < 0) {
                perror("[MAP] Could not access input file for reading");
                result = -1;
            } else {
                result = add_input(files, file_count, total_task_count, full_path,
                                   file_status.st_size, block_size);
            }
        }
        // Added entries keep their own copy; always release this temporary path.
        free(full_path);
        if (result < 0) {
            break;
        }
    }
    // Release the directory stream after either completion or an error.
    closedir(directory);
    return result;
}

// ************* END OF INPUT COLLECTION
// ********************************************************************

// ********************************************************************
// ************* TASK CONSTRUCTION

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

// Resolve a valid global task index to its input path and file-local block index.
static const char *task_input(const input_entry *files, int task_index, int *block_index) {
    size_t file_index = 0;
    // Subtract preceding files' blocks until the index falls within one file.
    while (task_index >= files[file_index].block_count) {
        task_index -= files[file_index].block_count;
        file_index++;
    }
    *block_index = task_index;
    return files[file_index].path;
}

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
// ************* WORKER RESERVATION AND CONNECTION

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

    // The manager expects 'M' followed by a 32-bit count in network byte order.
    char reservation_identifier = 'M';
    if (send_all(manager_socket, &reservation_identifier, sizeof(reservation_identifier)) < 0) {
        perror("[MAP] Could not send worker reservation identifier");
        close(manager_socket);
        return -1;
    }
    uint32_t worker_count_in_network_order = htonl((uint32_t) config->worker_count);
    if (send_all(manager_socket, &worker_count_in_network_order,
                 sizeof(worker_count_in_network_order)) < 0) {
        perror("[MAP] Could not send requested worker count");
        close(manager_socket);
        return -1;
    }

    // Transfer ownership to the caller only after both write checks succeed.
    return manager_socket;
}

// Keep both fields in network byte order for create_socket_cln_by_addr.
struct worker_endpoint {
    unsigned int address_in_network_order;
    unsigned short port_in_network_order;
};

// Borrow the manager socket. Return 0 for one complete endpoint, or -1 for
// denial/receive failure. The caller must not use a partially received endpoint.
static int receive_worker_endpoint(int manager_socket, struct worker_endpoint *endpoint) {
    ssize_t received_bytes = receive_all(manager_socket, &endpoint->address_in_network_order,
                                        sizeof(endpoint->address_in_network_order));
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

    received_bytes = receive_all(manager_socket, &endpoint->port_in_network_order,
                                 sizeof(endpoint->port_in_network_order));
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

// ************* END OF WORKER RESERVATION AND CONNECTION
// ********************************************************************

// ********************************************************************
// ************* TASK TRANSMISSION

// The wire length includes the terminating NUL and is sent in network byte order.
// Borrows the string and socket. Return -1 on either send failure; the caller
// handles connection cleanup and task retries.
static int send_task_string(int worker_socket, const char *value, const char *field_name) {
    size_t string_length = strlen(value) + 1;
    uint32_t length_in_network_order = htonl((uint32_t) string_length);
    if (send_all(worker_socket, &length_in_network_order, sizeof(length_in_network_order)) < 0) {
        fprintf(stderr, "[MAP] Could not send %s length to socket %d: %s.\n",
                field_name, worker_socket, strerror(errno));
        return -1;
    }
    if (send_all(worker_socket, value, string_length) < 0) {
        fprintf(stderr, "[MAP] Could not send %s contents to socket %d: %s.\n",
                field_name, worker_socket, strerror(errno));
        return -1;
    }
    return 0;
}

// Send the supplied task fields for initial assignments, new tasks and retries.
// The caller prepares the fields and owns task selection, socket cleanup and retries.
static int send_task(int worker_socket, const struct map_task *task) {
    // Preserve the field order expected by the worker's receive_task.
    if (send_task_string(worker_socket, task->program, "program") < 0 ||
        send_task_string(worker_socket, task->input_file, "input file") < 0 ||
        send_task_string(worker_socket, task->output_directory, "output directory") < 0) {
        return -1;
    }

    uint32_t block_size_in_network_order = htonl((uint32_t) task->block_size);
    if (send_all(worker_socket, &block_size_in_network_order,
                 sizeof(block_size_in_network_order)) < 0) {
        perror("[MAP] Could not send task block size");
        return -1;
    }

    // The worker needs the block index within this file, not the global task index.
    uint32_t block_index_in_network_order = htonl((uint32_t) task->block_index);
    if (send_all(worker_socket, &block_index_in_network_order,
                 sizeof(block_index_in_network_order)) < 0) {
        perror("[MAP] Could not send task block index");
        return -1;
    }

    uint32_t argument_count_in_network_order = htonl((uint32_t) task->argument_count);
    if (send_all(worker_socket, &argument_count_in_network_order,
                 sizeof(argument_count_in_network_order)) < 0) {
        perror("[MAP] Could not send task argument count");
        return -1;
    }

    for (int argument_index = 0; argument_index < task->argument_count; argument_index++) {
        if (send_task_string(worker_socket, task->arguments[argument_index],
                             "program argument") < 0) {
            fprintf(stderr, "[MAP] Failed to send argument %d of %d for block %d.\n",
                    argument_index + 1, task->argument_count, task->block_index);
            return -1;
        }
    }
    return 0;
}

// ************* END OF TASK TRANSMISSION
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

    return -1;
}

// ************* END OF TASK SCHEDULING
// ********************************************************************

// ********************************************************************
// ************* WORKER EXECUTION TRACKING

enum worker_state {
    WORKER_RESERVED,   // Reserved; connection has not been attempted.
    WORKER_AVAILABLE,  // Connected and waiting for a task.
    WORKER_BUSY,       // Connected with an assigned task.
    WORKER_FAILED      // Discarded for the remainder of this job.
};

struct worker_complete_info {
    struct worker_endpoint endpoint;
    // Owns a socket only while AVAILABLE or BUSY; RESERVED and FAILED use
    // -1 for socket because they are not connected yet or anymore.
    int socket;
    enum worker_state state;
    // Meaningful only while WORKER_BUSY; state determines whether a task exists.
    int assigned_task_index;
};

// Borrows main's storage. Unique worker indices follow observed availability
// order. One slot per reserved worker is sufficient; entries never duplicate.
struct available_worker_queue {
    int *entries;
    int count;
};

// A confirmed completion or a newly opened reserved connection enters once.
static void enqueue_available_worker(struct available_worker_queue *available_workers,
                                      struct worker_complete_info *workers,
                                      int worker_index) {
    workers[worker_index].state = WORKER_AVAILABLE;
    available_workers->entries[available_workers->count++] = worker_index;
    printf("[MAP] Worker available and connected on socket %d; added to FIFO tail.\n",
           workers[worker_index].socket);
}

// Remove an assigned or disconnected worker without leaving stale entries.
// Compaction preserves availability order for the remaining workers.
static void remove_available_worker(struct available_worker_queue *available_workers,
                                     int worker_index) {
    for (int position = 0; position < available_workers->count; position++) {
        if (available_workers->entries[position] == worker_index) {
            available_workers->count--;
            memmove(&available_workers->entries[position],
                    &available_workers->entries[position + 1],
                    (available_workers->count - position) * sizeof(int));
            return;
        }
    }
}

// Discard a connected worker and remove it from the active count once.
// The caller first handles its unfinished task and any available-queue entry.
// Reserved and failed records own no socket and leave the count unchanged.
// At job teardown, remaining connected records are discarded by the same path.
static void disconnect_worker(struct worker_complete_info *worker,
                              int *active_worker_count) {
    if (worker->state != WORKER_AVAILABLE && worker->state != WORKER_BUSY) {
        return;
    }

    close(worker->socket);
    worker->socket = -1;
    worker->state = WORKER_FAILED;
    (*active_worker_count)--;
}

// Wait for readable sockets, which may indicate a reply or a disconnection.
// Requires at least one connected worker with a descriptor valid for fd_set.
// Borrows worker records without modifying them. On success, ready_sockets
// contains only readable sockets; on failure, return -1 and preserve errno.
static int wait_for_worker_responses(const struct worker_complete_info *workers,
                                     int worker_record_count, fd_set *ready_sockets) {
    int ready_socket_count;
    do {
        // select modifies the set, so rebuild it before every attempt.
        FD_ZERO(ready_sockets);
        int highest_socket = -1;
        for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
            const struct worker_complete_info *worker = &workers[worker_index];
            if (worker->state != WORKER_AVAILABLE && worker->state != WORKER_BUSY) {
                continue;
            }
            // Available workers remain monitored to detect their disconnection.
            FD_SET(worker->socket, ready_sockets);
            if (worker->socket > highest_socket) {
                highest_socket = worker->socket;
            }
        }
        ready_socket_count = select(highest_socket + 1, ready_sockets, NULL, NULL, NULL);
    } while (ready_socket_count < 0 && errno == EINTR);

    return ready_socket_count;
}

// Try unused reservations in their original order, permanently skipping failures.
// Return 1 after adding one connected worker to the available FIFO, or 0 when
// all reservations have been attempted. No task is consumed by connection failure.
static int connect_next_reserved_worker(struct worker_complete_info *workers,
                                         int worker_record_count,
                                         struct available_worker_queue *available_workers,
                                         int *active_worker_count) {
    for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
        struct worker_complete_info *worker = &workers[worker_index];
        if (worker->state != WORKER_RESERVED) {
            continue;
        }
        printf("[MAP] Trying unused reserved worker %d for pending work.\n",
               worker_index + 1);
        worker->socket = connect_reserved_worker(&worker->endpoint, worker_index + 1);
        if (worker->socket < 0) {
            worker->state = WORKER_FAILED;
            continue;
        }
        (*active_worker_count)++;
        enqueue_available_worker(available_workers, workers, worker_index);
        return 1;
    }
    return 0;
}

// Pair the oldest available worker with pending work before new input.
// All completions enter the worker FIFO first, without bypassing older entries.
// Unused reservations are attempted only for pending work with an empty FIFO.
// Failed sends discard the worker and append the task for another attempt.
static void dispatch_available_workers(const struct map_config *config,
                                        const input_entry *files,
                                        struct worker_complete_info *workers,
                                        int worker_record_count,
                                        struct available_worker_queue *available_workers,
                                        struct pending_task_queue *pending_tasks,
                                        int total_task_count, int *unassigned_task_count,
                                        int *active_worker_count) {
    while (pending_tasks->count > 0 || *unassigned_task_count > 0) {
        if (available_workers->count == 0) {
            if (pending_tasks->count == 0 ||
                !connect_next_reserved_worker(workers, worker_record_count,
                                              available_workers, active_worker_count)) {
                // Busy workers may finish later; keep pending work queued.
                break;
            }
        }
        int worker_index = available_workers->entries[0];
        struct worker_complete_info *worker = &workers[worker_index];
        remove_available_worker(available_workers, worker_index);
        int task_index = select_next_task(pending_tasks, total_task_count,
                                          unassigned_task_count, worker->socket);
        struct map_task task = build_task(config, files, task_index);
        worker->assigned_task_index = task_index;
        worker->state = WORKER_BUSY;
        if (send_task(worker->socket, &task) < 0) {
            enqueue_pending_task(pending_tasks, task_index);
            printf("[MAP] Send failure. Task %d queued in FIFO.\n", task_index + 1);
            disconnect_worker(worker, active_worker_count);
        }
    }
}

// ************* END OF WORKER EXECUTION TRACKING
// ********************************************************************

// ********************************************************************
// ************* MAIN EXECUTION FLOW

int main(int argc, char *argv[]) {
    struct map_config config;
    if (parse_map_arguments(argc, argv, &config) < 0) {
        return 1;
    }

    // Keep scheduling state separate from the original command-line configuration.
    int worker_capacity = config.worker_count;
    const char *input_file = config.input_path;

    // ********************************************************************
    // ************* INPUT PREPARATION
    input_entry *files = NULL;
    size_t file_count = 0;
    int total_task_count = 0;
    // The same list represents a single input file or directory entries.
    if (collect_inputs(input_file, config.input_is_directory, config.block_size,
                       &files, &file_count, &total_task_count) < 0) {
        free_inputs(files, file_count);
        return 1;
    }
    // An empty input needs no worker reservation.
    if (total_task_count == 0) {
        free_inputs(files, file_count);
        return 0;
    }
    // ************* END OF INPUT PREPARATION
    // ********************************************************************

    int manager_socket = request_worker_reservation(&config);
    if (manager_socket < 0) {
        free_inputs(files, file_count);
        return 1;
    }

    // ********************************************************************
    // ************* WORKER RECORDS AND PENDING TASK STORAGE
    // Each received reservation owns a stable record, including unused endpoints.
    struct worker_complete_info workers[worker_capacity];
    // Each discarded worker contributes at most one pending task.
    int pending_task_storage[worker_capacity];
    struct pending_task_queue pending_tasks = {
        .entries = pending_task_storage,
        .capacity = worker_capacity,
        .head = 0,
        .count = 0
    };
    int available_worker_storage[worker_capacity];
    struct available_worker_queue available_workers = {
        .entries = available_worker_storage,
        .count = 0
    };
    // ************* END OF WORKER RECORDS AND PENDING TASK STORAGE
    // ********************************************************************

    // ********************************************************************
    // ************* RESERVED WORKERS AND ADMITTED CONNECTIONS
    // Consume all reserved endpoints, including those whose connection fails.
    int reserved_worker_count = worker_capacity;
    // Records retain reservation order regardless of connection state.
    int worker_record_count = 0;
    int active_worker_count = 0;
    // ************* END OF RESERVED WORKERS AND ADMITTED CONNECTIONS
    // ********************************************************************

    // The total stays fixed; this counter tracks tasks not yet assigned.
    int unassigned_task_count = total_task_count;

    // ********************************************************************
    // ************* INITIAL TASK DISPATCH

    for (int reserved_index = 0; reserved_index < reserved_worker_count; reserved_index++) {
        struct worker_endpoint endpoint;
        if (receive_worker_endpoint(manager_socket, &endpoint) < 0) {
            int connections_to_close = active_worker_count;
            for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
                disconnect_worker(&workers[worker_index], &active_worker_count);
            }
            printf("[MAP] Closed %d worker connections after reservation reply failure.\n",
                   connections_to_close);
            free_inputs(files, file_count);
            close(manager_socket);
            printf("[MAP] Manager connection closed after reservation reply failure.\n");
            return 2;
        }

        struct worker_complete_info *worker = &workers[worker_record_count++];
        *worker = (struct worker_complete_info) {
            .endpoint = endpoint,
            .socket = -1,
            .state = WORKER_RESERVED,
            .assigned_task_index = -1
        };
        if (unassigned_task_count == 0) {
            printf("[MAP] Reserved worker %d retained without connecting for recovery.\n",
                   reserved_index + 1);
            continue;
        }

        worker->socket = connect_reserved_worker(&worker->endpoint, reserved_index + 1);
        if (worker->socket < 0) {
            // Connection failure leaves the next input task unassigned.
            worker->state = WORKER_FAILED;
            continue;
        }

        int task_index = total_task_count - unassigned_task_count;
        struct map_task task = build_task(&config, files, task_index);
        worker->state = WORKER_BUSY;
        worker->assigned_task_index = task_index;
        active_worker_count++;
        printf("[MAP] Sending initial task %d: input=%s; block=%d; socket=%d.\n",
               task_index + 1, task.input_file, task.block_index, worker->socket);
        if (send_task(worker->socket, &task) < 0) {
            enqueue_pending_task(&pending_tasks, task_index);
            printf("[MAP] Initial task %d queued for retry after send failure.\n", task_index + 1);
            disconnect_worker(worker, &active_worker_count);
        }
        unassigned_task_count--;
    }

    // ************* END OF INITIAL TASK DISPATCH
    // ********************************************************************

    // ********************************************************************
    // ************* INITIAL DISPATCH RESULT
    // Recovery may still connect unused reservations if initial sends failed.
    printf("[MAP] Initial dispatch complete: %d workers connected; %d tasks unassigned.\n",
           active_worker_count, unassigned_task_count);
    // ************* END OF INITIAL DISPATCH RESULT
    // ********************************************************************

    // *************************************************************************************
    // ************************ TASK CONFIRMATION AND REASSIGNMENT *************************
    // *************************************************************************************
    // Keep record positions stable when workers become disconnected.
    int completed_task_count = 0;
    int exit_status = 0;
    while (completed_task_count < total_task_count) {
        // Schedule before waiting or declaring exhaustion: unused reservations
        // can recover pending work even when no connected worker remains.
        dispatch_available_workers(&config, files, workers, worker_record_count,
                                   &available_workers, &pending_tasks, total_task_count,
                                   &unassigned_task_count, &active_worker_count);
        if (active_worker_count == 0) {
            fprintf(stderr, "[MAP] No workers available with unfinished work; exiting with status 3.\n");
            exit_status = 3;
            break;
        }

        fd_set ready_sockets;
        if (wait_for_worker_responses(workers, worker_record_count, &ready_sockets) < 0) {
            perror("[MAP] Could not wait for worker responses");
            exit_status = 1;
            break;
        }

        for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
            struct worker_complete_info *worker = &workers[worker_index];
            int socket = worker->socket;
            if ((worker->state != WORKER_AVAILABLE && worker->state != WORKER_BUSY) ||
                !FD_ISSET(socket, &ready_sockets)) {
                continue;
            }
            char response;
            ssize_t received_bytes = receive_all(socket, &response, sizeof(response));

            // ********************************************************************
            // ************* WORKER FAILURE AND TASK RECOVERY
            if (received_bytes <= 0) {
                if (worker->state == WORKER_BUSY) {
                    int task_index = worker->assigned_task_index;
                    enqueue_pending_task(&pending_tasks, task_index);
                    printf("[MAP] Worker disconnected (socket %d). Task %d queued in FIFO; pending: %d.\n",
                           socket, task_index + 1, pending_tasks.count);
                } else {
                    printf("[MAP] Available worker disconnected (socket %d), with no assigned task.\n",
                           socket);
                }
                if (worker->state == WORKER_AVAILABLE) {
                    remove_available_worker(&available_workers, worker_index);
                }
                disconnect_worker(worker, &active_worker_count);
            } else {
                // Only a busy worker may confirm its current assignment.
                if (response != 'K' || worker->state != WORKER_BUSY) {
                    fprintf(stderr, "[MAP] Unexpected worker response on socket %d.\n", socket);
                    exit_status = 1;
                    break;
                }
                printf("[MAP] Task %d confirmed by worker on socket %d.\n",
                       worker->assigned_task_index + 1, socket);
                completed_task_count++;
                enqueue_available_worker(&available_workers, workers, worker_index);
            }
            // ************* END OF WORKER FAILURE AND TASK RECOVERY
            // ********************************************************************

            // Finish this readiness batch before scheduling new connections.
            // A replacement may reuse a closed descriptor; the old fd_set must
            // never be interpreted as readiness for that new connection.
        }
        if (exit_status != 0) {
            break;
        }
    }
    // ************* END OF TASK CONFIRMATION AND REASSIGNMENT
    // ********************************************************************

    // Close remaining connections after processing finishes, including idle workers.
    for (int worker_index = 0; worker_index < worker_record_count; worker_index++) {
        struct worker_complete_info *worker = &workers[worker_index];
        disconnect_worker(worker, &active_worker_count);
    }
    close(manager_socket);
    free_inputs(files, file_count);
    if (exit_status == 0) {
        printf("[MAP] All tasks completed and confirmed.\n");
    }
    return exit_status;
}

// ************* END OF MAIN EXECUTION FLOW
// ********************************************************************
