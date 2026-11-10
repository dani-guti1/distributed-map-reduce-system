#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sendfile.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common.h"
#include "common_cln.h"
#include "common_srv.h"
#include "manager.h"
#include "worker.h"

// ********************************************************************
// ************* FAILURE SIMULATION

// Optional crash used to test the map client's recovery. The countdown lives in
// main so it continues across successive client connections.
struct failure_simulation {
    // -1 disables the simulation; 0 fails before accepting any client;
    // N > 0 fails on receiving the Nth complete task, before executing it.
    int requests_until_failure;
    // The original N, kept only to report which request triggered the failure.
    int configured_failure_request;
};

// A missing argument disables simulation (-1). An explicit value must fit in
// a nonnegative int. Return -1 on invalid input, before any network setup.
static int configure_failure_simulation(const char *argument,
                                        struct failure_simulation *simulation) {
    simulation->requests_until_failure = -1;
    if (argument != NULL) {
        char *parse_end;
        errno = 0;
        long request_limit = strtol(argument, &parse_end, 10);
        if (errno == ERANGE || parse_end == argument || *parse_end != '\0' ||
            request_limit < 0 || request_limit > INT_MAX) {
            fprintf(stderr, "[WORKER] requests_until_failure must be an integer between 0 and %d.\n",
                    INT_MAX);
            return -1;
        }
        simulation->requests_until_failure = (int) request_limit;
    }
    simulation->configured_failure_request = simulation->requests_until_failure;

    if (simulation->requests_until_failure < 0) {
        printf("[WORKER] Failure simulation disabled.\n");
    } else if (simulation->requests_until_failure == 0) {
        printf("[WORKER] Failure scheduled after registration and before accepting a client.\n");
    } else {
        printf("[WORKER] Failure scheduled upon complete reception of request %d, before execution.\n",
               simulation->requests_until_failure);
    }
    return 0;
}

// Called once, after registration and before the first accept. Exiting here
// leaves the manager with a registered but unreachable worker, which is how the
// map client's connection-failure handling is tested.
static void simulate_failure_before_accept(const struct failure_simulation *simulation) {
    if (simulation->requests_until_failure == 0) {
        printf("[WORKER] Simulated failure before accept: registration completed; "
               "no client accepted; no task received or executed; exit status=1.\n");
        exit(1);
    }
}

// Called only for a complete request, before creating output or executing it.
// This is the only place where the countdown advances, and it terminates the
// worker when the configured request is reached.
// The input file and block index only identify the request in diagnostics.
static void simulate_failure_before_task(struct failure_simulation *simulation,
                                         const char *input_file, int block_index) {
    // Disabled (-1) or already handled before accept (0).
    if (simulation->requests_until_failure <= 0) {
        return;
    }

    simulation->requests_until_failure--;
    if (simulation->requests_until_failure == 0) {
        printf("[WORKER] Simulated failure before executing request %d: "
               "input=%s; block=%d; prior requests=%d; exit status=1.\n",
               simulation->configured_failure_request, input_file, block_index,
               simulation->configured_failure_request - 1);
        exit(1);
    }

    printf("[WORKER] Complete request accepted for execution: input=%s; block=%d; "
           "requests until simulated failure=%d.\n",
           input_file, block_index, simulation->requests_until_failure);
}

// ************* END OF FAILURE SIMULATION
// ********************************************************************

// ********************************************************************
// ************* MANAGER REGISTRATION

