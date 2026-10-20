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
    res = file_info(input_file, &is_reg_file, NULL, &is_readable, NULL, NULL, &input_file_size);
    if ((res == -1) || !is_reg_file  || !is_readable) {
        fprintf(stderr, "fichero de entrada inválido\n"); return 1;
    }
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


    // ************* OBTENGO EL TAMANO DEL FICHERO
    struct stat st;
    if (stat(input_file, &st) < 0) {
        perror("stat");
        return 1;
    }
    long long int total_size = st.st_size;

    // ************* CALCULO CUANTOS BLOQUES OCUPA EL FICHERO 
    // ************* REDONDEANDO HACIA ARRIBA (CALCULO CUANTAS TAREAS VOY A MANDAR)
    int num_blocks = (total_size + blocksize - 1) / blocksize;

    // ************* QUIERO SEPARAR DOS VARIABLES QUE INICIAN CON EL MISMO CONTENIDO
    // ************* PERO UNA NO SE VA A MODIFICAR (num_blocks), Y OTRA SI (tareas_left)
    int tareas_left = num_blocks;




    // *************************************************************************************
    // ****************************** BUCLE DE ENVIO DE TAREAS *****************************
    // *************************************************************************************
    for(int i=0; i<nworkers; i++){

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
        int s_trabajador;
        if ((s_trabajador=create_socket_cln_by_addr(ip_trabaj, puerto_trabaj))<0) return 1;

        // ************* GUARDO EL SOCKET DEL TRABAJADOR EN EL ARRAY
        sockets_trabajadores[i] = s_trabajador;
        // ************************************************************************************************



        


        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA ****************************
        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
        int len_program = strlen(program) + 1; // para incluir el \n
        len_program = htonl(len_program); // lo paso a formato red
        if (write(s_trabajador, &len_program, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el PROGRAMA"); close(s_trabajador); return 1;
        }
        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA
        // no se usa & porque ya es un puntero
        if (write(s_trabajador, program, strlen(program) + 1)<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el PROGRAMA"); close(s_trabajador); return 1;
        }
        // *****************************************************************************************



        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL FICHERO DE ENTRADA *************************
        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
        int len_input_file = strlen(input_file) + 1; // para incluir el \n
        len_input_file = htonl(len_input_file); // lo paso a formato red
        if (write(s_trabajador, &len_input_file, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el INPUT FILE"); close(s_trabajador); return 1;
        }
        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL INPUT FILE
        // no se usa & porque ya es un puntero
        if (write(s_trabajador, input_file, strlen(input_file) + 1)<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el INPUT FILE"); close(s_trabajador); return 1;
        }
        // *********************************************************************************************



        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL DIRECTORIO DE SALIDA *************************
        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
        int len_output_dir = strlen(output_dir) + 1; // para incluir el \n
        len_output_dir = htonl(len_output_dir); // lo paso a formato red
        if (write(s_trabajador, &len_output_dir, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el OUTPUT DIRECTORY"); close(s_trabajador); return 1;
        }
        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL OUTPUT DIRECTORY
        // no se usa & porque ya es un puntero
        if (write(s_trabajador, output_dir, strlen(output_dir) + 1)<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el OUTPUT DIRECTORY"); close(s_trabajador); return 1;
        }
        // *********************************************************************************************



        // ************************ ENVIO AL TRABAJADOR EL TAMANO DE BLOQUE ****************************
        blocksize = htonl(blocksize); // lo paso a formato red
        if (write(s_trabajador, &blocksize, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del TAMANO DE BLOQUE"); close(s_trabajador); return 1;
        }
        blocksize = ntohl(blocksize); // lo regreso al formato de mi maquina
        // *********************************************************************************************



        // ************************ ENVIO AL TRABAJADOR EL NUMERO DE BLOQUE ****************************
        int num_bloque = i;
        num_bloque = htonl(num_bloque); // lo paso a formato red
        if (write(s_trabajador, &num_bloque, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE BLOQUE"); close(s_trabajador); return 1;
        }
        // *********************************************************************************************



        // ************************ ENVIO AL TRABAJADOR EL NÚMERO DE ARGUMENTOS DE PROGRAM *************
        argc_program = htonl(argc_program); // lo paso a formato red
        if (write(s_trabajador, &argc_program, sizeof(int))<0) {
            perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE ARGUMENTOS"); close(s_trabajador); return 1;
        }
        argc_program = ntohl(argc_program); // lo regreso al formato de mi maquina
        // *********************************************************************************************



        // ************************ BUCLE DE ENVIO DE ARGUMENTOS ***************************************
        for(int i=0; i < argc_program; i++){
            // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO ********************
            // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
            int len_argumento = strlen(argv[8+i]) + 1; // para incluir el \n
            len_argumento = htonl(len_argumento); // lo paso a formato red
            if (write(s_trabajador, &len_argumento, sizeof(int))<0) {
                perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el ARGUMENTO"); close(s_trabajador); return 1;
            }
            // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO
            // no se usa & porque ya es un puntero
            if (write(s_trabajador, argv[8+i], strlen(argv[8+i]) + 1)<0) {
                perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el ARGUMENTO"); close(s_trabajador); return 1;
            }
            // *****************************************************************************************
        }
        // *********************************************************************************************

        
        // ************* UNA TAREA MENOS
        tareas_left--;
    }





    





    // ************* INICIALIZAR ELEMENTOS PARA SELECT(), LOS SETS DE DESCRIPTORES
    fd_set descript_sockets, copia_descript_sockets;
    int socket_mayor, num_descriptores;
    char resp_trabaj;

    // ************* INICIALIZO Y RELLENO EL SET DE DESCRIPTORES
    FD_ZERO(&descript_sockets);
    for(int i=0; i<nworkers; i++){
        FD_SET(sockets_trabajadores[i], &descript_sockets);
    }

    // ************* SACO CUAL ES EL DESCRIPTOR MAYOR
    socket_mayor = mayor(sockets_trabajadores, nworkers);

    // ************* BUCLE MIENTRAS QUEDEN TAREAS
    while(tareas_left > 0){
        copia_descript_sockets = descript_sockets; // select() modifica la variable: sacamos una copia
        num_descriptores = select(socket_mayor + 1, &copia_descript_sockets, NULL, NULL, NULL);
        if(num_descriptores < 0){
            perror("error en select");
            for(int i=0; i<nworkers; i++){
                close(sockets_trabajadores[i]);
            }
            return 1;
        }

        // ************* SELECT INDICA QUE HAY num_descriptores DESCRIPTORES ABIERTOS
        for(int i=0; num_descriptores!=0 && tareas_left > 0; i++){
            if(FD_ISSET(i, &copia_descript_sockets)){
                num_descriptores--;
                res = recv(i, &resp_trabaj, sizeof(char), MSG_WAITALL);
                if(res <= 0){ // se ha desconectado el Trabajador o se ha caido
                    close(i);
                    FD_CLR(i, &descript_sockets);
                    eliminarElemento(sockets_trabajadores, &nworkers, i); // con esta funcion ya quito el Trabajador y resto a nworkers 1
                }
                else{ // se ha recibido un mensaje del trabajador
                    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA ****************************
                    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
                    int len_program = strlen(program) + 1; // para incluir el \n
                    len_program = htonl(len_program); // lo paso a formato red
                    if (write(i, &len_program, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el PROGRAMA"); close(i); return 1;
                    }
                    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL PROGRAMA
                    // no se usa & porque ya es un puntero
                    if (write(i, program, strlen(program) + 1)<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el PROGRAMA"); close(i); return 1;
                    }
                    // *****************************************************************************************



                    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL INPUT FILE *************************
                    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
                    int len_input_file = strlen(input_file) + 1; // para incluir el \n
                    len_input_file = htonl(len_input_file); // lo paso a formato red
                    if (write(i, &len_input_file, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el INPUT FILE"); close(i); return 1;
                    }
                    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL INPUT FILE
                    // no se usa & porque ya es un puntero
                    if (write(i, input_file, strlen(input_file) + 1)<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el INPUT FILE"); close(i); return 1;
                    }
                    // *********************************************************************************************



                    // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL OUTPUT DIRECTORY *************************
                    // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
                    int len_output_dir = strlen(output_dir) + 1; // para incluir el \n
                    len_output_dir = htonl(len_output_dir); // lo paso a formato red
                    if (write(i, &len_output_dir, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el OUTPUT DIRECTORY"); close(i); return 1;
                    }
                    // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL OUTPUT DIRECTORY
                    // no se usa & porque ya es un puntero
                    if (write(i, output_dir, strlen(output_dir) + 1)<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el OUTPUT DIRECTORY"); close(i); return 1;
                    }
                    // *********************************************************************************************



                    // ************************ ENVIO AL TRABAJADOR EL TAMANO DE BLOQUE ****************************
                    blocksize = htonl(blocksize); // lo paso a formato red
                    if (write(i, &blocksize, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del TAMANO DE BLOQUE"); close(i); return 1;
                    }
                    blocksize = ntohl(blocksize); // lo regreso al formato de mi maquina
                    // *********************************************************************************************



                    // ************************ ENVIO AL TRABAJADOR EL NUMERO DE BLOQUE ****************************
                    int num_bloque = num_blocks - tareas_left;
                    num_bloque = htonl(num_bloque); // lo paso a formato red
                    if (write(i, &num_bloque, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE BLOQUE"); close(i); return 1;
                    }
                    // *********************************************************************************************



                    // ************************ ENVIO AL TRABAJADOR EL NÚMERO DE ARGUMENTOS DE PROGRAM *************
                    argc_program = htonl(argc_program); // lo paso a formato red
                    if (write(i, &argc_program, sizeof(int))<0) {
                        perror("[Maestro] -conectado con Trabajador- Error en write del NUMERO DE ARGUMENTOS"); close(i); return 1;
                    }
                    argc_program = ntohl(argc_program); // lo regreso al formato de mi maquina
                    // *********************************************************************************************



                    // ************************ BUCLE DE ENVIO DE ARGUMENTOS ***************************************
                    for(int k=0; k < argc_program; k++){
                        // ************************ ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO ********************
                        // ************* ENVIO AL TRABAJADOR LA LONGITUD DEL STRING QUE VA A RECIBIR
                        int len_argumento = strlen(argv[8+k]) + 1; // para incluir el \n
                        len_argumento = htonl(len_argumento); // lo paso a formato red
                        if (write(i, &len_argumento, sizeof(int))<0) {
                            perror("[Maestro] -conectado con Trabajador- Error en write de la LONGITUD del String que va a mandar. El String que contiene el ARGUMENTO"); close(i); return 1;
                        }
                        // ************* ENVIO AL TRABAJADOR EL NOMBRE DEL ARGUMENTO
                        // no se usa & porque ya es un puntero
                        if (write(i, argv[8+k], strlen(argv[8+k]) + 1)<0) {
                            perror("[Maestro] -conectado con Trabajador- Error en write del STRING que va a mandar. El String que contiene el ARGUMENTO"); close(i); return 1;
                        }
                        // *****************************************************************************************
                    }
                    // *********************************************************************************************


                    // ************* UNA TAREA MENOS
                    tareas_left--;
                }
            }
        }
    }
    // ************* SE HAN ENVIADO TODAS LAS TAREAS !!!!!!!


















// ************* SACO CUAL ES EL DESCRIPTOR MAYOR
    socket_mayor = mayor(sockets_trabajadores, nworkers);

// ************* AHORA TENGO QUE ESPERAR POR LA RESPUESTA DE LOS TRABAJADORES (Y CUANDO LA OBTENGA CERRAR SU SOCKET)
// ************* BUCLE MIENTRAS QUEDEN TRABAJADORES HACIENDO TAREAS
    while(nworkers > 0){
        copia_descript_sockets = descript_sockets; // select() modifica la variable: sacamos una copia
        num_descriptores = select(socket_mayor + 1, &copia_descript_sockets, NULL, NULL, NULL);
        if(num_descriptores < 0){
            perror("error en select 2");
            for(int i=0; i<nworkers; i++){
                close(sockets_trabajadores[i]);
            }
            return 1;
        }

        // ************* SELECT INDICA QUE HAY num_descriptores DESCRIPTORES ABIERTOS
        for(int i=0; num_descriptores!=0; i++){
            if(FD_ISSET(i, &copia_descript_sockets)){
                num_descriptores--;
                res = recv(i, &resp_trabaj, sizeof(char), MSG_WAITALL);
                if(res <= 0){ // se ha desconectado el Trabajador o se ha caido
                    close(i);
                    FD_CLR(i, &descript_sockets);
                    eliminarElemento(sockets_trabajadores, &nworkers, i); // con esta funcion ya quito el Trabajador y resto a nworkers 1
                }
                else{ // se ha recibido un mensaje del trabajador
                    // pero ya se acabaron las tareas (select() anterior)
                    // entonces lo que tengo que hacer es cerrar el socket, porque ese trabajador ya ha completado su tarea y no hay mas tareas
                    // Asi le indico que ya se ha terminado el trabajo completo y que espere por otro Maestro
                    close(i);
                    FD_CLR(i, &descript_sockets);

                    eliminarElemento(sockets_trabajadores, &nworkers, i); // con esta funcion ya quito el Trabajador y resto a nworkers 1
                    // ************* UN TRABAJADOR MENOS
                }
            }
        }
    }
    // ************* SE HAN RECIBIDO TODOS LOS MENSAJES DE 'OK'-TAREA COMPLETADA- DE LOS TRABAJADORES
    // ************* SE HAN COMPLETADO TODAS LAS TAREAS !!!!!!!




    // CIERRO LA CONEXION CON EL MANAGER
    close(s_manager);

    return 0;
}

