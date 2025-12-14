#include "crear_conexion.h"
#include <pthread.h>
//#include "protocol.h"
#include <utils/protocol.h>

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

static pthread_mutex_t mutex_workers = PTHREAD_MUTEX_INITIALIZER;
static int cantidad_workers = 0;

// Helper para deserializar string del buffer (formato: [int len][bytes])
static char* deserializar_string(void* buffer, int* offset) {
    int len = 0;
    memcpy(&len, buffer + *offset, sizeof(int));
    *offset += sizeof(int);

    char* str = malloc(len + 1);
    memcpy(str, buffer + *offset, len);
    str[len] = '\0';
    *offset += len;
    return str;
}

static int deserializar_int(void* buffer, int* offset) {
    int len = 0;
    memcpy(&len, buffer + *offset, sizeof(int));
    *offset += sizeof(int);

    int value = 0;
    if (len > 0) {
        int to_copy = len < (int)sizeof(int) ? len : (int)sizeof(int);
        memcpy(&value, buffer + *offset, to_copy);
    }
    *offset += len;
    return value;
}

static uint32_t deserializar_uint32(void* buffer, int* offset) {
    int len = 0;
    memcpy(&len, buffer + *offset, sizeof(int));
    *offset += sizeof(int);

    uint32_t value = 0;
    if (len > 0) {
        int to_copy = len < (int)sizeof(uint32_t) ? len : (int)sizeof(uint32_t);
        memcpy(&value, buffer + *offset, to_copy);
    }
    *offset += len;
    return value;
}

static void* deserializar_bytes_ref(void* buffer, int* offset, int* out_len) {
    int len = 0;
    memcpy(&len, buffer + *offset, sizeof(int));
    *offset += sizeof(int);

    void* ptr = buffer + *offset;
    *offset += len;

    if (out_len) *out_len = len;
    return ptr;
}

void crear_server_storage(void) {
    int server_fd = iniciar_servidor(puerto_escucha);
    if (server_fd == -1) {
        perror("No se pudo iniciar el servidor de Storage");
        exit(EXIT_FAILURE);
    }
    log_info(logger, "Storage listo para recibir Workers en puerto %s", puerto_escucha);

    while (1) {
        int cliente_fd = esperar_cliente(server_fd);
        if (cliente_fd == -1) {
            log_error(logger, "Error en aceptar cliente en Storage");
            continue;
        }

        // 1. Reservar memoria para pasar el socket de forma segura al hilo.
        int* arg_cliente_fd = malloc(sizeof(int));
        if (arg_cliente_fd == NULL) {
            log_error(logger, "malloc falló al reservar arg_cliente_fd");
            close(cliente_fd);
            continue;
        }
        *arg_cliente_fd = cliente_fd;

        // 2. Crear el hilo que ejecutará la función atender_worker.
        pthread_t hilo_worker;
        if (pthread_create(&hilo_worker, NULL, atender_worker, arg_cliente_fd) != 0) {
            log_error(logger, "Error al crear el hilo para el nuevo Worker");
            free(arg_cliente_fd); // Si falla, liberamos la memoria nosotros.
            close(cliente_fd);
            continue;
        }

        // 3. Detach: no vamos a hacer join, el hilo se limpia solo al terminar.
        pthread_detach(hilo_worker);
    }
}