// Owns and closes the registration socket on every path after connecting.
// The task port is already in network byte order; send it without conversion.
// Return 0 only for the manager's confirmation byte, or -1 on registration failure.
static int register_with_manager(const char *manager_host, const char *manager_port,
                                 unsigned short task_port_in_network_order) {
    int manager_socket;
    char worker_identifier = MANAGER_REQUEST_WORKER_REGISTRATION;
    char registration_reply;

    if ((manager_socket = create_socket_cln_by_name(manager_host, manager_port)) < 0) {
        return -1;
    }

    // Registration sends the request byte, then the task port in network byte order.
    if (send_all(manager_socket, &worker_identifier, sizeof(worker_identifier)) < 0) {
        perror("[WORKER] Could not send worker registration identifier");
        close(manager_socket);
        return -1;
    }
    if (send_all(manager_socket, &task_port_in_network_order,
                 sizeof(task_port_in_network_order)) < 0) {
        perror("[WORKER] Could not send worker task port");
        close(manager_socket);
        return -1;
    }

    ssize_t received_bytes = receive_all(manager_socket, &registration_reply,
                                        sizeof(registration_reply));
    if (received_bytes != sizeof(registration_reply)) {
        if (received_bytes < 0) {
            perror("[WORKER] Could not receive manager registration reply");
        } else {
            fprintf(stderr, "[WORKER] Manager disconnected before confirming registration.\n");
        }
        close(manager_socket);
        return -1;
    }
    if (registration_reply == MANAGER_REGISTRATION_CONFIRMED) {
        close(manager_socket);
        printf("[WORKER] Registration confirmed; manager connection closed.\n");
    } else {
        // A protocol mismatch does not set errno; hex also identifies nonprintable bytes.
        fprintf(stderr, "[WORKER] Unexpected manager registration reply: "
                "received byte 0x%02X; expected '%c'.\n",
                (unsigned int) (unsigned char) registration_reply,
                MANAGER_REGISTRATION_CONFIRMED);
        close(manager_socket);
        return -1;
    }
    return 0;
}

// ************* END OF MANAGER REGISTRATION
// ********************************************************************

// ********************************************************************
// ************* TASK RECEPTION

// A task owns its received strings and argument array. arguments[0] aliases program.
struct task_request {
    char *program;
    char *input_file;
    char *output_directory;
    int block_size;
    int block_index;
    int argument_count;
    char **arguments;
};

// Release a complete or partially received task; the caller still owns its sockets.
static void free_task_request(struct task_request *task) {
    if (task->arguments != NULL) {
        // Index 0 aliases program. Unreceived argument slots are initialized to NULL.
        for (int argument_index = 0; argument_index < task->argument_count; argument_index++) {
            free(task->arguments[argument_index + 1]);
        }
        free(task->arguments);
    }
    free(task->program);
    free(task->input_file);
    free(task->output_directory);
    *task = (struct task_request) {0};
}

// Return 0 after receiving the field, or -1 if the connection cannot supply it.
// The caller retains ownership of the socket.
static int receive_task_integer(int client_socket, int *value, const char *field_name) {
    ssize_t received_bytes = receive_all(client_socket, value, sizeof(*value));
    if (received_bytes != sizeof(*value)) {
        if (received_bytes < 0) {
            fprintf(stderr, "[WORKER] Could not receive %s: %s.\n",
                    field_name, strerror(errno));
        } else {
            printf("[WORKER] Client disconnected while receiving %s (%zd/%zu bytes).\n",
                   field_name, received_bytes, sizeof(*value));
        }
        return -1;
    }

    *value = (int) ntohl((uint32_t) *value);
    return 0;
}

// Each string is preceded by its byte length, including the terminating NUL.
// Allocated storage belongs to the task, even if receiving its contents fails.
static int receive_task_string(int client_socket, char **value, const char *field_name) {
    int string_length;
    if (receive_task_integer(client_socket, &string_length, field_name) < 0) {
        return -1;
    }

    // The length comes from the network, so bound it before allocating: a
    // malformed client could otherwise make the worker allocate up to 2 GiB.
    // A valid string holds at least its terminating NUL. The map client checks
    // the same upper limit before reserving workers.
    if (string_length < 1 || string_length > WORKER_MAX_TASK_STRING_LENGTH) {
        fprintf(stderr, "[WORKER] Invalid %s length %d; expected 1..%d bytes.\n",
                field_name, string_length, WORKER_MAX_TASK_STRING_LENGTH);
        return -1;
    }

    *value = malloc(string_length);
    if (*value == NULL) {
        fprintf(stderr, "[WORKER] Could not allocate %d bytes for %s: %s.\n",
                string_length, field_name, strerror(errno));
        return -1;
    }
    ssize_t received_bytes = receive_all(client_socket, *value, string_length);
    if (received_bytes != string_length) {
        if (received_bytes < 0) {
            fprintf(stderr, "[WORKER] Could not receive %s contents: %s.\n",
                    field_name, strerror(errno));
        } else {
            printf("[WORKER] Client disconnected while receiving %s contents (%zd/%d bytes).\n",
                   field_name, received_bytes, string_length);
        }
        return -1;
    }

    // Check before using the buffer as a C string; the length is at least 1.
    if ((*value)[string_length - 1] != '\0') {
        fprintf(stderr, "[WORKER] Received %s without a terminating NUL.\n", field_name);
        return -1;
    }

    printf("[WORKER] Received %s: %s.\n", field_name, *value);
    return 0;
}

