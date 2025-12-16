#include "query_interpreter.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <utils/protocol.h>
#include <utils/clientUtils.h>
#include <utils/serverUtils.h>
#include <commons/string.h>
#include <sys/select.h>
#include <errno.h>


bool worker_activo;
int QUERY_ID_ACTUAL = 0;
volatile int desalojo_pendiente = 0;  // Flag para indicar que se recibió PREEMPT_QUERY
int pc_actual_global = 0;             // PC actual de la query en ejecución
//extern int QUERY_ID_ACTUAL;
//int global_query_id = 0;

typedef enum {
    IN_CREATE,
    IN_TRUNCATE,
    IN_WRITE,
    IN_READ,
    IN_TAG,
    IN_COMMIT,
    IN_FLUSH,
    IN_DELETE,
    IN_END,
    IN_INVALIDA
} t_instruccion_worker;

// Prototipos de funciones locales
void procesar_query(char* query_path, int pc, int conexion_master, int conexion_storage);
char* get_line(FILE* file, int line_number);
void execute_commit(char* file_name, char* tag, int conexion_storage);
void execute_flush(char* file_name, char* tag, int conexion_storage);
void execute_delete(char* file_name, char* tag, int conexion_storage);
void execute_end(int conexion_master);
void enviar_respuesta_desalojo(int conexion_master, int pc_actual, int conexion_storage);
int hay_mensaje_pendiente(int socket);

t_instruccion_worker parsear_instruccion(char* linea, char** arg1, char** arg2, char** arg3, char** arg4) {
    char* instruccion = strtok(linea, " ");
    if (strcmp(instruccion, "CREATE") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, "");
        return IN_CREATE;
    }
    if (strcmp(instruccion, "TRUNCATE") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, " ");
        *arg3 = strtok(NULL, "");
        return IN_TRUNCATE;
    }
    if (strcmp(instruccion, "WRITE") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, " ");
        *arg3 = strtok(NULL, " ");
        *arg4 = strtok(NULL, "");
        return IN_WRITE;
    }
    if (strcmp(instruccion, "READ") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, " ");
        *arg3 = strtok(NULL, " "); // Dirección Base (Nuevo)
        *arg4 = strtok(NULL, "");  // Tamaño (Nuevo)
        return IN_READ;
    }
    if (strcmp(instruccion, "TAG") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, " ");
        *arg3 = strtok(NULL, ":");
        *arg4 = strtok(NULL, "");
        return IN_TAG;
    }
    if (strcmp(instruccion, "COMMIT") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, "");
        return IN_COMMIT;
    }
    if (strcmp(instruccion, "FLUSH") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, "");
        return IN_FLUSH;
    }
    if (strcmp(instruccion, "DELETE") == 0) {
        *arg1 = strtok(NULL, ":");
        *arg2 = strtok(NULL, "");
        return IN_DELETE;
    }
    if (strcmp(instruccion, "END") == 0) {
        return IN_END;
    }

    return IN_INVALIDA;
}
// =================================================================================
// OPERACIONES QUE VAN DIRECTO A STORAGE (Metadata)
// =================================================================================

// 1. CREATE
// Enunciado: Crea el archivo. Storage espera: ID, File, Tag.
void execute_create(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando CREATE: %s:%s", file_name, tag);
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_CREATE;
    
    // ORDEN EXACTO DEL STORAGE:
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    // ESPERAR RESPUESTA (Bloqueante)
    int resultado;
    if (recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL) > 0) {
        log_info(logger, "Storage confirmó CREATE. Resultado: %d", resultado);
    }
}

// 2. TRUNCATE
// Enunciado: Modifica tamaño. Storage espera: ID, File, Tag, Size (uint32).
void execute_truncate(char* file_name, char* tag, int size, int conexion_storage) {
    log_info(logger, "Ejecutando TRUNCATE: %s:%s a %d", file_name, tag, size);
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_TRUNCATE;
    
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &size, sizeof(int)); 

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    int resultado;
    if (recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL) > 0) {
        log_info(logger, "Storage confirmó TRUNCATE. Resultado: %d", resultado);
    }
}

