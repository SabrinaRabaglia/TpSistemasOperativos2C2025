#include "crear_conexion.h"

int conectar_a_storage(){ 
    int conexion_storage= crear_conexion(ip_storage, puerto_storage, "STORAGE");
        if (conexion_storage == -1) {
            log_error(logger, "No se pudo conectar a Storage en %s:%s", ip_storage, puerto_storage);
            config_destroy(config);
            log_destroy(logger);
            //return EXIT_FAILURE;
            abort();
        }
        log_info(logger, "Conectado a Storage en %s:%s", ip_storage, puerto_storage);
        return conexion_storage;
}

void crear_client_worker_storage(){
    int conexion_storage = conectar_a_storage();
    enviar_pedido_BLOCKSIZE_a_storage(conexion_storage);
    

    // Recibir respuesta
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op == MENSAJE) {
        int size = 0;
        int* respuesta = recibir_buffer(&size, conexion_storage);
        log_info(logger, "Respuesta del Storage: %d", *respuesta);
        free(respuesta);
    } else {
        log_error(logger, "Operación desconocida recibida en el handshake: %d, cierro el worker", cod_op);
        config_destroy(config);
        log_destroy(logger);
        //return EXIT_FAILURE;
        //abort(;);
        abort();
    }
     liberar_conexion(conexion_storage);
     log_info(logger, "Conexión con Storage cerrada");

}

void crear_client_worker_master(){
    char puerto_str[10];
    sprintf(puerto_str, "%d", puerto_master);
    int conexion_master = crear_conexion(ip_master, puerto_str, "WORKER");
        if (conexion_master == -1) {
            log_error(logger, "No se pudo conectar a Master en %s:%d", ip_master, puerto_master);
            config_destroy(config);
            log_destroy(logger);
            //return EXIT_FAILURE;
            abort();
        }
        log_info(logger, "Conectado a Master en %s:%d", ip_master, puerto_master);
    //char * mensaje_a_enviar = strcat("Hola Master mi id es: ", )
    enviar_mensaje("hola master, mi id es: *inserte id *", conexion_storage);

    // Recibir respuesta
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op == MENSAJE) {
        int size = 0;
        //char* respuesta = recibir_buffer(&size, conexion_storage);
        //log_info(logger, "Respuesta del Storage: %s", respuesta);
        int* respuesta = recibir_buffer(&size, conexion_storage);
        log_info(logger, "Respuesta del Storage: %d", *respuesta);
        free(respuesta);
    } else {
        log_error(logger, "Operación desconocida recibida: %d", cod_op);
    }
     liberar_conexion(conexion_storage);

    eliminar_paquete(paquete);
    log_info(logger,"Envie el id %d al master", id_worker);
}
