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



void imprimir(char **array_de_strings, int tamano_array){
    printf("[ ");
    for(int i=0; i < tamano_array-1; i++){
        printf("\"%s\", ", array_de_strings[i]);
    }
    printf("\"%s\" ]\n", array_de_strings[tamano_array-1]);
}



// solo recibe una petición por conexión
void connection_handler(int s){
    int res;
    // ************* WHILE DE RECIBO Y EJECUCION DE TAREAS
    while(1){
        printf("TAREA RECIBIDA!\n");
        // ********************************************************************
        // ************* AHORA LO QUE RECIBO DEL MAESTRO
        // ************* (LA INFORMACION DE LA TAREA A REALIZAR)

        // ************************ RECIBO DEL MAESTRO EL NOMBRE DEL PROGRAMA ***********************************
        // ************* RECIBO LA LONGITUD DEL STRING QUE VOY A RECIBIR
        int len_program;
        if ((res=recv(s, &len_program, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de la LONGITUD de un String. El String que contiene el PROGRAMA");
            return;
        }
        len_program = ntohl(len_program);
        // ************* RECIBO EL NOMBRE DEL PROGRAMA (el string)
        char *program= malloc(len_program);
        if ((res=recv(s, program, len_program, MSG_WAITALL))!=len_program) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv del STRING. El String que contiene el PROGRAMA");
            return;
        }
        printf("Recibido el Nombre del Programa:\t%s\n", program);
        // ******************************************************************************************************



        // ************************ RECIBO DEL MAESTRO EL NOMBRE DEL FICHERO DE ENTRADA *************************
        // ************* RECIBO LA LONGITUD DEL STRING QUE VOY A RECIBIR
        int len_input_file;
        if ((res=recv(s, &len_input_file, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de la LONGITUD de un String. El String que contiene el INPUT FILE");
            return;
        }
        len_input_file = ntohl(len_input_file);
        // ************* RECIBO EL NOMBRE DEL FICHERO DE ENTRADA (el string)
        char *input_file = malloc(len_input_file);
        if ((res=recv(s, input_file, len_input_file, MSG_WAITALL))!=len_input_file) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv del STRING. El String que contiene el INPUT FILE");
            return;
        }
        printf("Recibido el Fichero de Entrada:\t\t%s\n", input_file);
        // ******************************************************************************************************



        // ************************ RECIBO DEL MAESTRO EL NOMBRE DEL DIRECTORIO DE SALIDA ***********************
        // ************* RECIBO LA LONGITUD DEL STRING QUE VOY A RECIBIR
        int len_output_dir;
        if ((res=recv(s, &len_output_dir, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de la LONGITUD de un String. El String que contiene el OUTPUT DIRECTORY");
            return;
        }
        len_output_dir = ntohl(len_output_dir);
        // ************* RECIBO EL NOMBRE DEL DIRECTORIO DE SALIDA (el string)
        char *output_dir = malloc(len_output_dir);
        if ((res=recv(s, output_dir, len_output_dir, MSG_WAITALL))!=len_output_dir) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv del STRING. El String que contiene el OUTPUT DIRECTORY");
            return;
        }
        printf("Recibido el Directorio de Salida:\t%s\n", output_dir);
        // ******************************************************************************************************



        // ************* RECIBO EL TAMANO DE BLOQUE *************************************************************
        int blocksize;
        if ((res=recv(s, &blocksize, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de el TAMANO DE BLOQUE");
            return;
        }
        blocksize = ntohl(blocksize); // paso a formato de mi maquina
        printf("Recibido el Tamano de Bloque:\t\t%d\n", blocksize);
        // ******************************************************************************************************



        // ************* RECIBO EL NUMERO DE BLOQUE *************************************************************
        int num_bloque;
        if ((res=recv(s, &num_bloque, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de el NUMERO DE BLOQUE");
            return;
        }
        num_bloque = ntohl(num_bloque); // paso a formato de mi maquina  
        printf("Recibido el Numero de Bloque:\t\t%d\n", num_bloque);
        // ******************************************************************************************************



        // ************* RECIBO EL NUMERO DE ARGUMENTOS DE PROGRAM **********************************************
        int argc_program;
        if ((res=recv(s, &argc_program, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if(res == 0) printf("Cliente desconectado. Tareas finalizadas.\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
            perror("error en recv de el TAMANO DE BLOQUE");
            return;
        }
        argc_program = ntohl(argc_program); // paso a formato de mi maquina
        printf("Recibido el Numero de Argumentos:\t%d\n", argc_program);
        // ******************************************************************************************************



        // ************* CONSTRUYO EL ARRAY QUE PASARE A execvp()
        // ************* CON EL NOMBRE DEL PROGRAMA AL INICIO Y NULL AL FINAL
        char **argv_program = malloc((argc_program + 2) * sizeof(char *));
        argv_program[0] = program;
        argv_program[argc_program + 1] = NULL;



        // ************* BUCLE DE RECIBIR LOS ARGUMENTOS DE PROGRAM *********************************************
        for(int i=0; i < argc_program; i++){
            // ************* RECIBO LA LONGITUD DEL STRING QUE VOY A RECIBIR
            int len_argumento;
            if ((res=recv(s, &len_argumento, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
                if(res == 0) printf("Cliente desconectado. Tareas finalizadas. EN RECIBO DE LONGITUD DE ARGUMENTO\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
                perror("error en recv de la LONGITUD de un String. El String que contiene el ARGUMENTO");
                return;
            }
            len_argumento = ntohl(len_argumento); // paso a formato de mi maquina

            // ************* RECIBO EL NOMBRE DEL ARGUMENTO (el string)
            char *argumento= malloc(len_argumento);
            if ((res=recv(s, argumento, len_argumento, MSG_WAITALL))!=len_argumento) {
                if(res == 0) printf("Cliente desconectado. Tareas finalizadas. EN RECIBO DE STRING DE ARGUMENTO\n"); break; // el cliente se ha desconectado. Me salgo del bucle while de recibo y ejecucion de tareas, ya han finalizado.
                perror("error en recv del STRING. El String que contiene el ARGUMENTO");
                return;
            }
            printf("Recibido el Argumento %d:\t\t%s\n", i+1, argumento);

            // ************* METO EL ARGUMENTO EN EL ARRAY 
            argv_program[1 + i] = argumento;
            // ******************************************************************************************************
        }
        // ******************************************************************************************************


        // ************* IMPRIMO EL ARRAY QUE HE CONSTRUIDO
        printf("El array de argumentos es: \t\t");
        imprimir(argv_program, argc_program+2);

        // ************* HASTA AQUI FUE LO QUE LE RECIBO DEL MAESTRO
        // ************* (LA INFORMACION DE LA TAREA A REALIZAR)
        // ********************************************************************


        printf("procesando bloque %d\n", num_bloque);


        // ********************************************************************
        // ************* AQUI CONSTRUYO LA RUTA DEL FICHERO DE SALIDA QUE VOY A GENERAR
        // ************* CON SU NUMERO DE BLOQUE EN EL NOMBRE
        // Busco la última barra para separar el directorio del nombre del fichero.
        // Conservo input_file intacto: después lo usaré para abrir la entrada.
        const char *nombre_fich = strrchr(input_file, '/');
        // Sin barra, la ruta recibida ya es el nombre del fichero.
        nombre_fich = nombre_fich ? nombre_fich + 1 : input_file;
        int long_a_construir = strlen(output_dir) + strlen(nombre_fich) + 8; // sumo 8 para el /, el -, el 00000, y el \0 del final
        char ruta_nuevo_fich[long_a_construir];
        snprintf(ruta_nuevo_fich, long_a_construir, "%s/%s-%05d", output_dir, nombre_fich, num_bloque);
        printf("El nombre del fichero de salida a crear es: %s\n", ruta_nuevo_fich);

        // ************* HASTA AQUI FUE LA CONSTRUCCION DE LA RUTA DEL FICHERO DE SALIDA QUE VOY A GENERAR
        // ************* CON SU NUMERO DE BLOQUE EN EL NOMBRE
        // ********************************************************************




        // ************* CREO EL PIPE
        int pipefd[2];
        pipe(pipefd);




        // ********************************************************************
        // ************* AHORA CREO UN PROCESO HIJO QUE EJECUTA EL PROGRAMA RECIBIDO
        // ************* usando fork() + execlp()
        pid_t pid = fork();
        if (pid<0){
            perror("fork");
            close(s);
            return;
        }

        // ************* PROCESO HIJO
        if(pid == 0){ 
            close(pipefd[1]); // Cierro el Pipe de Escritura

            // ************* REDIRIJO LA ENTRADA ESTANDAR AL PIPE DE LECTURA
            dup2(pipefd[0], STDIN_FILENO);
            close(pipefd[0]);

            // ************* REDIRIJO LA SALIDA ESTANDAR A LA RUTA DEL FICHERO DE SALIDA QUE VOY A GENERAR (LA CONSTRUIDA ANTES)
            int fd_salida = open(ruta_nuevo_fich, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if(fd_salida < 0) perror("open ruta_nuevo_fich (fichero a crear en la salida)");
            dup2(fd_salida, STDOUT_FILENO);
            close(fd_salida);


            
            // ************* HAGO EXECVP() PARA EJECUTAR EL PROGRAMA QUE ME HAN DICHO CON SUS ARGUMENTOS
            execvp(argv_program[0], argv_program);

            // si execvp() falla
            perror("execvp");
            exit(1);
        }

        // ************* PROCESO PADRE
        close(pipefd[0]); // Cierro el Pipe de Lectura

        // ************* ABRO EL FICHERO DE ENTRADA
        int fd_fich_entrada = open(input_file, O_RDONLY);

        // ************* CREO EL OFFSET, QUE CONTIENE EL PUNTO DE COMIENZO DEL BLOQUE A TRATAR
        // ************* LO USARE PARA UBICARLO EN EL FICHERO Y MANDAR DESDE ESE PUNTO EL TAMANO DE BLOQUE (mandando asi el bloque pedido)
        off_t offset = (off_t) num_bloque * blocksize;
        printf("Creado el OFFSET = %ld\n\n", offset);

        // ************* BUCLE WHILE DE ENCARGARSE DE ENVIAR POR LA TUBERIA TODOS LOS BYTES DEL BLOQUE
        // ************* (si en el primer envio no se mandan todos, regresa reiteradamente hasta mandar todos, hasta que no queda ni uno)
        int bytes_left = blocksize;
        int bytes_sended;
        while(bytes_left > 0){
            // ************* MANDO DIRECTAMENTE AL PIPE EL BLOQUE DEL FICHERO DE ENTRADA
            bytes_sended = sendfile(pipefd[1], fd_fich_entrada, &offset, bytes_left);
            // en caso de volver al bucle, el offset se actuliza en tiempo real en cada llamada a sendfile()
            if (bytes_sended < 0) {
                perror("error en el sendfile() mandando el Bloque del Fichero por el Pipe");
                break;
            }
            if (bytes_sended == 0) {
                break; // Fin del fichero.
            }

            bytes_left = bytes_left - bytes_sended;
        }

        // ************* BLOQUE ENTERO DEL FICHERO DE ENTRADA MANDADO AL HIJO
        close(fd_fich_entrada); // Cierro el Fichero de Entrada
        close(pipefd[1]); // Cierro el Pipe de Escritura


        // ************* HAGO WAIT() PARA ESPERAR POR EL HIJO
        wait(NULL);

        // ************* YA HA TERMINADO EL HIJO
        // ************* ENVIO RESPUESTA AL MAESTRO - TAREA COMPLETADA CON EXITO
        char ok= 'K';
        if (write(s, &ok, sizeof(char))!=sizeof(char)) {
        perror("error en write de la respuesta de OK al Maestro (Tarea completada con exito)");
        }

        // ************* HASTA AQUI FUE LA EJECUCION DEL PROGRAMA MANDADO POR EL MAESTRO
        // ********************************************************************

        // ************* LIBERO MEMORIA
        free(program);
        free(input_file);
        free(output_dir);
    }

    // ************* CIERRO EL SOCKET CON EL MAESTRO
    close(s);
    printf("conexión del cliente cerrada\n\n");
    printf("************************************************************************\n\n");
}









int main(int argc, char *argv[]) {

    if (argc!=3) {
        fprintf(stderr, "Usage: %s manager_host manager_port\n", argv[0]);
        return 1;
    }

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
        // acepta la conexión
        if ((s_conec=accept(s, (struct sockaddr *)&clnt_addr, &addr_size))<0){
            perror("error en accept");
            close(s);
            return 1;
        }
        printf("conectado cliente con ip %s y puerto %u (formato red)\n",
                inet_ntoa(clnt_addr.sin_addr), clnt_addr.sin_port); // se escribe la ip en formato decimal y en formato de host, el puerto sí sigue en formato de red
	connection_handler(s_conec);
    }
    close(s); // cierra el socket general
    return 0;
}