// 3. TAG (CRÍTICO)
// Enunciado: Renombra un Tag de UN archivo. Storage espera: ID, File, TagOrigen, TagDestino.
void execute_tag(char* file_origen, char* tag_origen, char* file_dest, char* tag_dest, int conexion_storage) {
    log_info(logger, "Ejecutando TAG: %s:%s -> %s:%s", file_origen, tag_origen, file_dest, tag_dest);
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_TAG;
    
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    
    // Enviamos file_origen porque la operación es sobre ESE archivo.
    // El enunciado implica que file_dest debe ser el mismo archivo (o se ignora el nombre).
    agregar_a_paquete(paquete, file_origen, strlen(file_origen) + 1);
    
    agregar_a_paquete(paquete, tag_origen, strlen(tag_origen) + 1);
    agregar_a_paquete(paquete, tag_dest, strlen(tag_dest) + 1);

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    int resultado;
    if (recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL) > 0) {
        log_info(logger, "Storage confirmó TAG. Resultado: %d", resultado);
    }
}

// 4. DELETE
// Enunciado: Elimina Tag. Requiere FLUSH implícito.
// Storage espera: ID, File, Tag.
void execute_delete(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando DELETE: %s:%s", file_name, tag);

    // 1. FLUSH IMPLÍCITO (Obligatorio por enunciado)
    char* path_completo = string_from_format("%s:%s", file_name, tag);
    memoria_hacer_flush(path_completo, conexion_storage);
    free(path_completo);
    
    // 2. Enviar DELETE a Storage
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_DELETE_TAG;
    
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    int resultado;
    if (recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL) > 0) {
        log_info(logger, "Storage confirmó DELETE. Resultado: %d", resultado);
    }
}

// 5. COMMIT
// Enunciado: Persistir cambios. Requiere FLUSH implícito.
// Storage espera: ID, File, Tag.
void execute_commit(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando COMMIT: %s:%s", file_name, tag);
    
    // 1. FLUSH IMPLÍCITO
    char* path_completo = string_from_format("%s:%s", file_name, tag);
    memoria_hacer_flush(path_completo, conexion_storage);
    free(path_completo);

    // 2. Enviar COMMIT a Storage
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_COMMIT_TAG;
    
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    int resultado;
    if (recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL) > 0) {
        log_info(logger, "Storage confirmó COMMIT. Resultado: %d", resultado);
    }
}

// =================================================================================
// OPERACIONES QUE VAN A MEMORIA (User Space)
// =================================================================================

// 6. WRITE
void execute_write(char* file_name, char* tag, int dir_base, char* content, int conexion_storage) {
    log_info(logger, "Ejecutando WRITE: %s:%s Dir: %d", file_name, tag, dir_base);
    
    char* path_completo = string_from_format("%s:%s", file_name, tag);
    int nro_pagina = dir_base / TAM_PAGINA; 
    int offset = dir_base % TAM_PAGINA;
    int len = strlen(content) + 1;

    escribir_en_memoria(path_completo, nro_pagina, offset, content, len, conexion_storage);
    
    free(path_completo);
}

// 7. READ
void execute_read(char* file_name, char* tag, int dir_base, int tamanio, int conexion_master, int conexion_storage) {
    log_info(logger, "Ejecutando READ: %s:%s Dir: %d Size: %d", file_name, tag, dir_base, tamanio);

    char* path_completo = string_from_format("%s:%s", file_name, tag);
    int nro_pagina = dir_base / TAM_PAGINA;
    int offset = dir_base % TAM_PAGINA;

    void* datos = leer_de_memoria(path_completo, nro_pagina, offset, tamanio, conexion_storage);

    if (datos) {
        // 1) Mandar "Archivo:Tag"
        char* archivo_tag = string_from_format("%s:%s", file_name, tag);

        // 2) Mandar contenido como string terminada en '\0' (para que QC pueda imprimirlo bien)
        char* contenido = malloc((size_t)tamanio + 1);
        memcpy(contenido, datos, (size_t)tamanio);
        contenido[tamanio] = '\0';

        // 3) Enviar al Master: [archivo_tag, contenido]
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = READ_RESULT;
        agregar_a_paquete(paquete, archivo_tag, strlen(archivo_tag) + 1);
        agregar_a_paquete(paquete, contenido, tamanio + 1);
        enviar_paquete(paquete, conexion_master);
        eliminar_paquete(paquete);

        log_info(logger, "READ enviado a Master (READ_RESULT).");

        free(archivo_tag);
        free(contenido);
        free(datos);
    } else {
        log_error(logger, "Fallo READ en memoria.");
    }

    free(path_completo);
}