// Validate numeric task fields before allocating arguments or executing a block.
static int validate_task_values(const struct task_request *task) {
    if (task->block_size <= 0) {
        fprintf(stderr, "[WORKER] Invalid block size %d; expected a positive value.\n",
                task->block_size);
        return -1;
    }
    if (task->block_index < 0) {
        fprintf(stderr, "[WORKER] Invalid block index %d; expected a nonnegative value.\n",
                task->block_index);
        return -1;
    }
    if (task->argument_count < 0) {
        fprintf(stderr, "[WORKER] Invalid argument count %d; expected a nonnegative value.\n",
                task->argument_count);
        return -1;
    }
    return 0;
}

// Receive one task in the client's wire order; return 0 only when all fields arrive.
// The handler owns the task's memory and closes the connection on failure.
static int receive_task(int client_socket, struct task_request *task) {
    if (receive_task_string(client_socket, &task->program, "program") < 0 ||
        receive_task_string(client_socket, &task->input_file, "input file") < 0 ||
        receive_task_string(client_socket, &task->output_directory, "output directory") < 0) {
        return -1;
    }

    if (receive_task_integer(client_socket, &task->block_size, "block size") < 0 ||
        receive_task_integer(client_socket, &task->block_index, "block index") < 0 ||
        receive_task_integer(client_socket, &task->argument_count, "argument count") < 0) {
        return -1;
    }

    if (validate_task_values(task) < 0) {
        return -1;
    }

    // execvp requires the program at index 0 and a NULL after the last argument.
    // The two extra slots hold the program name and the final NULL pointer.
    task->arguments = malloc((task->argument_count + 2) * sizeof(char *));
    if (task->arguments == NULL) {
        fprintf(stderr, "[WORKER] Could not allocate argument array for %d arguments: %s.\n",
                task->argument_count, strerror(errno));
        return -1;
    }
    // Make cleanup safe if reception stops before all arguments have arrived.
    for (int argument_index = 0; argument_index < task->argument_count; argument_index++) {
        task->arguments[argument_index + 1] = NULL;
    }
    task->arguments[0] = task->program;
    task->arguments[task->argument_count + 1] = NULL;

    for (int argument_index = 0; argument_index < task->argument_count; argument_index++) {
        printf("[WORKER] Receiving argument %d of %d.\n",
               argument_index + 1, task->argument_count);
        if (receive_task_string(client_socket, &task->arguments[argument_index + 1],
                                "program argument") < 0) {
            return -1;
        }
    }

    printf("[WORKER] Task received: input=%s; block=%d; block size=%d; arguments=%d.\n",
           task->input_file, task->block_index, task->block_size, task->argument_count);
    return 0;
}

// ************* END OF TASK RECEPTION
// ********************************************************************

// ********************************************************************
// ************* TASK EXECUTION

