#include "query_interpreter.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <utils/protocol.h>
#include <utils/clientUtils.h>
#include <utils/serverUtils.h>

bool worker_activo;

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
        *arg2 = strtok(NULL, "");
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

void execute_create(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando CREATE: %s:%s", file_name, tag);
    t_paquete* paquete = crear_paquete();
    //paquete->codigo_operacion = CREATE_FILE;
    //todo REVISAR POR FAVOR!!!
    paquete->codigo_operacion = OP_STORAGE_CREATE;
    int size = 0;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &size, sizeof(int));
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion CREATE enviada a Storage.");
}

void execute_truncate(char* file_name, char* tag, int size, int conexion_storage) {
    log_info(logger, "Ejecutando TRUNCATE: %s:%s %d", file_name, tag, size);
    t_paquete* paquete = crear_paquete();
    //paquete->codigo_operacion = TRUNCATE_FILE;
    paquete->codigo_operacion = OP_STORAGE_TRUNCATE;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &size, sizeof(int));
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion TRUNCATE enviada a Storage.");
    //REVISAR si esto hay que sacarlo, es sincro con storage
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op > 0) {
        int temp_size;
        void* buffer = recibir_buffer(&temp_size, conexion_storage);
        free(buffer); // Solo nos importa que llegó el OK
        log_info(logger, "Storage confirmó TRUNCATE exitoso.");
    }
}
/*
void execute_write(char* file_name, char* tag, int base_address, char* content, int conexion_storage) {
    log_info(logger, "Ejecutando WRITE: %s:%s %d %s", file_name, tag, base_address, content);
    // TODO: Implementar la logica de WRITE. 
    // Por ahora, solo se envia la peticion a Storage.
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = WRITE_FILE;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &base_address, sizeof(int));
    agregar_a_paquete(paquete, content, strlen(content) + 1);
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion WRITE enviada a Storage.");
}*/
void execute_write(char* file_name, char* tag, int dir_base, char* contenido, int conexion_storage) {
    log_info(logger, "Ejecutando WRITE en %s:%s Dir: %d", file_name, tag, dir_base);

    // 1. Armar el ID completo "Archivo:Tag"
    char* path_completo = string_from_format("%s:%s", file_name, tag);

    // 2. Calcular Página y Offset (Usando la variable global TAM_PAGINA de memoria.h)
    int nro_pagina = dir_base / TAM_PAGINA;
    int offset = dir_base % TAM_PAGINA;
    int len = strlen(contenido) + 1; // +1 para el \0

    // 3. Llamar a TU función de memoria
    // Le pasamos conexion_storage por si hay Page Fault
    escribir_en_memoria(path_completo, nro_pagina, offset, contenido, len, conexion_storage);

    free(path_completo);
}
/*
void execute_read(char* file_name, char* tag, int conexion_master, int conexion_storage) {
    log_info(logger, "Ejecutando READ: %s:%s", file_name, tag);

    // La instrucción READ leerá de la Memoria Interna los bytes correspondientes a partir de la dirección base del File y Tag pasados por parámetro,
    // y deberá enviar dicha información al módulo Master.
    // En caso de que la Memoria Interna no cuente con todas las páginas necesarias para satisfacer la operación,
    // deberá solicitar el contenido faltante al módulo Storage.

    // TODO: Implementar la logica de busqueda en Memoria Interna.
    // Por ahora, se asume que no se encuentra en memoria y se solicita a Storage.

    log_info(logger, "Solicitando datos a Storage.");
    t_paquete* paquete_storage = crear_paquete();
    paquete_storage->codigo_operacion = READ_FILE;
    agregar_a_paquete(paquete_storage, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete_storage, tag, strlen(tag) + 1);
    enviar_paquete(paquete_storage, conexion_storage);
    eliminar_paquete(paquete_storage);
    log_info(logger, "Peticion READ enviada a Storage.");

    // Esperar respuesta de Storage
    op_code op = recibir_operacion(conexion_storage);
    if (op == FILE_CONTENT) {
        int size;
        void* buffer = recibir_buffer(&size, conexion_storage);
        log_info(logger, "Datos recibidos de Storage.");

        // TODO: Guardar datos en Memoria Interna.

        // Enviar datos a Master
        t_paquete* paquete_master = crear_paquete();
        paquete_master->codigo_operacion = READ_RESULT;
        agregar_a_paquete(paquete_master, buffer, size);
        enviar_paquete(paquete_master, conexion_master);
        eliminar_paquete(paquete_master);
        log_info(logger, "Datos de READ enviados a Master.");
        free(buffer);
    } else {
        log_error(logger, "Error al recibir datos de Storage para READ. Codigo de operacion: %d", op);
    }
}
*/

