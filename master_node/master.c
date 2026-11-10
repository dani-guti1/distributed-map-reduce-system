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
#include "manager.h"
#include "worker.h"

// ********************************************************************
// ************* COMMAND-LINE CONFIGURATION

// Strings and the argument array borrow storage from argv for the whole run.
// The configuration owns no allocations and does not require cleanup.
struct master_config {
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

// Check that the input can be read, the output directory written and the program
// executed, before reserving any worker. The input type is recorded before the
// output check reuses is_directory, so the two results never mix.
static int validate_job_paths(struct master_config *config) {
    int is_regular_file, is_directory, is_readable, is_writable, is_executable;
    int result = file_info(config->input_path, &is_regular_file, &is_directory,
                           &is_readable, NULL, NULL, NULL);
    if (result == -1 || (!is_regular_file && !is_directory) || !is_readable) {
        fprintf(stderr, "[MASTER] Invalid input path: %s.\n", config->input_path);
        return -1;
    }
    config->input_is_directory = is_directory;

    result = file_info(config->output_directory, NULL, &is_directory,
                       NULL, &is_writable, NULL, NULL);
    if (result == -1 || !is_directory || !is_writable) {
        fprintf(stderr, "[MASTER] Invalid output directory: %s.\n", config->output_directory);
        return -1;
    }

    result = file_info(config->program_path, &is_regular_file, NULL,
                       NULL, NULL, &is_executable, NULL);
    if (result == -1 || !is_regular_file || !is_executable) {
        fprintf(stderr, "[MASTER] Invalid processing program: %s.\n", config->program_path);
        return -1;
    }
    return 0;
}

// Accept a complete decimal value in 1..INT_MAX; write the result only on success.
// strtol accepts leading whitespace and an optional sign, so " 4" and "+4" are valid.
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

// Every worker rejects task strings longer than WORKER_MAX_TASK_STRING_LENGTH,
// so an oversized argument could never be processed. Reject it here, before
// reserving workers. Paths need no check: stat already fails beyond PATH_MAX.
static int validate_program_arguments(const struct master_config *config) {
    for (int argument_index = 0; argument_index < config->program_argument_count;
         argument_index++) {
        size_t string_length = strlen(config->program_arguments[argument_index]) + 1;
        if (string_length > WORKER_MAX_TASK_STRING_LENGTH) {
            fprintf(stderr, "[MASTER] Program argument %d is %zu bytes long; the limit is %d bytes "
                    "including the terminating NUL.\n",
                    argument_index + 1, string_length, WORKER_MAX_TASK_STRING_LENGTH);
            return -1;
        }
    }
    return 0;
}

// Return 0 for a usable configuration or -1 after reporting invalid arguments.
// The caller must not use partially populated configuration on failure.
static int parse_master_arguments(int argc, char *argv[], struct master_config *config) {
    if (argc < 8) {
        fprintf(stderr, "[MASTER] Usage: %s manager_host manager_port worker_count "
                "block_size input_path output_directory program [args...]\n", argv[0]);
        return -1;
    }

    if (parse_port(argv[2], NULL) < 0) {
        fprintf(stderr, "[MASTER] Manager port must be decimal digits in the range 0..65535.\n");
        return -1;
    }
    config->manager_host = argv[1];
    config->manager_port = argv[2];
    if (parse_positive_integer(argv[3], &config->worker_count) < 0) {
        fprintf(stderr, "[MASTER] Invalid worker count: %s.\n", argv[3]);
        return -1;
    }
    if (parse_positive_integer(argv[4], &config->block_size) < 0) {
        fprintf(stderr, "[MASTER] Invalid block size: %s.\n", argv[4]);
        return -1;
    }
    config->input_path = argv[5];
    config->output_directory = argv[6];
    config->program_path = argv[7];
    // Arguments after the executable name belong to the processing program.
    config->program_argument_count = argc - 8;
    config->program_arguments = argv + 8;

    if (validate_program_arguments(config) < 0) {
        return -1;
    }
    return validate_job_paths(config);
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
    for (size_t file_index = 0; file_index < file_count; file_index++) {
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
        fprintf(stderr, "[MASTER] Too many input blocks; task count exceeds INT_MAX.\n");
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
        perror("[MASTER] Could not open input directory");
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
            perror("[MASTER] Could not inspect input entry");
            result = -1;
        } else if (S_ISREG(file_status.st_mode) && file_status.st_size > 0) {
            // Only readable, nonempty regular files are added.
            if (access(full_path, R_OK) < 0) {
                perror("[MASTER] Could not access input file for reading");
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
static struct map_task build_task(const struct master_config *config,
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
static int request_worker_reservation(const struct master_config *config) {
    int manager_socket = create_socket_cln_by_name(config->manager_host,
                                                  config->manager_port);
    if (manager_socket < 0) {
        return -1;
    }

    printf("[MASTER] Requesting %d workers from manager %s:%s.\n",
           config->worker_count, config->manager_host, config->manager_port);

    // The request byte is followed by a 32-bit count in network byte order.
    char reservation_identifier = MANAGER_REQUEST_WORKER_RESERVATION;
    if (send_all(manager_socket, &reservation_identifier, sizeof(reservation_identifier)) < 0) {
        perror("[MASTER] Could not send worker reservation identifier");
        close(manager_socket);
        return -1;
    }
    uint32_t worker_count_in_network_order = htonl((uint32_t) config->worker_count);
    if (send_all(manager_socket, &worker_count_in_network_order,
                 sizeof(worker_count_in_network_order)) < 0) {
        perror("[MASTER] Could not send requested worker count");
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
            perror("[MASTER] Could not receive worker IP address");
        } else {
            fprintf(stderr, "[MASTER] Incomplete worker IP address: received %zd of %zu bytes.\n",
                    received_bytes, sizeof(endpoint->address_in_network_order));
        }
        return -1;
    }

    // A denial consists only of this marker; no port follows it.
    if (endpoint->address_in_network_order == MANAGER_RESERVATION_DENIED) {
        fprintf(stderr, "[MASTER] Manager denied the worker reservation.\n");
        return -1;
    }

    received_bytes = receive_all(manager_socket, &endpoint->port_in_network_order,
                                 sizeof(endpoint->port_in_network_order));
    if (received_bytes != sizeof(endpoint->port_in_network_order)) {
        if (received_bytes < 0) {
            perror("[MASTER] Could not receive worker port");
        } else {
            fprintf(stderr, "[MASTER] Incomplete worker port: received %zd of %zu bytes.\n",
                    received_bytes, sizeof(endpoint->port_in_network_order));
        }
        return -1;
    }

    struct in_addr worker_address = { .s_addr = endpoint->address_in_network_order };
    printf("[MASTER] Worker endpoint received: %s:%u.\n",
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
        printf("[MASTER] Reserved worker %d is unreachable; excluded from this job.\n",
               worker_number);
        return -1;
    }

    printf("[MASTER] Reserved worker %d connected on socket %d.\n",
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
        fprintf(stderr, "[MASTER] Could not send %s length to socket %d: %s.\n",
                field_name, worker_socket, strerror(errno));
        return -1;
    }
    if (send_all(worker_socket, value, string_length) < 0) {
        fprintf(stderr, "[MASTER] Could not send %s contents to socket %d: %s.\n",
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
        perror("[MASTER] Could not send task block size");
        return -1;
    }

    // The worker needs the block index within this file, not the global task index.
    uint32_t block_index_in_network_order = htonl((uint32_t) task->block_index);
    if (send_all(worker_socket, &block_index_in_network_order,
                 sizeof(block_index_in_network_order)) < 0) {
        perror("[MASTER] Could not send task block index");
        return -1;
    }

    uint32_t argument_count_in_network_order = htonl((uint32_t) task->argument_count);
    if (send_all(worker_socket, &argument_count_in_network_order,
                 sizeof(argument_count_in_network_order)) < 0) {
        perror("[MASTER] Could not send task argument count");
        return -1;
    }

    for (int argument_index = 0; argument_index < task->argument_count; argument_index++) {
        if (send_task_string(worker_socket, task->arguments[argument_index],
                             "program argument") < 0) {
            fprintf(stderr, "[MASTER] Failed to send argument %d of %d for block %d.\n",
                    argument_index + 1, task->argument_count, task->block_index);
            return -1;
        }
    }
    return 0;
}

// ************* END OF TASK TRANSMISSION
// ********************************************************************

// ********************************************************************
// ************* JOB STATE

// Borrows main's storage. Only entries from head through count are pending.
// Capacity stays equal to the reservation size, even as workers disconnect.
struct pending_task_queue {
    int *entries;
    int capacity;
    int head;
    int count;
};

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

// Everything the scheduler needs to track one job, grouped so that dispatch,
// recovery and teardown share a single explicit state instead of loose counters.
// Array storage is borrowed from main and sized to the reservation. The job
// owns the sockets of its AVAILABLE and BUSY worker records.
struct map_job {
    // Records keep reservation order and stable indices, including unused endpoints.
    struct worker_complete_info *workers;
    int worker_record_count;
    // Connected workers only; reaching zero with unfinished work ends the job.
    int active_worker_count;
    struct available_worker_queue available_workers;
    struct pending_task_queue pending_tasks;
    // The total stays fixed; unassigned counts input tasks never sent to a worker.
    int total_task_count;
    int unassigned_task_count;
    int completed_task_count;
};

// ************* END OF JOB STATE
// ********************************************************************

// ********************************************************************
// ************* TASK SCHEDULING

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
// The worker socket is used only to identify the recipient in diagnostics.
static int select_next_task(struct map_job *job, int worker_socket) {
    struct pending_task_queue *pending_tasks = &job->pending_tasks;
    if (pending_tasks->count > 0) {
        int task_index = pending_tasks->entries[pending_tasks->head];
        pending_tasks->head = (pending_tasks->head + 1) % pending_tasks->capacity;
        pending_tasks->count--;
        printf("[MASTER] Reassigning pending task %d in FIFO order to socket %d.\n",
               task_index + 1, worker_socket);
        return task_index;
    }

    if (job->unassigned_task_count > 0) {
        int task_index = job->total_task_count - job->unassigned_task_count;
        job->unassigned_task_count--;
        printf("[MASTER] Assigning new task %d to socket %d.\n", task_index + 1, worker_socket);
        return task_index;
    }

    return -1;
}

// ************* END OF TASK SCHEDULING
// ********************************************************************

// ********************************************************************
// ************* WORKER STATE TRACKING

// Only AVAILABLE and BUSY records own a socket that select can monitor.
static int worker_is_connected(const struct worker_complete_info *worker) {
    return worker->state == WORKER_AVAILABLE || worker->state == WORKER_BUSY;
}

// A confirmed completion or a newly opened reserved connection enters once.
static void enqueue_available_worker(struct map_job *job, int worker_index) {
    struct worker_complete_info *worker = &job->workers[worker_index];
    worker->state = WORKER_AVAILABLE;
    job->available_workers.entries[job->available_workers.count++] = worker_index;
    printf("[MASTER] Worker available and connected on socket %d; added to FIFO tail.\n",
           worker->socket);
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
static void disconnect_worker(struct map_job *job, struct worker_complete_info *worker) {
    if (!worker_is_connected(worker)) {
        return;
    }

    close(worker->socket);
    worker->socket = -1;
    worker->state = WORKER_FAILED;
    worker->assigned_task_index = -1;
    job->active_worker_count--;
}

// Job teardown: discard every remaining connection, including idle workers.
// Return how many connections were closed, for the caller's diagnostics.
static int close_all_workers(struct map_job *job) {
    int closed_connection_count = job->active_worker_count;
    for (int worker_index = 0; worker_index < job->worker_record_count; worker_index++) {
        disconnect_worker(job, &job->workers[worker_index]);
    }
    return closed_connection_count;
}

// Wait for readable sockets, which may indicate a reply or a disconnection.
// Requires at least one connected worker with a descriptor valid for fd_set.
// Borrows the job without modifying it. On success, ready_sockets contains
// only readable sockets; on failure, return -1 and preserve errno.
static int wait_for_worker_responses(const struct map_job *job, fd_set *ready_sockets) {
    int ready_socket_count;
    do {
        // select modifies the set, so rebuild it before every attempt.
        FD_ZERO(ready_sockets);
        int highest_socket = -1;
        for (int worker_index = 0; worker_index < job->worker_record_count; worker_index++) {
            const struct worker_complete_info *worker = &job->workers[worker_index];
            if (!worker_is_connected(worker)) {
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
static int connect_next_reserved_worker(struct map_job *job) {
    for (int worker_index = 0; worker_index < job->worker_record_count; worker_index++) {
        struct worker_complete_info *worker = &job->workers[worker_index];
        if (worker->state != WORKER_RESERVED) {
            continue;
        }
        printf("[MASTER] Trying unused reserved worker %d for pending work.\n",
               worker_index + 1);
        worker->socket = connect_reserved_worker(&worker->endpoint, worker_index + 1);
        if (worker->socket < 0) {
            worker->state = WORKER_FAILED;
            continue;
        }
        job->active_worker_count++;
        enqueue_available_worker(job, worker_index);
        return 1;
    }
    return 0;
}

// ************* END OF WORKER STATE TRACKING
// ********************************************************************

// ********************************************************************
// ************* INITIAL TASK DISPATCH

// Connect a newly reserved worker and send it the next unassigned input task.
// An unreachable worker is discarded without consuming a task. A failed send
// still consumes the input task, which then waits in the pending FIFO.
static void start_initial_task(const struct master_config *config, const input_entry *files,
                               struct map_job *job, int worker_index) {
    struct worker_complete_info *worker = &job->workers[worker_index];
    worker->socket = connect_reserved_worker(&worker->endpoint, worker_index + 1);
    if (worker->socket < 0) {
        worker->state = WORKER_FAILED;
        return;
    }

    int task_index = job->total_task_count - job->unassigned_task_count;
    struct map_task task = build_task(config, files, task_index);
    worker->state = WORKER_BUSY;
    worker->assigned_task_index = task_index;
    job->active_worker_count++;
    printf("[MASTER] Sending initial task %d: input=%s; block=%d; socket=%d.\n",
           task_index + 1, task.input_file, task.block_index, worker->socket);
    if (send_task(worker->socket, &task) < 0) {
        enqueue_pending_task(&job->pending_tasks, task_index);
        printf("[MASTER] Initial task %d queued for retry after send failure.\n", task_index + 1);
        disconnect_worker(job, worker);
    }
    job->unassigned_task_count--;
}

// Consume every reserved endpoint in order, giving each one a stable record.
// Workers are connected only while input tasks remain unassigned; the rest stay
// unconnected as spares that recovery can use if a connected worker fails.
// Return 0 after the whole reservation, or -1 if the manager denied it or its
// reply failed. The caller owns the connections opened before a failure.
static int dispatch_initial_tasks(const struct master_config *config, const input_entry *files,
                                  int manager_socket, struct map_job *job) {
    // The manager sends exactly one endpoint per requested worker.
    for (int reserved_index = 0; reserved_index < config->worker_count; reserved_index++) {
        struct worker_endpoint endpoint;
        if (receive_worker_endpoint(manager_socket, &endpoint) < 0) {
            return -1;
        }

        // Records are appended in reservation order, so the index matches reserved_index.
        int worker_index = job->worker_record_count++;
        job->workers[worker_index] = (struct worker_complete_info) {
            .endpoint = endpoint,
            .socket = -1,
            .state = WORKER_RESERVED,
            .assigned_task_index = -1
        };
        // Every input task has already been sent, so this worker is not needed
        // now. Keep it as an unconnected spare instead of stopping the loop:
        // recovery connects spares in reservation order when a worker fails.
        if (job->unassigned_task_count == 0) {
            printf("[MASTER] Reserved worker %d not connected: all input tasks are already "
                   "assigned. Kept as a spare to recover a failed task if no connected "
                   "worker is free.\n", worker_index + 1);
            continue;
        }
        start_initial_task(config, files, job, worker_index);
    }

    // Recovery may still connect unused reservations if initial sends failed.
    printf("[MASTER] Initial dispatch complete: %d workers connected; %d tasks unassigned.\n",
           job->active_worker_count, job->unassigned_task_count);
    return 0;
}


// ************* END OF INITIAL TASK DISPATCH
// ********************************************************************

// ********************************************************************
// ************* TASK CONFIRMATION AND REASSIGNMENT

// Pair the oldest available worker with pending work before new input.
// All completions enter the worker FIFO first, without bypassing older entries.
// Unused reservations are attempted only when no connected worker is idle.
// Failed sends discard the worker and append the task for another attempt.
static void dispatch_available_workers(const struct master_config *config,
                                        const input_entry *files,
                                        struct map_job *job) {
    while (job->pending_tasks.count > 0 || job->unassigned_task_count > 0) {
        if (job->available_workers.count == 0) {
            // A spare exists only after every input task was assigned, so a
            // spare is in practice used to recover a failed task. Without an
            // idle worker or a reachable spare, wait for a busy worker to finish.
            if (!connect_next_reserved_worker(job)) {
                break;
            }
        }
        int worker_index = job->available_workers.entries[0];
        struct worker_complete_info *worker = &job->workers[worker_index];
        remove_available_worker(&job->available_workers, worker_index);
        int task_index = select_next_task(job, worker->socket);
        struct map_task task = build_task(config, files, task_index);
        worker->assigned_task_index = task_index;
        worker->state = WORKER_BUSY;
        if (send_task(worker->socket, &task) < 0) {
            enqueue_pending_task(&job->pending_tasks, task_index);
            printf("[MASTER] Send failure. Task %d queued in FIFO.\n", task_index + 1);
            disconnect_worker(job, worker);
        }
    }
}

// A closed or failed connection means the worker can no longer report its task.
// A busy worker's task returns to the pending FIFO; an idle worker leaves the
// available FIFO. Either way the record is discarded for the rest of the job.
static void discard_worker(struct map_job *job, int worker_index) {
    struct worker_complete_info *worker = &job->workers[worker_index];
    if (worker->state == WORKER_BUSY) { // then save its task before disconnecting
        int task_index = worker->assigned_task_index;
        enqueue_pending_task(&job->pending_tasks, task_index);
        printf("[MASTER] Worker disconnected (socket %d). Task %d queued in FIFO; pending: %d.\n",
               worker->socket, task_index + 1, job->pending_tasks.count);
    } else {
        printf("[MASTER] Available worker disconnected (socket %d), with no assigned task.\n",
               worker->socket);
        remove_available_worker(&job->available_workers, worker_index);
    }
    disconnect_worker(job, worker);
}

// Read the one-byte reply of a readable worker socket. Return 0 after a task
// confirmation or a recovered disconnection, or -1 for a protocol violation.
static int handle_worker_response(struct map_job *job, int worker_index) {
    struct worker_complete_info *worker = &job->workers[worker_index];
    char response;
    ssize_t received_bytes = receive_all(worker->socket, &response, sizeof(response));
    if (received_bytes <= 0) {
        discard_worker(job, worker_index);
        return 0;
    }

    // Only a busy worker may confirm its current assignment.
    if (response != WORKER_TASK_COMPLETED || worker->state != WORKER_BUSY) {
        fprintf(stderr, "[MASTER] Unexpected worker response on socket %d.\n", worker->socket);
        return -1;
    }
    printf("[MASTER] Task %d confirmed by worker on socket %d.\n",
           worker->assigned_task_index + 1, worker->socket);
    job->completed_task_count++;
    enqueue_available_worker(job, worker_index);
    return 0;
}

// Handle every worker reported by one select call before scheduling again.
// Scheduling may open a replacement connection that reuses a closed descriptor
// number; this fd_set must never be read as readiness for that new connection.
// Return 0 after the whole batch, or -1 on the first protocol violation.
static int handle_ready_workers(struct map_job *job, const fd_set *ready_sockets) {
    for (int worker_index = 0; worker_index < job->worker_record_count; worker_index++) {
        const struct worker_complete_info *worker = &job->workers[worker_index];
        if (!worker_is_connected(worker) || !FD_ISSET(worker->socket, ready_sockets)) {
            continue;
        }
        if (handle_worker_response(job, worker_index) < 0) {
            return -1;
        }
    }
    return 0;
}

// Alternate scheduling and waiting until every task has been confirmed.
// Return the process exit status: 0 on completion, 1 if waiting fails or a
// worker breaks the protocol, or 3 if unfinished work has no worker left.
static int run_until_all_tasks_confirmed(const struct master_config *config,
                                         const input_entry *files, struct map_job *job) {
    while (job->completed_task_count < job->total_task_count) {
        // Schedule before waiting or declaring exhaustion: unused reservations
        // can recover pending work even when no connected worker remains.
        dispatch_available_workers(config, files, job);
        if (job->active_worker_count == 0) {
            fprintf(stderr, "[MASTER] No workers available with unfinished work; exiting with status 3.\n");
            return 3;
        }

        fd_set ready_sockets;
        if (wait_for_worker_responses(job, &ready_sockets) < 0) {
            perror("[MASTER] Could not wait for worker responses");
            return 1;
        }
        if (handle_ready_workers(job, &ready_sockets) < 0) {
            return 1;
        }
    }
    return 0;
}

// ************* END OF TASK CONFIRMATION AND REASSIGNMENT
// ********************************************************************

// ********************************************************************
// ************* MAIN EXECUTION FLOW

int main(int argc, char *argv[]) {
    struct master_config config;
    if (parse_master_arguments(argc, argv, &config) < 0) {
        return 1;
    }

    // A single input file and a directory both become one list of input files.
    input_entry *files = NULL;
    size_t file_count = 0;
    int total_task_count = 0;
    if (collect_inputs(config.input_path, config.input_is_directory, config.block_size,
                       &files, &file_count, &total_task_count) < 0) {
        free_inputs(files, file_count);
        return 1;
    }
    // An empty input needs no worker reservation.
    if (total_task_count == 0) {
        free_inputs(files, file_count);
        return 0;
    }

    // The reservation lasts while this socket is open, so it stays open until teardown.
    int manager_socket = request_worker_reservation(&config);
    if (manager_socket < 0) {
        free_inputs(files, file_count);
        return 1;
    }

    // One worker record, one pending-task slot and one available-worker slot
    // per reserved worker: the reservation size bounds every collection.
    struct worker_complete_info worker_storage[config.worker_count];
    int pending_task_storage[config.worker_count];
    int available_worker_storage[config.worker_count];
    struct map_job job = {
        .workers = worker_storage,
        .worker_record_count = 0,
        .active_worker_count = 0,
        .available_workers = {
            .entries = available_worker_storage,
            .count = 0
        },
        .pending_tasks = {
            .entries = pending_task_storage,
            .capacity = config.worker_count,
            .head = 0,
            .count = 0
        },
        .total_task_count = total_task_count,
        .unassigned_task_count = total_task_count,
        .completed_task_count = 0
    };

    if (dispatch_initial_tasks(&config, files, manager_socket, &job) < 0) {
        int closed_connection_count = close_all_workers(&job);
        printf("[MASTER] Closed %d worker connections after reservation reply failure.\n",
               closed_connection_count);
        free_inputs(files, file_count);
        close(manager_socket);
        printf("[MASTER] Manager connection closed after reservation reply failure.\n");
        return 2;
    }

    int exit_status = run_until_all_tasks_confirmed(&config, files, &job);

    // Closing the manager socket releases the reservation for other clients.
    close_all_workers(&job);
    close(manager_socket);
    free_inputs(files, file_count);
    if (exit_status == 0) {
        printf("[MASTER] All tasks completed and confirmed.\n");
    }
    return exit_status;
}

// ************* END OF MAIN EXECUTION FLOW
// ********************************************************************