// 8. FLUSH (Explícito)
void execute_flush(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando FLUSH: %s:%s", file_name, tag);
    char* path_completo = string_from_format("%s:%s", file_name, tag);
    
    // Llama a la lógica de barrido de páginas sucias
    memoria_hacer_flush(path_completo, conexion_storage);
    
    free(path_completo);
}

void execute_end(int conexion_master) {
    log_info(logger, "Ejecutando END: Informando a Master.");
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = QUERY_FINISHED; // (14 o 15 según tu enum)
    
    // No hace falta payload, solo el aviso
    enviar_paquete(paquete, conexion_master);
    eliminar_paquete(paquete);
    
    log_info(logger, "Fin de query enviado a Master.");
}

// Función para enviar respuesta de desalojo al Master
void enviar_respuesta_desalojo(int conexion_master, int pc_actual, int conexion_storage) {
    log_info(logger, "Enviando respuesta de desalojo al Master. PC actual: %d", pc_actual);
    
    // Hacer flush de memoria antes de devolver el control
    // (opcional, depende de la implementación - aquí hacemos flush global)
    // memoria_flush_todo(conexion_storage);
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = PREEMPT_RESPONSE;
    agregar_a_paquete(paquete, &pc_actual, sizeof(int));
    enviar_paquete(paquete, conexion_master);
    eliminar_paquete(paquete);
    
    log_info(logger, "Respuesta de desalojo enviada al Master.");
    
    // Resetear flag
    desalojo_pendiente = 0;
}

// Función auxiliar para verificar si hay un mensaje PREEMPT pendiente (non-blocking)
int hay_mensaje_pendiente(int socket) {
    fd_set read_fds;
    struct timeval timeout;
    
    FD_ZERO(&read_fds);
    FD_SET(socket, &read_fds);
    
    timeout.tv_sec = 0;
    timeout.tv_usec = 0;  // Non-blocking
    
    int resultado = select(socket + 1, &read_fds, NULL, NULL, &timeout);
    return (resultado > 0);
}

