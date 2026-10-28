#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/uio.h>
#include "common_srv.h"
#include "worker.h"
#include "manager.h"
#include "common.h"
#include "common_cln.h"
#include <sys/wait.h>
#include <libgen.h>
#include <string.h>
#include <sys/sendfile.h>
#include <errno.h>
#include <limits.h>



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

// Return 0 after receiving the field, or -1 if the connection cannot supply it.
// The caller retains ownership of the socket.
static int receive_task_integer(int client_socket, int *value, const char *field_name) {
    // TODO: Handle interrupted/short reads explicitly; MSG_WAITALL can return early.
    // Retain the existing single-recv behavior until transport fixes are approved.
    ssize_t received_bytes = recv(client_socket, value, sizeof(*value), MSG_WAITALL);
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

    *value = ntohl(*value);
    return 0;
}

// Each string is preceded by its byte length, including the terminating NULL.
// Allocated storage belongs to the task, even if receiving its contents fails.
static int receive_task_string(int client_socket, char **value, const char *field_name) {
    int string_length;
    if (receive_task_integer(client_socket, &string_length, field_name) < 0) {
        return -1;
    }

    // TODO: Validate length limits, allocation success and the terminating NULL before
    // using untrusted strings; input hardening is outside this structural increment.
    *value = malloc(string_length);
    // TODO: Handle interrupted/short string reads along with the integer transport fix.
    ssize_t received_bytes = recv(client_socket, *value, string_length, MSG_WAITALL);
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

    printf("[WORKER] Received %s: %s.\n", field_name, *value);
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

    // TODO: Validate block values and argument count, including allocation overflow
    // and failure; malformed requests remain outside this structural increment.
    // execvp requires the program at index 0 and a NULL after the last argument.
    // por qué el +2?
    task->arguments = malloc((task->argument_count + 2) * sizeof(char *));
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
                             int block_pipe[2]) {
    close(block_pipe[1]);
    // TODO: Check dup2 and open failures before execvp; otherwise the program can
    // inherit incorrect streams. Error handling is deferred from this refactor.
    dup2(block_pipe[0], STDIN_FILENO);
    close(block_pipe[0]);

    int output_descriptor = open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (output_descriptor < 0) {
        fprintf(stderr, "[WORKER] Could not open task output %s: %s.\n",
                output_path, strerror(errno));
    }
    dup2(output_descriptor, STDOUT_FILENO);
    close(output_descriptor);

    // TODO: Close inherited listening/client sockets in the child so execvp does
    // not prolong their lifetime; descriptor ownership needs a separate cleanup.
    execvp(task->arguments[0], task->arguments);
    fprintf(stderr, "[WORKER] Could not execute program %s: %s.\n",
            task->program, strerror(errno));
    exit(1);
}

// Borrows the pipe's write end; the caller closes it to deliver EOF to the child.
static void stream_task_block(const struct task_request *task, int pipe_write_descriptor) {
    // TODO: Check input open failure and propagate transfer errors to the caller;
    // the existing acknowledgment policy is preserved in this structural increment.
    int input_descriptor = open(task->input_file, O_RDONLY);
    off_t input_offset = (off_t) task->block_index * task->block_size;
    int bytes_remaining = task->block_size;
    printf("[WORKER] Streaming input=%s; block=%d; offset=%ld; maximum bytes=%d.\n",
           task->input_file, task->block_index, input_offset, bytes_remaining);

    // sendfile updates input_offset after each transfer. The final block can be
    // shorter than block_size, so reaching EOF also ends the transfer.
    while (bytes_remaining > 0) {
        int bytes_sent = sendfile(pipe_write_descriptor, input_descriptor,
                                  &input_offset, bytes_remaining);
        if (bytes_sent < 0) {
            // TODO: Handle EINTR and SIGPIPE when the child stops reading; robust
            // transfer recovery is deferred to an error-handling increment.
            fprintf(stderr, "[WORKER] Could not stream input=%s; block=%d: %s.\n",
                    task->input_file, task->block_index, strerror(errno));
            break;
        }
        if (bytes_sent == 0) {
            break;
        }
        bytes_remaining -= bytes_sent;
    }

    close(input_descriptor);
}

