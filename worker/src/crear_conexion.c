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

void enviar_pedido_BLOCKSIZE_a_storage(int conexion_storage){
    log_info(logger, "Preguntando a Storage el tamaño de los bloques");
    enviar_mensaje("Hola storage, cual es el tamaño del bloque?", conexion_storage);
    log_info(logger, "Pregunta enviada a Storage");

}

// 1. LIMPIAMOS LA CONEXIÓN
int conectar_a_master(){ 
    int conexion_master = crear_conexion(ip_master, puerto_master, "MASTER");
    if (conexion_master == -1) {
        log_error(logger, "No se pudo conectar a Master en %s:%s", ip_master, puerto_master);
        config_destroy(config);
        log_destroy(logger);
        abort();
    }
    log_info(logger, "Conectado a Master en %s:%s", ip_master, puerto_master);

    // BORRADO: int tipo_cliente = 1; 
    // BORRADO: send(conexion_master, &tipo_cliente, sizeof(tipo_cliente), 0);
    // No mandamos nada todavía, dejamos que 'enviar_ID_WORKER_a_master' haga todo junto.

    return conexion_master;
}

// 2. CORREGIMOS EL ENVÍO DEL ID
void enviar_ID_WORKER_a_master(int conexion_master, int id_worker){ 
    log_info(logger,"Quiero mandarle al master el ID de este Worker: %d", id_worker);

    t_paquete* paquete = crear_paquete();

    // IMPORTANTE: Seteamos el OpCode que espera el Master en 'recibir_operacion'
    // Asumo que '1' es el código para Handshake o Worker, usá el enum correcto si tenés.
    paquete->codigo_operacion = 1; 

    // Agregamos el ID como payload
    agregar_a_paquete(paquete, &id_worker, sizeof(id_worker));

    // Esto envía: [COD_OP (1)] + [SIZE_PAYLOAD (4)] + [ID_WORKER]
    enviar_paquete(paquete, conexion_master);

    eliminar_paquete(paquete);
    log_info(logger,"Envie el id %d al master", id_worker);
}