// Runs only in the forked child. Its stdout becomes the task output file;
// worker diagnostics must stay on stderr after redirection.
static void run_task_program(const struct task_request *task, const char *output_path,
                             int pipe_descriptors[2], int listening_socket,
                             int client_socket) {
    // Drop the child's socket references before redirection can reuse their numbers.
    // The parent keeps its own references for accepting clients and sending replies.
    if (close(listening_socket) < 0 || close(client_socket) < 0) {
        fprintf(stderr, "[WORKER] Could not close inherited worker sockets: %s.\n",
                strerror(errno));
        _exit(EXIT_FAILURE);
    }
    close(pipe_descriptors[1]);
    // Execute only after both task streams are ready. _exit avoids flushing
    // stdio buffers inherited from the parent when child preparation fails.
    if (dup2(pipe_descriptors[0], STDIN_FILENO) < 0) {
        fprintf(stderr, "[WORKER] Could not redirect task input: %s.\n", strerror(errno));
        close(pipe_descriptors[0]);
        _exit(EXIT_FAILURE);
    }
    if (pipe_descriptors[0] != STDIN_FILENO) {
        close(pipe_descriptors[0]);
    }

    int output_descriptor = open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (output_descriptor < 0) {
        fprintf(stderr, "[WORKER] Could not open task output %s: %s.\n",
                output_path, strerror(errno));
        close(STDIN_FILENO);
        _exit(EXIT_FAILURE);
    }
    if (dup2(output_descriptor, STDOUT_FILENO) < 0) {
        fprintf(stderr, "[WORKER] Could not redirect task output to %s: %s.\n",
                output_path, strerror(errno));
        close(output_descriptor);
        close(STDIN_FILENO);
        _exit(EXIT_FAILURE);
    }
    if (output_descriptor != STDOUT_FILENO) {
        close(output_descriptor);
    }

    execvp(task->arguments[0], task->arguments);
    fprintf(stderr, "[WORKER] Could not execute program %s: %s.\n",
            task->program, strerror(errno));
    _exit(EXIT_FAILURE);
}

// Owns the input descriptor and borrows the pipe's write end.
// Return 0 after sending the block or reaching EOF, or -1 on input/transfer error.
static int stream_task_block(const struct task_request *task, int pipe_write_descriptor) {
    int input_descriptor = open(task->input_file, O_RDONLY);
    if (input_descriptor < 0) {
        fprintf(stderr, "[WORKER] Could not open task input=%s; block=%d: %s.\n",
                task->input_file, task->block_index, strerror(errno));
        return -1;
    }

    off_t input_offset = (off_t) task->block_index * task->block_size;
    int bytes_remaining = task->block_size;
    int transfer_result = 0;
    printf("[WORKER] Streaming input=%s; block=%d; offset=%ld; maximum bytes=%d.\n",
           task->input_file, task->block_index, input_offset, bytes_remaining);

    // sendfile advances the offset; a short write leaves more bytes to send.
    // EOF is valid because the final block can be shorter than block_size.
    while (bytes_remaining > 0) {
        ssize_t bytes_sent = sendfile(pipe_write_descriptor, input_descriptor,
                                     &input_offset, bytes_remaining);
        if (bytes_sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "[WORKER] Could not stream input=%s; block=%d: %s.\n",
                    task->input_file, task->block_index, strerror(errno));
            transfer_result = -1;
            break;
        }
        if (bytes_sent == 0) {
            break;
        }
        bytes_remaining -= (int) bytes_sent;
    }

    close(input_descriptor);
    return transfer_result;
}

// Called only by the sequential parent after fork, so the child does not inherit
// this temporary signal policy. The caller still owns and closes the pipe.
static int stream_task_block_safely(const struct task_request *task,
                                  int pipe_write_descriptor) {
    struct sigaction ignored_signal = {0};
    struct sigaction previous_signal;
    ignored_signal.sa_handler = SIG_IGN;
    sigemptyset(&ignored_signal.sa_mask);

    // A closed reader must produce EPIPE instead of terminating the worker.
    if (sigaction(SIGPIPE, &ignored_signal, &previous_signal) < 0) {
        fprintf(stderr, "[WORKER] Could not ignore SIGPIPE for input=%s; block=%d: %s.\n",
                task->input_file, task->block_index, strerror(errno));
        return -1;
    }

    int transfer_result = stream_task_block(task, pipe_write_descriptor);

    // Restore the prior disposition even when opening or transferring failed.
    if (sigaction(SIGPIPE, &previous_signal, NULL) < 0) {
        fprintf(stderr, "[WORKER] Could not restore SIGPIPE for input=%s; block=%d: %s.\n",
                task->input_file, task->block_index, strerror(errno));
        return -1;
    }
    return transfer_result;
}