// Borrows task data. Returns -1 on fork failure, otherwise 0 after the existing
// wait step; 0 does not certify program success (see the wait TODO below).
static int execute_task(const struct task_request *task) {
    // Keep the original input path intact for opening the file in the parent.
    const char *input_basename = strrchr(task->input_file, '/');
    input_basename = input_basename ? input_basename + 1 : task->input_file;
    // Existing suffix budget: '/', '-', five block digits, and the terminating NUL.
    // TODO: Size the path for arbitrary block indices and bound stack allocation;
    // more than five digits can truncate it. Path hardening is deferred.
    int output_path_length = strlen(task->output_directory) + strlen(input_basename) + 8;
    char output_path[output_path_length];
    snprintf(output_path, output_path_length, "%s/%s-%05d",
             task->output_directory, input_basename, task->block_index);
    printf("[WORKER] Starting program=%s; input=%s; block=%d; output=%s.\n",
           task->program, task->input_file, task->block_index, output_path);

    int block_pipe[2];
    // TODO: Check pipe creation and close both ends if fork fails; existing error
    // paths remain unchanged until the resource-handling increment.
    pipe(block_pipe);
    pid_t child_process = fork();
    if (child_process < 0) {
        perror("[WORKER] Could not create task process");
        return -1;
    }
    if (child_process == 0) {
        run_task_program(task, output_path, block_pipe);
    }

    close(block_pipe[0]);
    stream_task_block(task, block_pipe[1]);
    // EOF lets the processing program finish even when the final block is short.
    close(block_pipe[1]);
    // TODO: Use waitpid for this child, handle interruption and inspect exit status
    // before acknowledging success; changing the failure protocol is deferred.
    wait(NULL);
    return 0;
}

// ************* END OF TASK EXECUTION
// ********************************************************************

// ********************************************************************
// ************* FAILURE SIMULATION AFTER TASK RECEPTION

// Called only for a complete request, before creating output or executing it.
// The counter belongs to main so reconnecting clients do not reset the limit.
// This function intentionally terminates the worker when the limit is reached.
// This is the single function that keeps track of the number of tasks to failure.
static void simulate_failure_before_task(const struct task_request *task,
                                         int *requests_until_failure,
                                         int failure_request_number) {
    // -1 disables simulation; 0 is handled before accept in main.
    if (*requests_until_failure <= 0) {
        return;
    }

    (*requests_until_failure)--;
    if (*requests_until_failure == 0) {
        printf("[WORKER] Simulated failure before executing request %d: "
               "input=%s; block=%d; prior requests=%d; exit status=1.\n",
               failure_request_number, task->input_file, task->block_index,
               failure_request_number - 1);
        exit(1);
    }

    printf("[WORKER] Complete request accepted for execution: input=%s; block=%d; "
           "requests until simulated failure=%d.\n",
           task->input_file, task->block_index, *requests_until_failure);
}

// ************* END OF FAILURE SIMULATION AFTER TASK RECEPTION
// ********************************************************************

// The failure counter is shared across connections and advances only for complete tasks.
void connection_handler(int client_socket, int *requests_until_failure, int failure_request_number) {
    while (1) {
        struct task_request task = {0};
        printf("[WORKER] Waiting for a task from the connected client.\n");
        if (receive_task(client_socket, &task) < 0) {
            // TODO: Release partially received task data before closing the connection;
            // the existing leak is retained pending a separate resource-cleanup increment.
            break;
        }

        // checks if failure must be simulated and updates the number for it
        simulate_failure_before_task(&task, requests_until_failure, failure_request_number);

        if (execute_task(&task) < 0) {
            // TODO: Free the task on execution failure as part of resource cleanup.
            break;
        }

        // Preserve the existing one-byte acknowledgment after the execution step.
        // TODO: Handle interrupted writes and SIGPIPE on client disconnect; transport
        // hardening is deferred alongside execution-result validation.
        char acknowledgment = 'K';
        if (write(client_socket, &acknowledgment, sizeof(acknowledgment)) != sizeof(acknowledgment)) {
            perror("[WORKER] Could not send task acknowledgment");
        } else {
            printf("[WORKER] Task acknowledgment sent: input=%s; block=%d.\n",
                   task.input_file, task.block_index);
        }

        // ************* LIBERO MEMORIA
        // TODO: Free the argument strings and array after execution; they currently leak.
        // Resource cleanup changes are deferred to a separate increment.
        free(task.program);
        free(task.input_file);
        free(task.output_directory);
    }

    // ************* CIERRO EL SOCKET CON EL MAESTRO
    close(client_socket);
    printf("conexión del cliente cerrada\n\n");
    printf("************************************************************************\n\n");
}









// ********************************************************************
// ************* FAILURE SIMULATION CONFIGURATION

// A missing argument disables simulation (-1). An explicit value must fit in
// a nonnegative int. Return -1 on invalid input, before any network setup.
static int configure_failure_simulation(const char *argument, int *requests_until_failure) {
    *requests_until_failure = -1;
    if (argument != NULL) {
        char *end;
        errno = 0;
        long request_limit = strtol(argument, &end, 10);
        if (errno == ERANGE || end == argument || *end != '\0' ||
            request_limit < 0 || request_limit > INT_MAX) {
            fprintf(stderr, "[WORKER] requests_until_failure must be an integer between 0 and %d.\n",
                    INT_MAX);
            return -1;
        }
        *requests_until_failure = (int) request_limit;
    }

    if (*requests_until_failure < 0) {
        printf("[WORKER] Failure simulation disabled.\n");
    } else if (*requests_until_failure == 0) {
        printf("[WORKER] Failure scheduled after registration and before accepting a client.\n");
    } else {
        printf("[WORKER] Failure scheduled upon complete reception of request %d, before execution.\n",
               *requests_until_failure);
    }
    return 0;
}

