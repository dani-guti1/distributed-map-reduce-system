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
// ************* ENVIO UNA TAREA CON EL MISMO PROTOCOLO EN CADA ASIGNACION
// Centralizo el envío para usarlo tanto con tareas nuevas como pendientes.
static int send_task(int s_trabajador, const char *program, const char *input_file,
                     const char *output_dir, int blocksize, int local_block,
                     int argc_program, char **argv) {
    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA ****************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_program = strlen(program) + 1; // para incluir el \n
    len_program = htonl(len_program); // lo paso a formato red
    if (send_all(s_trabajador, &len_program, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el PROGRAMA"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA
    // no se usa & porque ya es un puntero
    if (send_all(s_trabajador, program, strlen(program) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el PROGRAMA"); return -1;
    }
    // *****************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL FICHERO DE ENTRADA *************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_input_file = strlen(input_file) + 1; // para incluir el \n
    len_input_file = htonl(len_input_file); // lo paso a formato red
    if (send_all(s_trabajador, &len_input_file, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el INPUT FILE"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL INPUT FILE
    // no se usa & porque ya es un puntero
    if (send_all(s_trabajador, input_file, strlen(input_file) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el INPUT FILE"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL DIRECTORIO DE SALIDA *************************
    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
    int len_output_dir = strlen(output_dir) + 1; // para incluir el \n
    len_output_dir = htonl(len_output_dir); // lo paso a formato red
    if (send_all(s_trabajador, &len_output_dir, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el OUTPUT DIRECTORY"); return -1;
    }
    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL OUTPUT DIRECTORY
    // no se usa & porque ya es un puntero
    if (send_all(s_trabajador, output_dir, strlen(output_dir) + 1)<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el OUTPUT DIRECTORY"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL TAMANO DE BLOQUE ****************************
    blocksize = htonl(blocksize); // lo paso a formato red
    if (send_all(s_trabajador, &blocksize, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del TAMANO DE BLOQUE"); return -1;
    }
    blocksize = ntohl(blocksize); // lo regreso al formato de mi maquina
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NUMERO DE BLOQUE ****************************
    // Envío el bloque relativo al fichero, no el índice global de la tarea.
    int num_bloque = local_block;
    num_bloque = htonl(num_bloque); // lo paso a formato red
    if (send_all(s_trabajador, &num_bloque, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE BLOQUE"); return -1;
    }
    // *********************************************************************************************



    // ************************ ENVIO AL TRABAJADOR EL NÚMERO DE ARGUMENTOS DE PROGRAM *************
    argc_program = htonl(argc_program); // lo paso a formato red
    if (send_all(s_trabajador, &argc_program, sizeof(int))<0) {
        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE ARGUMENTOS"); return -1;
    }
    argc_program = ntohl(argc_program); // lo regreso al formato de mi maquina
    // *********************************************************************************************



    // ************************ BUCLE DE ENVIO DE ARGUMENTOS ***************************************
    for(int i=0; i < argc_program; i++){
        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO ********************
        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
        int len_argumento = strlen(argv[8+i]) + 1; // para incluir el \n
        len_argumento = htonl(len_argumento); // lo paso a formato red
        if (send_all(s_trabajador, &len_argumento, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el ARGUMENTO"); return -1;
        }
        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO
        // no se usa & porque ya es un puntero
        if (send_all(s_trabajador, argv[8+i], strlen(argv[8+i]) + 1)<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el ARGUMENTO"); return -1;
        }
        // *****************************************************************************************
    }
    // *********************************************************************************************

    return 0;
}
// ************* HASTA AQUI EL ENVIO COMPLETO DE UNA TAREA
// ********************************************************************

int main(int argc, char *argv[]) {
    if (argc<8) {
        fprintf(stderr, "Usage: %s manager_host manager_port num_workers blocksize input_file output_dir program args...\n", argv[0]);
        return 1;
    }
    // recogida de argumentos
    int nworkers = atoi(argv[3]);
    int blocksize = atoi(argv[4]);
    char * input_file = argv[5];
    char * output_dir = argv[6];
    char * program = argv[7];

    // verificación de argumentos
    if (nworkers < 1) {
        fprintf(stderr, "número de workers inválido\n"); return 1;
    }
    if (blocksize < 1) {
        fprintf(stderr, "blocksize inválido\n"); return 1;
    }
    int res, is_dir, is_reg_file, is_readable, is_writable, is_executable;
    size_t input_file_size;
    res = file_info(input_file, &is_reg_file, &is_dir, &is_readable, NULL, NULL, &input_file_size);
    if ((res == -1) || (!is_reg_file && !is_dir) || !is_readable) {
        fprintf(stderr, "fichero de entrada inválido\n"); return 1;
    }
    // Guardo el tipo de entrada antes de reutilizar is_dir para validar la salida.
    int input_is_dir = is_dir;
    res = file_info(output_dir, NULL, &is_dir, NULL, &is_writable, NULL, NULL);
    if ((res == -1) || !is_dir || !is_writable) {
        fprintf(stderr, "directorio de salida inválido\n"); return 1;
    }
    res = file_info(program, &is_reg_file, NULL, NULL, NULL, &is_executable, NULL);
    if ((res == -1) || !is_reg_file || !is_executable) {
        fprintf(stderr, "programa inválido\n"); return 1;
    }

    // ************* CREO UNA VARIABLE QUE ES EL NUMERO DE ARGUMENTOS DE EL PROGRAMA
    int argc_program = argc - 8;

    
    // ********************************************************************
    // ************* PREPARO LOS FICHEROS Y EL NUMERO TOTAL DE TAREAS
    input_entry *files = NULL;
    size_t file_count = 0;
    int num_blocks = 0;
    // La misma lista sirve para una entrada individual o para un directorio.
    if (collect_inputs(input_file, input_is_dir, blocksize,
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


    // ********************************************************************
    // ************* CREO EL SOCKET CLIENTE QUE SE VA A CONECTAR AL MANAGER
    // ************* y lo CONECTO
    int s_manager;
    if ((s_manager=create_socket_cln_by_name(argv[1], argv[2]))<0) return 1;


    // ************* ENVIO AL MANAGER LA PETICION DE RESERVA 
    // ************* que se identifica con el IDENTIFICADOR 'M' (por ser Maestro)
    char id = 'M';
    if (write(s_manager, &id, sizeof(char))<0) {
        perror("[Maestro] -conectado con Manager- Error en write del Identificador de Operacion de Reserva de Trabajadores (M)"); close(s_manager); return 1;
    }

    // ************* ENVIO AL MANAGER EL NUMERO DE TRABAJADORES QUE QUIERO RESERVAR
    if (write(s_manager, &nworkers, sizeof(int))<0) {
        perror("[Maestro] -conectado con Manager- Error en write del Numero de Trabajadores que quiero reservar"); close(s_manager); return 1;
    }

    // ************* HASTA AQUI FUE LO QUE LE ENVIA AL MANAGER
    // ********************************************************************

    






    // ************* CREO UN ARRAY QUE CONTENDRA TANTOS ELEMENTOS COMO TRABAJADORES
    // ************* CADA ELEMENTO SERA UN SOCKET CONECTADO CON UN TRABAJADOR
    int sockets_trabajadores[nworkers];
    // ********************************************************************
    // ************* PREPARO EL REGISTRO DE TAREAS Y LA COLA FIFO DE PENDIENTES
    // Cada posición identifica un socket y la tarea global que espera confirmación.
    // El valor -1 en tareas_asignadas indica un trabajador disponible y conectado.
    int tareas_asignadas[nworkers];
    // Cada trabajador se descarta una sola vez (cuando se cae): aporta como máximo una tarea a la cola.
    int tareas_pendientes[nworkers];
    int inicio_pendientes = 0;
    int num_pendientes = 0;
    // ************* HASTA AQUI LAS ESTRUCTURAS DE SEGUIMIENTO DEL TRABAJO
    // ********************************************************************


    // ********************************************************************
    // ************* DISTINGO LOS TRABAJADORES RESERVADOS DE LOS CONECTADOS
    // Debo recibir todas las direcciones, aunque algunas conexiones fallen.
    int trabajadores_reservados = nworkers;
    // Solo guardo sockets válidos, sin huecos por trabajadores descartados.
    int trabajadores_conectados = 0;
    // ********************************************************************


    // ************* EL TOTAL SUMA LOS BLOQUES DE TODOS LOS FICHEROS DE ENTRADA

    // ************* QUIERO SEPARAR DOS VARIABLES QUE INICIAN CON EL MISMO CONTENIDO
    // ************* PERO UNA NO SE VA A MODIFICAR (num_blocks), Y OTRA SI (tareas_left)
    int tareas_left = num_blocks;




    // *************************************************************************************
    // ****************************** BUCLE DE ENVIO DE TAREAS *****************************
    // *************************************************************************************
    for(int i=0; i<trabajadores_reservados; i++){

        // ************************************************************************************************
        // ************* RECIBO DEL MANAGER
        // ************* (LA INFORMACION DE LOS TRABAJADORES)

        // ************* RECIBO LA IP DEL TRABAJADOR
        unsigned int ip_trabaj;
        if((res=recv(s_manager, &ip_trabaj, sizeof(unsigned int), MSG_WAITALL)) != sizeof(unsigned int)){
            if (res!=0) perror("[Maestro] -conectado con Manager- Error en recv al recibir la IP del Trabajador que el Manager me ha reservado");
            close(s_manager);
            printf("conexión con el Manager cerrada\n\n");
            return 2;
        }
        // ************* SI LA IP = INADDR_NONE, ERROR
        // ************* EL MANAGER ME ESTA COMUNICANDO QUE NO SE HA PODIDO SATISFACER LA PETICION DE RESERVA
        if(ip_trabaj==INADDR_NONE){
            perror("[Maestro] -conectado con Manager- ERROR, no se ha podido satisfacer la peticion de reserva");
            close(s_manager);
            printf("conexión con el Manager cerrada\n\n");
            return 2;
        }


        // ************* RECIBO EL PUERTO DEL TRABAJADOR
        unsigned short puerto_trabaj;
        if((res=recv(s_manager, &puerto_trabaj, sizeof(unsigned short), MSG_WAITALL)) != sizeof(unsigned short)){
            if (res!=0) perror("[Maestro] -conectado con Manager- Error en recv al recibir el Puerto del Trabajador que el Manager me ha reservado");
            close(s_manager);
            printf("conexión con el Manager cerrada\n\n");
            return 2;
        }

        // ************* HASTA AQUI FUE LO QUE LE RECIBO DEL MANAGER
        // ************* (LA INFORMACION DE LOS TRABAJADORES)
        // ************************************************************************************************


    


        // ************************************************************************************************
        // ************* AHORA DEBO CONECTARME AL TRABAJADOR CON create_socket_cln_by_addr()
        // ************* CREO EL SOCKET CLIENTE QUE SE VA A CONECTAR AL TRABAJADOR
        // ************* y lo CONECTO
        // Consumimos todas las direcciones reservadas, pero solo conectamos
        // trabajadores para los que existe una primera tarea.
        if (tareas_left == 0) continue;
        int s_trabajador;
        if ((s_trabajador=create_socket_cln_by_addr(ip_trabaj, puerto_trabaj))<0) {
            // No consumo ninguna tarea: la recibirá el siguiente trabajador accesible.
            printf("[MAP] TRABAJADOR RESERVADO %d INACCESIBLE. DESCARTADO PARA ESTE TRABAJO.\n", i + 1);
            continue;
        }

        // El índice de tarea depende de los envíos, no del número de intentos.
        int tarea_actual = num_blocks - tareas_left;
        int local_block;
        input_file = (char *) task_input(files, tarea_actual, &local_block);
        printf("[MAP] TRABAJADOR RESERVADO %d CONECTADO. ASIGNO TAREA %d: FICHERO %s, BLOQUE %d.\n", i + 1, tarea_actual + 1, input_file, local_block);

        // ************* GUARDO EL SOCKET DEL TRABAJADOR EN EL ARRAY
        // Registro el socket solo si se envía correctamente la primera tarea.
        // ************************************************************************************************



        


        // ************************ REGISTRO Y ENVIO LA TAREA ASIGNADA
        tareas_asignadas[trabajadores_conectados] = tarea_actual;
        if (send_task(s_trabajador, program, input_file, output_dir, blocksize,
                      local_block, argc_program, argv) < 0) {
            // Una caída durante el envío también deja la tarea sin confirmar.
            tareas_pendientes[(inicio_pendientes + num_pendientes) % trabajadores_reservados] = tarea_actual;
            num_pendientes++;
            printf("[MAP] TRABAJADOR CAIDO DURANTE EL ENVIO. TAREA %d PENDIENTE EN FIFO.\n", tarea_actual + 1);
            close(s_trabajador);
        } else {
            sockets_trabajadores[trabajadores_conectados++] = s_trabajador;
        }
        // ******************************************************************************************

        // ************* UNA TAREA MENOS
        tareas_left--;
    }





    





    // ********************************************************************
    // ************* COMPRUEBO SI HAY TRABAJADORES PARA CONTINUAR EL TRABAJO
    // No llamo a mayor() ni a select() con una lista vacía de trabajadores.
    if (trabajadores_conectados == 0) {
        printf("[MAP] SIN TRABAJADORES DISPONIBLES. TERMINO CON CODIGO 3.\n");
        // El cierre permite al manager liberar toda la reserva del trabajo.
        close(s_manager);
        free_inputs(files, file_count);
        return 3;
    }
    // El reparto posterior utiliza únicamente los sockets realmente conectados.
    nworkers = trabajadores_conectados;
    printf("[MAP] REPARTO INICIAL COMPLETADO: %d TRABAJADORES CONECTADOS; %d TAREAS POR ASIGNAR.\n", nworkers, tareas_left);
    // ************* HASTA AQUI LA COMPROBACION DEL REPARTO INICIAL
    // ********************************************************************

    // *************************************************************************************
    // ***************** CONFIRMO TAREAS Y REASIGNO LAS PENDIENTES EN FIFO *******************
    // *************************************************************************************
    // Mantengo posiciones estables: un socket caído pasa a -1, sin mover sus tareas.
    int trabajadores_activos = trabajadores_conectados;
    int tareas_completadas = 0;
    int resultado = 0;
    while (tareas_completadas < num_blocks) {
        if (trabajadores_activos == 0) {
            printf("[MAP] SIN TRABAJADORES DISPONIBLES Y CON TRABAJO INCOMPLETO. TERMINO CON CODIGO 3.\n");
            resultado = 3;
            break;
        }

        // Reconstruyo los descriptores para excluir definitivamente los caídos.
        fd_set disponibles;
        FD_ZERO(&disponibles);
        int socket_mayor = -1;
        for (int j = 0; j < trabajadores_conectados; j++) {
            int socket = sockets_trabajadores[j];
            if (socket < 0) continue;
            FD_SET(socket, &disponibles);
            if (socket > socket_mayor) socket_mayor = socket;
        }
        int listos = select(socket_mayor + 1, &disponibles, NULL, NULL, NULL);
        if (listos < 0) {
            if (errno == EINTR) continue;
            perror("error en select esperando confirmaciones de tareas");
            resultado = 1;
            break;
        }

        for (int j = 0; j < trabajadores_conectados; j++) {
            int socket = sockets_trabajadores[j];
            if (socket < 0 || !FD_ISSET(socket, &disponibles)) continue;
            char respuesta;
            ssize_t recibidos = recv(socket, &respuesta, sizeof(respuesta), MSG_WAITALL);
            if (recibidos < 0 && errno == EINTR) continue;

            // ********************************************************************
            // ************* DETECTO UNA CAIDA Y GUARDO SU TAREA SIN CONFIRMAR
            if (recibidos <= 0) {
                if (tareas_asignadas[j] >= 0) {
                    int tarea = tareas_asignadas[j];
                    tareas_pendientes[(inicio_pendientes + num_pendientes) % trabajadores_reservados] = tarea;
                    num_pendientes++;
                    printf("[MAP] TRABAJADOR CAIDO (SOCKET %d). TAREA %d GUARDADA EN FIFO; PENDIENTES: %d.\n", socket, tarea + 1, num_pendientes);
                } else {
                    printf("[MAP] TRABAJADOR DISPONIBLE DESCONECTADO (SOCKET %d), SIN TAREA ASIGNADA.\n", socket);
                }
                close(socket);
                sockets_trabajadores[j] = -1;
                tareas_asignadas[j] = -1;
                trabajadores_activos--;
                continue;
            }
            // ************* HASTA AQUI LA DETECCION DE CAIDAS Y EL REGISTRO FIFO
            // ********************************************************************

            // Solo la confirmación K permite dar una tarea por completada.
            if (respuesta != 'K' || tareas_asignadas[j] < 0) {
                fprintf(stderr, "[MAP] RESPUESTA INESPERADA DEL TRABAJADOR (SOCKET %d).\n", socket);
                resultado = 1;
                break;
            }
            printf("[MAP] TAREA %d CONFIRMADA POR EL TRABAJADOR (SOCKET %d).\n", tareas_asignadas[j] + 1, socket);
            tareas_completadas++;
            tareas_asignadas[j] = -1;

            // ********************************************************************
            // ************* PRIORIZO LA TAREA PENDIENTE MAS ANTIGUA SOBRE LA ENTRADA
            int siguiente_tarea;
            if (num_pendientes > 0) {
                siguiente_tarea = tareas_pendientes[inicio_pendientes];
                inicio_pendientes = (inicio_pendientes + 1) % trabajadores_reservados;
                num_pendientes--;
                printf("[MAP] REASIGNO TAREA PENDIENTE %d EN FIFO AL SOCKET %d.\n", siguiente_tarea + 1, socket);
            } else if (tareas_left > 0) {
                siguiente_tarea = num_blocks - tareas_left;
                tareas_left--;
                printf("[MAP] ASIGNO NUEVA TAREA %d AL SOCKET %d.\n", siguiente_tarea + 1, socket);
            } else {
                // Lo mantengo conectado: podrá reutilizarse en el siguiente incremento.
                printf("[MAP] TRABAJADOR DISPONIBLE Y CONECTADO (SOCKET %d).\n", socket);
                continue;
            }

            int bloque;
            const char *fichero = task_input(files, siguiente_tarea, &bloque);
            tareas_asignadas[j] = siguiente_tarea;
            if (send_task(socket, program, fichero, output_dir, blocksize,
                          bloque, argc_program, argv) < 0) {
                // Si el envío falla, vuelvo a encolar la tarea y descarto el socket.
                tareas_pendientes[(inicio_pendientes + num_pendientes) % trabajadores_reservados] = siguiente_tarea;
                num_pendientes++;
                printf("[MAP] CAIDA DURANTE EL ENVIO. TAREA %d GUARDADA EN FIFO.\n", siguiente_tarea + 1);
                close(socket);
                sockets_trabajadores[j] = -1;
                tareas_asignadas[j] = -1;
                trabajadores_activos--;
            }
            // ************* HASTA AQUI LA SELECCION Y EL ENVIO DE LA SIGUIENTE TAREA
            // ********************************************************************
        }
        if (resultado != 0) break;
    }
    // ************* HASTA AQUI LA CONFIRMACION Y REASIGNACION DE TAREAS
    // ********************************************************************

    // Cierro los workers al terminar todo el trabajo, no cuando se agota la entrada.
    for (int j = 0; j < trabajadores_conectados; j++) {
        if (sockets_trabajadores[j] >= 0) close(sockets_trabajadores[j]);
    }
    close(s_manager);
    free_inputs(files, file_count);
    if (resultado == 0) printf("[MAP] TODAS LAS TAREAS COMPLETADAS Y CONFIRMADAS.\n");
    return resultado;
}
