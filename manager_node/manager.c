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







// ********************************************************************************************
// ************************************ FUNCION DEL THREAD ************************************
// ************************** SOLO RECIBE UNA PETICION POR CONEXION ***************************
// ********************************************************************************************
void *connection_handler(void *arg){
    char id;
    int res;
    thread_info *thinf = arg; // argumento recibido
    unsigned int ip_error = INADDR_NONE; // 


    // ************** PRIMERO RECIBO EL IDENTIFICADOR PARA SABER QUE CLIENTE ES (MAESTRO O TRABAJADOR) Y QUE HACER **************
    if ((res=recv(thinf->socket, &id, sizeof(char), MSG_WAITALL))!=sizeof(char)) {
        if (res!=0) perror("error en read del Identificador");
        close(thinf->socket);
        return NULL;
    }

    printf("Recibido: %c\n", id);
    



    // ***************** SI EL CLIENTE ES UN TRABAJADOR (W) *****************
    if(id == 'W'){ // el cliente que ha llegado es un Trabajador (W)


        // ************* Recivo el PUERTO DE CONEXION DEL TRABAJADOR (el que usa como SERVIDOR)
        unsigned short puerto;
        if ((res=recv(thinf->socket, &puerto, sizeof(unsigned short), MSG_WAITALL))!=sizeof(unsigned short)) {
            if (res!=0) perror("[Manager] -conectado con un Trabajador- Error en read del Puerto del Trabajador");
            close(thinf->socket);
            free(thinf);
            printf("conexión del cliente cerrada\n\n");
            return NULL;
        }


        // ************* DOY DE ALTA AL TRABAJADOR
        // ************* ANADIENDOLO A LA ESTRUCTURA srv_addr_arr * que almacena sus datos, workers_list
        unsigned int dir_ip = thinf->client_addr.sin_addr.s_addr;
        if((srv_addr_arr_add(workers_list, dir_ip, puerto))==-1){
            perror("[Manager] -conectado con un Trabajador- Error al Dar de Alta Trabajador (anadirlo en la estructura srv_addr_arr *)");
            close(thinf->socket);
            free(thinf);
            printf("conexión del cliente cerrada\n\n");
            return NULL;
        }


        // ************* ENVIO RESPUESTA OK al TRABAJADOR para que cierre su SOCKET CLIENTE
        char ok = 'K';
        if (write(thinf->socket, &ok, sizeof(char))!=sizeof(char)) {
            perror("[Manager] -conectado con un Trabajador- Error en write enviando la Respuesta de OK al trabajador");
            close(thinf->socket);
            free(thinf);
            printf("conexión del cliente cerrada\n\n");
            return NULL;
        }
        

        // ************* IMPRIMO el estado de la estructura, MOSTRANDO EL VALOR de sus entradas. Para depurar.
        srv_addr_arr_print("Estado actual de la lista de Trabajadores (despues de alta):", workers_list);


        // ************* CIERRO el SOCKET que tengo con el TRABAJADOR, ya he terminado
        close(thinf->socket);
        free(thinf);
        printf("conexión del cliente cerrada\n\n");
        return NULL;
    }






    // ***************** SI EL CLIENTE ES UN MAESTRO (M) *****************
    else if(id == 'M'){ // el cliente que ha llegado es un Maestro (M) que quiere Reservar Trabajadores
        

        // ************* IMPRIMO el estado de la estructura, MOSTRANDO EL VALOR ACTUAL de sus entradas. Para depurar.
        srv_addr_arr_print("Estado actual de la lista de Trabajadores (ANTES de hacer nada):", workers_list);


        // ************* Recibo el NUMERO DE TRABAJADORES que el Maestro SOLICITA RESERVAR
        int nworkers;
        if ((res=recv(thinf->socket, &nworkers, sizeof(int), MSG_WAITALL))!=sizeof(int)) {
            if (res!=0) perror("[Manager] -conectado con un Maestro- Error en read del Numero de Trabajadores que el Maestro solicita Reservar");
            close(thinf->socket);
            free(thinf);
            printf("conexión del cliente cerrada\n\n");
            return NULL;
        }
        
        
        // ************* IMPRIMO el numero de Trabajadores que el Maestro solicita reservar. Para depurar
        printf("Recibido Numero de Trabajadores a Reservar: %d\n", nworkers);

        
        // ************* RESERVO EL NUMERO DE TRABAJADORES QUE ME PIDE EL MAESTRO
        // ************* con la funcion srv_addr_arr_alloc(). CUIDADO si devuelve -1, no puede satisfacer la peticion y debo comunicarselo al Maestro
        int lista_trabaj_reserv_ids[nworkers];
        res = srv_addr_arr_alloc(workers_list, nworkers, lista_trabaj_reserv_ids);
        printf("El valor de la llamada a la funcion srv_addr_arr_alloc() es: %d\n", res);
        // Reserva el número de servidores indicado devolviendo sus ID en el parámetro
        // lista_trabaj_reserv_ids. Retorna 0 si OK y -1 si error.


        if(res==-1){// ****** ERROR AL RESERVAR TRABAJADORES
            perror("ERROR AL RESERVAR LOS TRABAJADORES con srv_addr_arr_alloc()");
            if (write(thinf->socket, &ip_error, sizeof(unsigned int))!=sizeof(unsigned int)) { // envio INADDR_NONE al Maestro, para que sepa que no se ha podido satisfacer la peticion
                perror("[Manager] -conectado con un Maestro- Error en write enviando la Respuesta negativa (INADDR_NONE) de reserva de Trabajadores al Maestro");
                close(thinf->socket);
                free(thinf);
                printf("conexión del cliente cerrada\n\n");
                return NULL;
            }
        }
        else{// ****** EXITO TRABAJADORES RESERVADOS, tengo en lista_trabaj_reserv_ids los IDs de los Trabajadores Reservados

            // ************* IMPRIMO el estado de la estructura, MOSTRANDO EL VALOR ACTUAL de sus entradas. Para depurar.
            srv_addr_arr_print("Estado actual de la lista de Trabajadores (despues de RESERVAR):", workers_list);

            for(int i=0; i < nworkers; i++){
                // ************* OBTENER LA IP Y EL PUERTO DEL TRABAJADOR RESERVADO con srv_addr_arr_get().
                unsigned int dir_ip_trabaj;
                unsigned short puerto_trabaj;
                if(srv_addr_arr_get(workers_list, lista_trabaj_reserv_ids[i], &dir_ip_trabaj, &puerto_trabaj)<0){ 
                    // ****** ERROR AL OBTENER LA IP Y PUERTO DEL TRABAJADOR
                    perror("ERROR AL OBTENER LA IP Y PUERTO DEL TRABAJADOR con srv_addr_arr_get()");
                    if (write(thinf->socket, &ip_error, sizeof(int))!=sizeof(int)) { // envio INADDR_NONE al Maestro, para que sepa que no se ha podido satisfacer la peticion (creo que con esto manejo correctamente el caso de error)
                        perror("[Manager] -conectado con un Maestro- Error al obtener la dir IP y el Puerto del Trabajador con srv_addr_arr_get()");
                        close(thinf->socket);
                        free(thinf);
                        printf("conexión del cliente cerrada\n\n");
                        return NULL;
                    }
                }
                else{ // ****** EXITO AL OBTENER LA IP Y PUERTO DEL TRABAJADOR RESERVADO, tengo la IP y el Puerto del Trabajador Reservado en dir_ip_trabaj y puerto_trabaj

                    // ************* ENVIO LA DIR IP DEL TRABAJADOR RESERVADO
                    if (write(thinf->socket, &dir_ip_trabaj, sizeof(unsigned int))!=sizeof(unsigned int)) { 
                        perror("[Manager] -conectado con un Maestro- Error en write enviando la dir IP del Trabajador Reservado al Maestro");
                        close(thinf->socket);
                        free(thinf);
                        printf("conexión del cliente cerrada\n\n");
                        return NULL;
                    }

                    // ************* ENVIO EL PUERTO DEL TRABAJADOR RESERVADO
                    if (write(thinf->socket, &puerto_trabaj, sizeof(unsigned short))!=sizeof(unsigned short)) {
                        perror("[Manager] -conectado con un Maestro- Error en write enviando el Puerto del Trabajador Reservado al Maestro");
                        close(thinf->socket);
                        free(thinf);
                        printf("conexión del cliente cerrada\n\n");
                        return NULL;
                    }
                }
            }

            // ************* NO CIERRO EL SOCKET CON EL MAESTRO, debo mantener una CONEXION PERSISTENTE
            // ************* para detectar su FINALIZACION voluntaria o involuntaria. Para ello hago una LECTURA del Socket (ignorando el valor obtenido)
            // ************* el socket se desbloqueara de la lectura cuando el cliente haya TERMINADO
            char fin[1];
            ssize_t aux=recv(thinf->socket, fin, sizeof(char), 0); // no necesito usar &fin porque fin es el nombre de un array, es decir es un puntero ya en si mismo al primer elemento del array (que es un char)


            // ************* DESBLOQUEO LOS TRABAJADORES que tenia RESERVADOS EL MAESTRO, 
            // ************* con la funcion srv_addr_arr_free()
            if((srv_addr_arr_free(workers_list, nworkers, lista_trabaj_reserv_ids))<0){
                perror("[Manager] -conectado con un Maestro- Error al liberar los Trabajadores que estaba usando el Maestro que ha terminado");
                close(thinf->socket);
                free(thinf);
                printf("conexión del cliente cerrada\n\n");
                return NULL;
            }


            // ************* IMPRIMO el estado de la estructura, MOSTRANDO EL VALOR ACUTAL de sus entradas. Para depurar.
            srv_addr_arr_print("Estado actual de la lista de Trabajadores (despues de LIBERAR):", workers_list);


            // ************* FINALMENTE CIERRO EL SOCKET/LA CONEXION CON EL MAESTRO
            close(thinf->socket);
            free(thinf);
            printf("conexión del cliente cerrada\n\n");
            return NULL;
        }
    }
    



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
        printf("Conectado cliente con ip %s y puerto %u (formato red)\n",
                inet_ntoa(clnt_addr.sin_addr), clnt_addr.sin_port); // se escribe la ip en formato decimal y en formato de host, el puerto sí sigue en formato de red
        // crea el thread de servicio
        thread_info *thinf = malloc(sizeof(thread_info)); // aquí, con este puntero a thread_info, se arregla el tema de que en la siguiente iteracion se sobreescriba, afectando así a todos los threads que lo tendrían comun y cambiado cada vez
        thinf->socket=s_conec;
        thinf->client_addr= clnt_addr;
        pthread_create(&thid, &atrib_th, connection_handler, thinf);
    }
    close(s); // cierra el socket general
    return 0;
}