// Reap only this task's child. Return 0 for normal exit with status zero, or -1.
// Task data is borrowed only to identify the program and block in diagnostics.
static int wait_for_task_process(pid_t child_process, const struct task_request *task) {
    int child_status;
    pid_t wait_result;
    do {
        // An interrupted wait has not collected the child; keep waiting for it.
        wait_result = waitpid(child_process, &child_status, 0);
    } while (wait_result < 0 && errno == EINTR);

    if (wait_result < 0) {
        fprintf(stderr, "[WORKER] Could not wait for program=%s; block=%d: %s.\n",
                task->program, task->block_index, strerror(errno));
        return -1;
    }

    // Decode the exit code only for a normal exit; signals have a separate status.
    if (WIFEXITED(child_status)) {
        int exit_status = WEXITSTATUS(child_status);
        if (exit_status == EXIT_SUCCESS) {
            printf("[WORKER] Task program completed: program=%s; block=%d; exit status=0.\n",
                   task->program, task->block_index);
            return 0;
        }
        fprintf(stderr, "[WORKER] Program=%s; block=%d exited with status %d.\n",
                task->program, task->block_index, exit_status);
    } else if (WIFSIGNALED(child_status)) {
        fprintf(stderr, "[WORKER] Program=%s; block=%d terminated by signal %d.\n",
                task->program, task->block_index, WTERMSIG(child_status));
    } else {
        fprintf(stderr, "[WORKER] Program=%s; block=%d returned an unexpected child status.\n",
                task->program, task->block_index);
    }
    return -1;
}

// Borrows task data and parent sockets; only the child closes its socket copies.
// Return 0 only after successful transfer and child exit;
// return -1 on preparation, transfer, signal-policy or child failure.
static int execute_task(const struct task_request *task, int listening_socket,
                        int client_socket) {
    // Keep the original input path intact for opening the file in the parent.
    const char *input_basename = strrchr(task->input_file, '/');
    input_basename = input_basename ? input_basename + 1 : task->input_file;
    // By design, output names use five decimal digits with leading zeros.
    // This assumes at most 100,000 blocks per input file (indices 0..99,999).
    // The limit is not enforced here; larger indices can truncate the output path.
    // Suffix budget: '/', '-', five block digits, and the terminating NUL.
    size_t output_path_length = strlen(task->output_directory) + strlen(input_basename) + 8;
    char output_path[output_path_length];
    snprintf(output_path, output_path_length, "%s/%s-%05d",
             task->output_directory, input_basename, task->block_index);
    printf("[WORKER] Starting program=%s; input=%s; block=%d; output=%s.\n",
           task->program, task->input_file, task->block_index, output_path);

    int pipe_descriptors[2];
    if (pipe(pipe_descriptors) < 0) {
        perror("[WORKER] Could not create task input pipe");
        return -1;
    }
    pid_t child_process = fork();
    if (child_process < 0) {
        perror("[WORKER] Could not create task process");
        // No child owns the read end when fork fails; both ends remain ours.
        close(pipe_descriptors[0]);
        close(pipe_descriptors[1]);
        return -1;
    }
    if (child_process == 0) { // It's the child
        run_task_program(task, output_path, pipe_descriptors, listening_socket, client_socket);
    }

    close(pipe_descriptors[0]);
    int transfer_result = stream_task_block_safely(task, pipe_descriptors[1]);
    // EOF lets the processing program finish even when the final block is short.
    close(pipe_descriptors[1]);
    // Always reap the child, including after a failed transfer. Returning early
    // would leave its status uncollected and could retain a zombie process.
    int child_result = wait_for_task_process(child_process, task);
    if (transfer_result < 0 || child_result < 0) {
        return -1;
    }
    printf("[WORKER] Task execution succeeded: input=%s; block=%d.\n",
           task->input_file, task->block_index);
    return 0;
}

