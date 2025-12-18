#include <utils/clientUtils.h>
#include <utils/serverUtils.h>
#include <worker.h>
#include <commons/log.h>
#include <commons/config.h>
#include <utils/protocol.h>  
#include <stdlib.h>
#include "storage_client.h"
#include <string.h>

// Provisorio hasta usar el enum oficial de utils
#define MENSAJE 1

//worker.c
int main(int argc, char* argv[]) {
    int tam_bloque = 0;

    if (argc != 3) {
        perror("Error: Se esperan exactamente dos parámetros.\n");
        printf("Uso: %s <config> <id worker>\n", argv[0]);
        exit(EXIT_FAILURE);
    }
    char* path_config = argv[1];
    int id_actual = atoi(argv[2]);
    inicializar_worker(path_config); 


    int conexion_storage = conectar_a_storage();
    enviar_pedido_BLOCKSIZE_a_storage(conexion_storage);
    
    // Recibir respuesta - tamaño del bloque
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op == MENSAJE) {
        int size = 0;
        void* buf = recibir_buffer(&size, conexion_storage);

        if (buf == NULL || size != (int)sizeof(int)) {
            log_error(logger, "Handshake Storage inválido: size=%d", size);
            free(buf);
            return EXIT_FAILURE;
        }

        memcpy(&tam_bloque, buf, sizeof(int));
        log_info(logger, "Respuesta del Storage (BLOCK_SIZE): %d", tam_bloque);

        free(buf);
    } else {
        log_debug(logger, "si entra aca es pq de storage recibe algo que no es MENSAJE la puta que lo pariooooooo ");
        log_error(logger, "Operación desconocida recibida: %d", cod_op);
        //como hay un error en el handshake, termino el programa.
        config_destroy(config);
        log_destroy(logger);
        return EXIT_FAILURE;
    }

//test ¿ 
//tam_bloque = 128; 
//int conexion_storage = 0;

//hasta aca 

    int tam_memoria = config_get_int_value(config, "TAM_MEMORIA");


    inicializar_memoria_worker(tam_memoria, tam_bloque);

    //test
    //test_escritura_memoria();
    //test_lectura_memoria();
    //test_reemplazo_clock();
    //test_reemplazo_lru();

    int conexion_master = conectar_a_master();
    enviar_ID_WORKER_a_master (conexion_master, id_actual);
    log_info(logger, "Worker (ID: %d) listo y esperando querys...", id_actual);

    log_info(logger, "-------------------------------");
    log_info(logger, "DEBUG PROTOCOLO: EXECUTE_QUERY vale: %d", EXECUTE_QUERY);
    

    //logica del modulo
    
    activar_QI(conexion_master, conexion_storage); 

    //Cerrar programa
    liberar_conexion(conexion_storage);
    config_destroy(config);
    log_destroy(logger);

    return 0;

}

/* PARA PROBAR, reemplazar arriba
int cod_op = recibir_operacion(conexion_storage);
    if (cod_op == MENSAJE) {
        int size = 0;
        int* respuesta = recibir_buffer(&size, conexion_storage);
        log_info(logger, "Respuesta del Storage (BLOCK_SIZE): %d", *respuesta);
        tam_bloque = *respuesta;
        free(respuesta);

        int query_id = 1;   // por ahora fijo; después va a venir del Master/QI
        int rc;

        // 1) CREATE MATERIAS:BASE
        rc = storage_create(conexion_storage, "MATERIAS:BASE");
        log_info(logger, "[TEST] CREATE MATERIAS:BASE -> rc=%d", rc);

        // 2) TRUNCATE MATERIAS:BASE a 2 bloques
        uint32_t nuevo_tam = tam_bloque * 2;   // 2 bloques lógicos
        rc = storage_truncate(conexion_storage, query_id,
                              "MATERIAS", "BASE", nuevo_tam);
        log_info(logger, "[TEST] TRUNCATE MATERIAS:BASE a %u bytes -> rc=%d",
                 nuevo_tam, rc);

        // 3) WRITE_BLOCK nro_bloque_logico = 0
        void* buffer_write = malloc(tam_bloque);
        if (!buffer_write) {
            log_error(logger, "No se pudo alocar buffer_write");
            liberar_conexion(conexion_storage);
            config_destroy(config);
            log_destroy(logger);
            return EXIT_FAILURE;
        }

        // Llenamos el bloque con algo reconocible
        memset(buffer_write, 'A', tam_bloque);
        // Para hacerlo más visible, podés meter un string al principio:
        const char* msg = "HOLA_DESDE_WORKER";
        memcpy(buffer_write, msg, strlen(msg));

        rc = storage_write_block(conexion_storage, query_id,
                                 "MATERIAS", "BASE", 0,
                                 buffer_write, (uint32_t)tam_bloque);
        log_info(logger, "[TEST] WRITE_BLOCK MATERIAS:BASE bloque_logico=0 -> rc=%d", rc);

        // 4) READ_BLOCK nro_bloque_logico = 0
        void* buffer_read = malloc(tam_bloque);
        if (!buffer_read) {
            log_error(logger, "No se pudo alocar buffer_read");
            free(buffer_write);
            liberar_conexion(conexion_storage);
            config_destroy(config);
            log_destroy(logger);
            return EXIT_FAILURE;
        }

        rc = storage_read_block(conexion_storage, query_id,
                                "MATERIAS", "BASE", 0,
                                buffer_read, (uint32_t)tam_bloque);
        log_info(logger, "[TEST] READ_BLOCK MATERIAS:BASE bloque_logico=0 -> rc=%d", rc);

        if (rc == 0) {
            // Mostramos los primeros bytes como string (con cuidado)
            char muestra[33];
            int copiar = (tam_bloque > 32) ? 32 : tam_bloque;
            memcpy(muestra, buffer_read, copiar);
            muestra[copiar] = '\0';
            log_info(logger, "[TEST] Contenido leido (primeros %d bytes): \"%s\"",
                     copiar, muestra);
        }

        // 5) TAG: MATERIAS:BASE -> MATERIAS:PRUEBA
        rc = storage_tag(conexion_storage, query_id,
                         "MATERIAS", "BASE", "PRUEBA");
        log_info(logger, "[TEST] TAG MATERIAS:BASE -> MATERIAS:PRUEBA -> rc=%d", rc);

        // 6) COMMIT_TAG: MATERIAS:PRUEBA
        rc = storage_commit_tag(conexion_storage, query_id,
                                "MATERIAS", "PRUEBA");
        log_info(logger, "[TEST] COMMIT_TAG MATERIAS:PRUEBA -> rc=%d", rc);

        // 7) DELETE_TAG: MATERIAS:PRUEBA
        rc = storage_delete_tag(conexion_storage, query_id,
                                "MATERIAS", "PRUEBA");
        log_info(logger, "[TEST] DELETE_TAG MATERIAS:PRUEBA -> rc=%d", rc);

        // Limpieza
        free(buffer_write);
        free(buffer_read);

        // Por ahora terminamos acá para probar solo Storage
        liberar_conexion(conexion_storage);
        config_destroy(config);
        log_destroy(logger);
        return 0;

    } else {
        log_error(logger, "Operación desconocida recibida: %d", cod_op);
    }
*/