void activar_QI(int conexion_master, int conexion_storage) {
    worker_activo = true;
    while (worker_activo) {
        int cod_op = recibir_operacion(conexion_master);
        switch (cod_op) {

                case EXECUTE_QUERY: {
            int size;
            void* buffer = recibir_buffer(&size, conexion_master);
            
            int desplazamiento = 0;

            // 1. Leer el tamaño del string (path)
            int size_path;
            memcpy(&size_path, buffer + desplazamiento, sizeof(int));
            desplazamiento += sizeof(int);

            // 2. Leer el string (path)
            char* query_path = malloc(size_path);
            memcpy(query_path, buffer + desplazamiento, size_path);
            desplazamiento += size_path;

            // 3. Leer el tamaño del PC (El protocolo manda el tamaño del int también)
            int size_pc;
            memcpy(&size_pc, buffer + desplazamiento, sizeof(int));
            desplazamiento += sizeof(int);

            // 4. Leer el valor del PC
            int pc;
            memcpy(&pc, buffer + desplazamiento, sizeof(int));
            desplazamiento += sizeof(int);

            log_info(logger, "Recibida solicitud para ejecutar query: %s en PC: %d", query_path, pc);
            procesar_query(query_path, pc, conexion_master, conexion_storage);
            
            free(query_path); // Importante: liberar la copia que hicimos
            free(buffer);
            break;
        }
                case PREEMPT_QUERY: {
                    // El Master nos ordena detenernos - marcamos el flag
                    log_info(logger, "Recibido PREEMPT_QUERY del Master - marcando desalojo pendiente");
                    desalojo_pendiente = 1;
                    
                    // Consumir el buffer vacío si lo hay
                    int size_preempt;
                    recv(conexion_master, &size_preempt, sizeof(int), MSG_WAITALL);
                    if (size_preempt > 0) {
                        void* basura = malloc(size_preempt);
                        recv(conexion_master, basura, size_preempt, MSG_WAITALL);
                        free(basura);
                    }
                    break;
                }
                case -1:
                    log_error(logger, "Se desconecto el MASTER");
                    worker_activo = false;
                    break;
                default:
                    log_warning(logger, "Operacion desconocida de Master. Codigo: %d", cod_op);
                    break;
        }
    }
}
/*
void procesar_query(char* query_path, int pc, int conexion_master, int conexion_storage) {
    char full_path[256];
    snprintf(full_path, sizeof(full_path), "../query_control%s", query_path);

    FILE* query_file = fopen(full_path, "r");
    if (query_file == NULL) {
        log_error(logger, "No se pudo abrir el archivo de query: %s", full_path);
        return;
    }

    char* linea = get_line(query_file, pc);
    fclose(query_file);

    if (linea != NULL) {
        log_info(logger, "Ejecutando linea %d: %s", pc, linea);
        char* arg1, *arg2, *arg3, *arg4;
        char* linea_copy = strdup(linea); // Se necesita una copia porque strtok modifica el string
        t_instruccion_worker instruccion = parsear_instruccion(linea_copy, &arg1, &arg2, &arg3, &arg4);

        // Simular retardo
        usleep(retardo_memoria * 1000);

        switch (instruccion) {
            case IN_CREATE:
                execute_create(arg1, arg2, conexion_storage);
                break;
            case IN_TRUNCATE:
                execute_truncate(arg1, arg2, atoi(arg3), conexion_storage);
                break;
            case IN_WRITE:
                execute_write(arg1, arg2, atoi(arg3), arg4, conexion_storage);
                break;
            case IN_READ:
                execute_read(arg1, arg2, atoi(arg3), atoi(arg4), conexion_master, conexion_storage);
                break;
            case IN_TAG:
                execute_tag(arg1, arg2, arg3, arg4, conexion_storage);
                break;
            case IN_COMMIT:
                execute_commit(arg1, arg2, conexion_storage);
                break;
            case IN_FLUSH:
                execute_flush(arg1, arg2, conexion_storage);
                break;
            case IN_DELETE:
                execute_delete(arg1, arg2, conexion_storage);
                break;
            case IN_END:
                execute_end(conexion_master);
                free(linea_copy);
                free(linea);
                return;
            default:
                log_warning(logger, "Instruccion invalida en linea %d: %s", pc, linea);

                break;
        }
        free(linea_copy);
        free(linea);
        
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = QUERY_OK;
        enviar_paquete(paquete, conexion_master);
        eliminar_paquete(paquete);
        log_info(logger, "Notificacion de exito de instruccion enviada a Master.");

    } else {
        log_error(logger, "No se pudo leer la linea %d del archivo %s", pc, full_path);
    }
}
*/
void procesar_query(char* query_path, int pc, int conexion_master, int conexion_storage) {
    char full_path[512];

    if (query_path[0] == '/') {
        snprintf(full_path, sizeof(full_path), "../query_control%s", query_path);
    } else {
        snprintf(full_path, sizeof(full_path), "../query_control/%s", query_path);
    }

    FILE* query_file = fopen(full_path, "r");
    if (query_file == NULL) {
        log_error(logger, "No se pudo abrir el archivo de query: %s", full_path);
        return;
    }

    char* linea = get_line(query_file, pc);
    fclose(query_file);

    if (linea != NULL) {
        log_info(logger, "Ejecutando linea %d: %s", pc, linea);
        
        // --- FIX 1: Inicializar en NULL ---
        char *arg1 = NULL, *arg2 = NULL, *arg3 = NULL, *arg4 = NULL;
        
        char* linea_copy = strdup(linea); 
        t_instruccion_worker instruccion = parsear_instruccion(linea_copy, &arg1, &arg2, &arg3, &arg4);

        usleep(retardo_memoria * 1000);

        switch (instruccion) {
            case IN_CREATE:
                // Validamos args
                if(arg1 && arg2) execute_create(arg1, arg2, conexion_storage);
                else log_error(logger, "Error parseando CREATE");
                break;
                
            case IN_TRUNCATE:
                // --- FIX 2: Validar antes de atoi ---
                if (arg1 && arg2 && arg3) {
                    execute_truncate(arg1, arg2, atoi(arg3), conexion_storage);
                } else {
                    log_error(logger, "Error parseando TRUNCATE (args nulos)");
                }
                break;
                
            case IN_WRITE:
                if (arg1 && arg2 && arg3 && arg4) {
                    execute_write(arg1, arg2, atoi(arg3), arg4, conexion_storage);
                } else {
                     log_error(logger, "Error parseando WRITE");
                }
                break;
                
            case IN_READ:
                // FIX de parser READ pendiente, pero validamos igual
                if (arg1 && arg2 && arg3 && arg4) {
                    execute_read(arg1, arg2, atoi(arg3), atoi(arg4), conexion_master, conexion_storage);
                } else {
                    log_error(logger, "Error parseando READ");
                }
                break;
                
            case IN_TAG:
                 if (arg1 && arg2 && arg3 && arg4) execute_tag(arg1, arg2, arg3, arg4, conexion_storage);
                 else log_error(logger, "Error parseando TAG");
                break;
                
            case IN_COMMIT:
                execute_commit(arg1, arg2, conexion_storage);
                break;
                
            case IN_FLUSH:
                execute_flush(arg1, arg2, conexion_storage);
                break;
                
            case IN_DELETE:
                execute_delete(arg1, arg2, conexion_storage);
                break;
                
            case IN_END:
                execute_end(conexion_master);
                free(linea_copy);
                free(linea);
                return; // END no manda QUERY_OK genérico
                
            default:
                log_warning(logger, "Instruccion invalida en linea %d: %s", pc, linea);
                break;
        }
        
        free(linea_copy);
        free(linea);
        
        // Verificar si hay mensaje PREEMPT pendiente antes de responder
        if (hay_mensaje_pendiente(conexion_master)) {
            int cod_op = recibir_operacion(conexion_master);
            if (cod_op == PREEMPT_QUERY) {
                log_info(logger, "Desalojo recibido durante ejecución. PC actual: %d", pc);
                enviar_respuesta_desalojo(conexion_master, pc, conexion_storage);
                return;  // No enviar QUERY_OK, la query fue desalojada
            }
        }
        
        // Verificar el flag por si se seteo desde el hilo principal
        if (desalojo_pendiente) {
            log_info(logger, "Flag de desalojo detectado. PC actual: %d", pc);
            enviar_respuesta_desalojo(conexion_master, pc, conexion_storage);
            return;  // No enviar QUERY_OK
        }
        
        // Enviamos OK al master para que siga con la próxima
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = QUERY_OK;
        enviar_paquete(paquete, conexion_master);
        eliminar_paquete(paquete);
        log_info(logger, "Notificacion de exito de instruccion enviada a Master.");

    } else {
        log_error(logger, "No se pudo leer la linea %d del archivo %s", pc, full_path);
        execute_end(conexion_master);
    }
}
char* get_line(FILE* file, int line_number) {
    char* line = NULL;
    size_t len = 0;
    ssize_t read;
    int current_line = 0;

    while ((read = getline(&line, &len, file)) != -1) {
        current_line++;
        if (current_line == line_number) {
            if (line[read - 1] == '\n') {
                line[read - 1] = '\0';
            }
            return line;
        }
    }

    free(line);
    return NULL; 
}