void* atender_worker(void* arg) {
    int cliente_fd = *(int*)arg;
    free(arg);

    pthread_mutex_lock(&mutex_workers);
    cantidad_workers++;
    int worker_id = cantidad_workers;
    log_info(logger, "Se conecta un Worker (id interno %d). Cantidad de Workers conectados: %d",
             worker_id, cantidad_workers);
    pthread_mutex_unlock(&mutex_workers);

    bool seguir = true;

    while (seguir) {

        int cod_op = recibir_operacion(cliente_fd);
        if (cod_op == -1) {
            log_warning(logger, "[Worker %d] Cerró la conexión", worker_id);
            break;
        }

        switch (cod_op) {

        case MENSAJE:
        case OP_STORAGE_HANDSHAKE: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            free(buffer); // descartamos el mensaje del worker

            int tam_bloque_local = BLOCK_SIZE;
            enviar_mensajeInt(tam_bloque_local, cliente_fd);

            log_info(logger, "[Worker %d] Handshake atendido, se envió BLOCK_SIZE=%d",
                     worker_id, tam_bloque_local);
            break;
        }

        case OP_STORAGE_CREATE: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_CREATE", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            fs_result_t r = fs_crear_file_tag(file, tag, query_id);
            int resultado = (int)r;
            log_info(logger, "Resultado de la fucnion: %d", resultado);
            send(cliente_fd, &resultado, sizeof(int), 0);

            free(file);
            free(tag);
            free(buffer);
            break;
        }

        case OP_STORAGE_TRUNCATE: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_TRUNCATE", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            uint32_t nuevo_tamanio = deserializar_uint32(buffer, &offset);

            fs_result_t r = fs_truncar(file, tag, nuevo_tamanio, query_id);
            int resultado = (int)r;
            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);

            free(file);
            free(tag);
            free(buffer);
            break;
        }

        case OP_STORAGE_READ_BLOCK: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_READ_BLOCK", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            uint32_t nro_bloque_logico = deserializar_uint32(buffer, &offset);

            free(buffer);

            void* bloque = malloc(BLOCK_SIZE);

            fs_result_t r =
                fs_leer_bloque(file, tag, nro_bloque_logico, bloque, query_id);

            int resultado = (int)r;
            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);
            if (r == FS_OK) {
                send(cliente_fd, bloque, BLOCK_SIZE, 0);
            }

            free(bloque);
            free(file);
            free(tag);
            break;
        }

        case OP_STORAGE_WRITE_BLOCK: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_WRITE_BLOCK", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            uint32_t nro_bloque_logico = deserializar_uint32(buffer, &offset);

            int bytes_len = 0;
            void* bytes = deserializar_bytes_ref(buffer, &offset, &bytes_len);

            if (bytes_len != BLOCK_SIZE) {
                log_warning(logger, "[Worker %d] WRITE_BLOCK tamaño inesperado (%d, esperaba %d)",
                            worker_id, bytes_len, BLOCK_SIZE);
            }

            fs_result_t r = fs_escribir_bloque(file, tag, nro_bloque_logico, bytes, query_id);

            int resultado = (int)r;
            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);

            free(file);
            free(tag);
            free(buffer);
            break;
        } 
        
        case OP_STORAGE_TAG: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_TAG", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag_origen = deserializar_string(buffer, &offset);
            char* tag_destino = deserializar_string(buffer, &offset);

            fs_result_t r = fs_tag_file(file, tag_origen, tag_destino, query_id);
            int resultado = (int)r;

            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);

            free(file);
            free(tag_origen);
            free(tag_destino);
            free(buffer);

            break;
        }

        case OP_STORAGE_COMMIT_TAG: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_COMMIT_TAG", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            fs_result_t r = fs_commit_tag(file, tag, query_id);
            int resultado = (int)r;
            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);

            free(file);
            free(tag);
            free(buffer);
            break;
        }

        case OP_STORAGE_DELETE_TAG: {
            int size = 0;
            void* buffer = recibir_buffer(&size, cliente_fd);
            if (!buffer) {
                log_error(logger, "[Worker %d] Error recibiendo OP_STORAGE_DELETE_TAG", worker_id);
                break;
            }

            int offset = 0;
            int query_id = deserializar_int(buffer, &offset);

            char* file = deserializar_string(buffer, &offset);
            char* tag  = deserializar_string(buffer, &offset);

            fs_result_t r = fs_delete_tag(file, tag, query_id);
            int resultado = (int)r;

            // Enviar el código de resultado al Worker
            send(cliente_fd, &resultado, sizeof(int), 0);
            log_info(logger, "Resultado de la fucnion: %d", resultado);

            free(file);
            free(tag);
            free(buffer);

            break;
        }

        default:
            log_warning(logger, "[Worker %d] Operación desconocida recibida: %d",
                        worker_id, cod_op);
            seguir = false;
            break;
        }
    }

    // cierre correcto de hilo
    close(cliente_fd);

    pthread_mutex_lock(&mutex_workers);
    cantidad_workers--;
    pthread_mutex_unlock(&mutex_workers);

    return NULL;
}