// TODO Arreglar la firma que se rompe todo mal
void execute_read(char* file_name, char* tag, int dir_base, int tamanio, int conexion_master, int conexion_storage) {
    log_info(logger, "Ejecutando READ en %s:%s Dir: %d Size: %d", file_name, tag, dir_base, tamanio);

    char* path_completo = string_from_format("%s:%s", file_name, tag);
    int nro_pagina = dir_base / TAM_PAGINA;
    int offset = dir_base % TAM_PAGINA;

    // 1. Leer de TU memoria
    void* datos_leidos = leer_de_memoria(path_completo, nro_pagina, offset, tamanio, conexion_storage);

    // 2. Mandar el resultado al Master (READ_RESULT)
    if (datos_leidos != NULL) {
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = READ_RESULT;
        agregar_a_paquete(paquete, datos_leidos, tamanio);
        enviar_paquete(paquete, conexion_master);
        eliminar_paquete(paquete);
        free(datos_leidos);
    } else {
        log_error(logger, "Fallo al leer de memoria (Page Fault no resuelto)");
    }
    
    free(path_completo);
}
void execute_tag(char* file_name_origen, char* tag_origen, char* file_name_destino, char* tag_destino, int conexion_storage) {
    log_info(logger, "Ejecutando TAG: %s:%s %s:%s", file_name_origen, tag_origen, file_name_destino, tag_destino);
    t_paquete* paquete = crear_paquete();
    //paquete->codigo_operacion = TAG_FILE;
    paquete->codigo_operacion = OP_STORAGE_TAG; 
    agregar_a_paquete(paquete, file_name_origen, strlen(file_name_origen) + 1);
    agregar_a_paquete(paquete, tag_origen, strlen(tag_origen) + 1);
    agregar_a_paquete(paquete, file_name_destino, strlen(file_name_destino) + 1);
    agregar_a_paquete(paquete, tag_destino, strlen(tag_destino) + 1);
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion TAG enviada a Storage.");
    //REVISAR, sincro con storage
    int size;
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op > 0) free(recibir_buffer(&size, conexion_storage));
}

void execute_commit(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando COMMIT: %s:%s", file_name, tag);
    execute_flush(file_name, tag, conexion_storage);
    t_paquete* paquete = crear_paquete();
    //paquete->codigo_operacion = COMMIT_FILE;
    paquete->codigo_operacion = OP_STORAGE_COMMIT_TAG;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion COMMIT enviada a Storage.");
    //REVISAR sincro storage
    int size;
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op > 0) free(recibir_buffer(&size, conexion_storage));
}

//Esta es la versión vieja
/*
void execute_flush(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando FLUSH: %s:%s", file_name, tag);
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = FLUSH_FILE;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion FLUSH enviada a Storage.");
}
*/
//Esta es la nueva versión 
void execute_flush(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando FLUSH: %s:%s", file_name, tag);
    
    // 1. Unificar nombre y tag
    char* path_completo = string_from_format("%s:%s", file_name, tag);
    
    // 2. Delegar el trabajo a la Memoria
    memoria_hacer_flush(path_completo, conexion_storage);
    
    free(path_completo);
    
    // Nota: FLUSH no necesita avisarle nada al Master, es una operación interna de mantenimiento.
}
void execute_delete(char* file_name, char* tag, int conexion_storage) {
    log_info(logger, "Ejecutando DELETE: %s:%s", file_name, tag);
    t_paquete* paquete = crear_paquete();
    //paquete->codigo_operacion = DELETE_FILE;
    paquete->codigo_operacion = OP_STORAGE_DELETE_TAG;
    agregar_a_paquete(paquete, file_name, strlen(file_name) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);
    log_info(logger, "Peticion DELETE enviada a Storage.");
    //REVISAR, sincro con storage
    int size;
    int cod_op = recibir_operacion(conexion_storage);
    if (cod_op > 0) free(recibir_buffer(&size, conexion_storage));
}


void execute_end(int conexion_master) {
    log_info(logger, "Ejecutando END: Informando a Master.");
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = QUERY_FINISHED;
    // No es necesario enviar payload, el codigo de operacion es suficiente.
    enviar_paquete(paquete, conexion_master);
    eliminar_paquete(paquete);
    log_info(logger, "Fin de query =)");
}

void activar_QI(int conexion_master, int conexion_storage) {
    worker_activo = true;
    while (worker_activo) {
        int cod_op = recibir_operacion(conexion_master);
        switch (cod_op) {
            /*
            case EXECUTE_QUERY: {
                int size;
                void* buffer = recibir_buffer(&size, conexion_master);
                
                char* query_path = (char*)buffer;
                int pc = *((int*)(buffer + strlen(query_path) + 1));

                log_info(logger, "Recibida solicitud para ejecutar query: %s en PC: %d", query_path, pc);
                procesar_query(query_path, pc, conexion_master, conexion_storage);
                
                free(buffer);
                break;
            }
            */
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