// Called after registration, before accept. Exiting here intentionally leaves
// the manager with an unavailable worker, as required by the zero-limit scenario.
static void simulate_failure_before_accept(int requests_until_failure) {
    if (requests_until_failure == 0) {
        printf("[WORKER] Simulated failure before accept: registration completed; "
               "no client accepted; no task received or executed; exit status=1.\n");
        exit(1);
    }
}

// ************* END OF FAILURE SIMULATION CONFIGURATION
// ********************************************************************

int main(int argc, char *argv[]) {

    if (argc != 3 && argc != 4) {
        fprintf(stderr, "[WORKER] Usage: %s manager_host manager_port [requests_until_failure]\n", argv[0]);
        return 1;
    }

    // Keep the countdown in main so it survives successive client connections.
    int requests_until_failure;
    if (configure_failure_simulation(argc == 4 ? argv[3] : NULL,
                                     &requests_until_failure) < 0) {
        return 1;
    }
    // Preserve the original limit for diagnostics as the countdown decreases.
    int failure_request_number = requests_until_failure;

    int s, s_conec, s_manager;
    unsigned int addr_size;
    struct sockaddr_in clnt_addr;
    unsigned short puerto_serv;
    char id = 'W';
    char ok;
    


    // ********************************************************************
    // ************* CREO EL SOCKET SERVIDOR (al que se conectaran los Maestros para enviarle tareas)
    // ************* y lo preparo para aceptar conexiones
    // ************* (Ademas, el SO elige el puerto y devuelve el puerto elegido en formato red)
    if ((s=create_socket_srv(0, &puerto_serv)) < 0) return 1;

    // ************* IMPRIMO EL PUERTO ASIGNADO. Para depurar.
    printf("Puerto asignado (formato de red) %hu\n", puerto_serv);

    // ************* HASTA AQUI FUE LA OPERACION DE CREAR EL SOCKET Y PUERTO SERVIDOR
    // ************* (al que se conectaran los Maestros para enviarme tareas)
    // ********************************************************************





    // ********************************************************************
    // ************* ME DOY DE ALTA CON EL MANAGER

    // ************* CREO EL SOCKET CLIENTE QUE SE VA A CONECTAR AL MANAGER
    // ************* y lo CONECTO
    if ((s_manager=create_socket_cln_by_name(argv[1], argv[2]))<0) return 1;


    // ************* ENVIO AL MANAGER LA PETICION DE DARME DE ALTA 
    // ************* que se identifica con el IDENTIFICADOR 'W' (por ser Trabajador)
    if (write(s_manager, &id, sizeof(char))<0) {
        perror("error en write del ID de Trabajador (W)"); close(s_manager); return 1;
    }

    // ************* ENVIO AL MANAGER EL PUERTO DE SERVIDOR MIO (al que se conectaran los Maestros para enviarme tareas)
    // ************* (en formato red)
    if (write(s_manager, &puerto_serv, sizeof(unsigned short))<0) {
        perror("error en write del Puerto de Servidor (en formato red) del trabajador"); close(s_manager); return 1;
    }

    // ************* ESPERO A RECIBIR LA RESPUESTA DEL MANAGER
    // ************* un caracter 'K' que se refiere a OK (operacion de Dada de Alta: Exitosa)
    if (recv(s_manager, &ok, sizeof(char), MSG_WAITALL) != sizeof(char)) {
        perror("error en recv la respuesta de confirmacion del Manager"); close(s_manager); return 1;
    }

    // ************* AL RECIBIR EL OK CIERRO MI SOCKET CLIENTE, EL QUE ESTABA CONECTADO CON EL MANAGER
    if(ok == 'K'){
        close(s_manager);
        printf("conexión con el Manager cerrada\n\n");
    }
    else{
        perror("error en el caracter recibido por el Manager, no es OK (K)"); close(s_manager); return 1;
    }

    // ************* HASTA AQUI FUE LA OPERACION DE DARME DE ALTA CON EL MANAGER
    // ********************************************************************





    // ********************************************************************
    // ************* AHORA ESPERO A QUE SE CONECTE UN MAESTRO Y ME MANDE TAREAS
    while(1) {
        addr_size=sizeof(clnt_addr);
        simulate_failure_before_accept(requests_until_failure);
        // acepta la conexión
        if ((s_conec=accept(s, (struct sockaddr *)&clnt_addr, &addr_size))<0){
            perror("error en accept");
            close(s);
            return 1;
        }
        printf("conectado cliente con ip %s y puerto %u (formato red)\n",
                inet_ntoa(clnt_addr.sin_addr), clnt_addr.sin_port); // se escribe la ip en formato decimal y en formato de host, el puerto sí sigue en formato de red
        connection_handler(s_conec, &requests_until_failure, failure_request_number);
    }
    close(s); // cierra el socket general
    return 0;
}