// ************* END OF TASK EXECUTION
// ********************************************************************

// ********************************************************************
// ************* CLIENT CONNECTION HANDLING

// Serve every task a client sends on one connection, until it disconnects or a
// task fails. Borrows the listener (closed only in task children) and the
// failure simulation; owns and closes the accepted client socket.
static void handle_client_connection(int listening_socket, int client_socket,
                                     struct failure_simulation *simulation) {
    while (1) {
        struct task_request task = {0};
        printf("[WORKER] Waiting for a task from the connected client.\n");
        if (receive_task(client_socket, &task) < 0) {
            free_task_request(&task);
            break;
        }

        // The countdown advances only for complete tasks.
        simulate_failure_before_task(simulation, task.input_file, task.block_index);

        if (execute_task(&task, listening_socket, client_socket) < 0) {
            free_task_request(&task);
            // Closing without the completion byte lets the client detect the failure.
            break;
        }

        // Acknowledge only after both input transfer and task execution succeeded.
        char acknowledgment = WORKER_TASK_COMPLETED;
        if (send_all(client_socket, &acknowledgment, sizeof(acknowledgment)) < 0) {
            perror("[WORKER] Could not send task acknowledgment");
        } else {
            printf("[WORKER] Task acknowledgment sent: input=%s; block=%d.\n",
                   task.input_file, task.block_index);
        }

        // The response attempt is finished; neither outcome needs the task data.
        free_task_request(&task);
    }

    close(client_socket);
    printf("[WORKER] Client connection closed.\n");
}

// Accept clients one at a time: a worker serves a single map client at once.
// Returns only if accept fails; the caller still owns the listener.
static void serve_clients(int listening_socket, struct failure_simulation *simulation) {
    while (1) {
        struct sockaddr_in client_address;
        // accept() writes the address length, so reset it for every connection.
        socklen_t client_address_size = sizeof(client_address);
        int client_socket = accept_connection(listening_socket,
                                              (struct sockaddr *) &client_address,
                                              &client_address_size);
        if (client_socket < 0) {
            perror("[WORKER] Could not accept client connection");
            return;
        }
        printf("[WORKER] Client connected from %s:%u.\n",
               inet_ntoa(client_address.sin_addr),
               (unsigned int) ntohs(client_address.sin_port));
        handle_client_connection(listening_socket, client_socket, simulation);
    }
}

// ************* END OF CLIENT CONNECTION HANDLING
// ********************************************************************

// ********************************************************************
// ************* MAIN EXECUTION FLOW

int main(int argc, char *argv[]) {
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "[WORKER] Usage: %s manager_host manager_port "
                "[requests_until_failure]\n", argv[0]);
        return 1;
    }
    if (parse_port(argv[2], NULL) < 0) {
        fprintf(stderr, "[WORKER] Manager port must be decimal digits in the range 0..65535.\n");
        return 1;
    }
    struct failure_simulation simulation;
    if (configure_failure_simulation(argc == 4 ? argv[3] : NULL, &simulation) < 0) {
        return 1;
    }

    // Port 0 lets the OS choose the task port. The helper returns it in network
    // byte order, which is also the order the registration message requires.
    unsigned short task_port_in_network_order;
    int listening_socket = create_socket_srv(0, &task_port_in_network_order);
    if (listening_socket < 0) {
        return 1;
    }
    printf("[WORKER] Task listener created on port %u.\n",
           (unsigned int) ntohs(task_port_in_network_order));

    if (register_with_manager(argv[1], argv[2], task_port_in_network_order) < 0) {
        close(listening_socket);
        return 1;
    }
    simulate_failure_before_accept(&simulation);

    // Serving only ends when accepting a client fails.
    serve_clients(listening_socket, &simulation);
    close(listening_socket);
    return 1;
}

// ************* END OF MAIN EXECUTION FLOW
// ********************************************************************
