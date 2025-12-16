#include "filesystem.h"
#include "inicializar_estructuras.h"

#include <commons/string.h>
#include <commons/bitarray.h>
#include <commons/config.h>
#include <commons/log.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <commons/crypto.h>
#include <commons/collections/dictionary.h>
#include <commons/collections/list.h>

#include <dirent.h>
#include <stdint.h>

// Algunas versiones de commons no traen estos helpers, los definimos nosotros
#ifndef int_to_ptr
#define int_to_ptr(value) ((void*)(intptr_t)(value))
#endif

#ifndef ptr_to_int
#define ptr_to_int(ptr) ((int)(intptr_t)(ptr))
#endif


// --------- Variables internas ---------

t_bitarray* bitmap = NULL;
int cant_bloques = 0;
fs_hash_index_t* hash_index = NULL;

static char* path_bitmap = NULL;
static char* path_blocks_dir = NULL;
static char* path_files_dir = NULL;
static char* path_hash_index = NULL;

// Forward declarations (para usar desde bitmap/liberación)
static void fs_hash_index_remove_block(int block_num);
void fs_hash_index_save(void);


// --------- Helpers de paths ---------

static char* fs_path_join(const char* a, const char* b) {
    char* path = string_from_format("%s/%s", a, b);
    return path;
}

static void crear_directorio_si_no_existe(const char* path) {
    struct stat st;
    if (stat(path, &st) == -1) {
        if (mkdir(path, 0777) == -1 && errno != EEXIST) {
            log_error(logger, "Error creando directorio %s: %s", path, strerror(errno));
            perror("mkdir");
        }
    }
}

// --------- Helpers bitmap ---------

static void bitmap_persistir() {
    if (!bitmap || !path_bitmap) return;

    FILE* f = fopen(path_bitmap, "rb+");
    if (!f) {
        f = fopen(path_bitmap, "wb+");
        if (!f) {
            log_error(logger, "No pude abrir bitmap.bin para persistir");
            return;
        }
    }

    fwrite(bitmap->bitarray, bitmap->size, 1, f);
    fflush(f);
    fclose(f);
}

static void bitmap_inicializar_fresh_start() {
    int bytes_bitmap = (cant_bloques + 7) / 8;
    void* data = calloc(bytes_bitmap, 1);
    bitmap = bitarray_create_with_mode(data, bytes_bitmap, LSB_FIRST);

    // Bloque 0 reservado para el primer file
    bitarray_set_bit(bitmap, 0);

    bitmap_persistir();
}

static void bitmap_cargar_existente() {
    FILE* f = fopen(path_bitmap, "rb");
    if (!f) {
        log_error(logger, "No se encontró bitmap.bin en %s", path_bitmap);
        return;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    void* data = malloc(size);
    fread(data, size, 1, f);
    fclose(f);

    bitmap = bitarray_create_with_mode(data, size, LSB_FIRST);
}

static int reservar_bloque_fisico(int query_id) {
    for (int i = 0; i < cant_bloques; i++) {
        if (!bitarray_test_bit(bitmap, i)) {
            bitarray_set_bit(bitmap, i);
            bitmap_persistir();
            log_info(logger, "##%d - Bloque Físico Reservado - Número de Bloque: %d", query_id, i);
            return i;
        }
    }
    return -1;
}

static void liberar_bloque_fisico(int nro_bloque, int query_id) {
    if (nro_bloque <= 0 || nro_bloque >= cant_bloques) return; // bloque 0 reservado

    if (bitarray_test_bit(bitmap, nro_bloque)) {
        bitarray_clean_bit(bitmap, nro_bloque);
        bitmap_persistir();

        // IMPORTANTÍSIMO: si liberamos el bloque, no puede quedar indexado por hash
        // (evita que COMMIT deduzca contra un bloque "libre" por una entrada vieja)
        fs_hash_index_remove_block(nro_bloque);

        log_info(logger, "##%d - Bloque Físico Liberado - Número de Bloque: %d", query_id, nro_bloque);
    }
}

// --------- Paths de bloques y metadata ---------

static char* path_physical_block(int nro_bloque) {
    char* filename = string_from_format("block%04d.dat", nro_bloque);
    char* path = fs_path_join(path_blocks_dir, filename);
    free(filename);
    return path;
}

static char* path_file_dir(const char* file) {
    return fs_path_join(path_files_dir, file);
}

static char* path_tag_dir(const char* file, const char* tag) {
    char* file_dir = path_file_dir(file);
    char* tag_dir = fs_path_join(file_dir, tag);
    free(file_dir);
    return tag_dir;
}

static char* path_metadata(const char* file, const char* tag) {
    char* tag_dir = path_tag_dir(file, tag);
    char* meta = fs_path_join(tag_dir, "metadata.config");
    free(tag_dir);
    return meta;
}

static char* path_logical_blocks_dir(const char* file, const char* tag) {
    char* tag_dir = path_tag_dir(file, tag);
    char* logical = fs_path_join(tag_dir, "logical_blocks");
    free(tag_dir);
    return logical;
}

static char* path_logical_block(const char* file, const char* tag, uint32_t nro_logico) {
    char* logical_dir = path_logical_blocks_dir(file, tag);
    char* filename = string_from_format("%06u.dat", nro_logico);
    char* path = fs_path_join(logical_dir, filename);
    free(logical_dir);
    free(filename);
    return path;
}

// --------- Helpers de metadata ---------

static bool file_tag_existe(const char* file, const char* tag) {
    char* meta = path_metadata(file, tag);
    bool existe = (access(meta, F_OK) == 0);
    free(meta);
    return existe;
}

static t_config* metadata_abrir(const char* file, const char* tag) {
    char* meta = path_metadata(file, tag);
    if (access(meta, F_OK) != 0) {
        free(meta);
        return NULL;
    }
    t_config* cfg = config_create(meta);
    free(meta);
    return cfg;
}

static void metadata_guardar_y_cerrar(t_config* metadata) {
    if (metadata == NULL) return;
    config_save(metadata);
    config_destroy(metadata);
}

static int* leer_lista_bloques(t_config* metadata, int* cantidad_out) {
    *cantidad_out = 0;
    if (!metadata) return NULL;

    char** array = config_get_array_value(metadata, "BLOCKS");
    if (array == NULL || array[0] == NULL) {
        if (array != NULL) {
            free(array);
        }
        return NULL;
    }

    int count = 0;
    while (array[count] != NULL) {
        count++;
    }

    int* bloques = malloc(sizeof(int) * count);
    for (int i = 0; i < count; i++) {
        bloques[i] = atoi(array[i]);
        free(array[i]);
    }
    free(array);

    *cantidad_out = count;
    return bloques;
}

static void escribir_lista_bloques(t_config* metadata, int* bloques, int cantidad) {
    char* lista = string_new();
    string_append(&lista, "[");

    for (int i = 0; i < cantidad; i++) {
        char* num = string_from_format("%d", bloques[i]);
        string_append(&lista, num);
        free(num);
        if (i < cantidad - 1) {
            string_append(&lista, ",");
        }
    }

    string_append(&lista, "]");
    config_set_value(metadata, "BLOCKS", lista);
    free(lista);
}

// --------- Inicialización del FS ---------

static void crear_blocks_y_files_dirs() {
    crear_directorio_si_no_existe(punto_montaje);
    crear_directorio_si_no_existe(path_blocks_dir);
    crear_directorio_si_no_existe(path_files_dir);
}

static void limpiar_fs_previo() {

    char* cmd = string_from_format("rm -rf '%s/bitmap.bin' '%s/blocks_hash_index.config' '%s/physical_blocks' '%s/files'",
                                  punto_montaje, punto_montaje, punto_montaje, punto_montaje);
    int res = system(cmd);
    if (res == -1) {
        log_error(logger, "Error ejecutando limpieza de FS previa con rm -rf");
    }
    free(cmd);
}

static void crear_archivo_blocks_hash_index() {
    FILE* f = fopen(path_hash_index, "w");
    if (f == NULL) {
        log_error(logger, "No se pudo crear blocks_hash_index.config");
        return;
    }
    fclose(f);
}

static void crear_archivos_blocks() {

    void* buffer_cero = calloc(BLOCK_SIZE, 1);

    for (int i = 0; i < cant_bloques; i++) {
        char* path_block = path_physical_block(i);
        FILE* f = fopen(path_block, "wb+");
        if (!f) {
            log_error(logger, "No se pudo crear bloque físico %s", path_block);
            free(path_block);
            continue;
        }

        fwrite(buffer_cero, BLOCK_SIZE, 1, f);

        fclose(f);
        free(path_block);
    }

    free(buffer_cero);
}
/*
static void crear_archivos_blocks() {

    void* buffer_cero = calloc(BLOCK_SIZE, 1);
    void* buffer_cero_char = malloc(BLOCK_SIZE);
    memset(buffer_cero_char, '0', BLOCK_SIZE);

    for (int i = 0; i < cant_bloques; i++) {
        char* path_block = path_physical_block(i);
        FILE* f = fopen(path_block, "wb+");
        if (!f) {
            log_error(logger, "No se pudo crear bloque físico %s", path_block);
            free(path_block);
            continue;
        }

        if (i == 0) {
            fwrite(buffer_cero_char, BLOCK_SIZE, 1, f);
        } else {
            fwrite(buffer_cero, BLOCK_SIZE, 1, f);
        }
        fclose(f);
        free(path_block);
    }

    free(buffer_cero);
    free(buffer_cero_char);
}
*/
static void crear_initial_file() {
    char* file_dir = fs_path_join(path_files_dir, "initial_file");
    char* tag_dir = fs_path_join(file_dir, "BASE");
    char* logical_dir = fs_path_join(tag_dir, "logical_blocks");

    crear_directorio_si_no_existe(file_dir);
    crear_directorio_si_no_existe(tag_dir);
    crear_directorio_si_no_existe(logical_dir);

    char* meta_path = fs_path_join(tag_dir, "metadata.config");
    FILE* meta = fopen(meta_path, "w");
    if (!meta) {
        log_error(logger, "No se pudo crear metadata de initial_file");
    } else {
        fprintf(meta, "TAMAÑO=%d\n", BLOCK_SIZE);
        fprintf(meta, "BLOCKS=[0]\n");
        fprintf(meta, "ESTADO=WORK_IN_PROGRESS\n");
        fclose(meta);
    }

    // logical_blocks/000000.dat -> hard link a block0000.dat
    char* logical_block0 = fs_path_join(logical_dir, "000000.dat");
    char* physical_block0 = path_physical_block(0);

    if (link(physical_block0, logical_block0) == -1) {
        log_error(logger, "Error creando hard link inicial_file BASE: %s", strerror(errno));
    } else {
        log_info(logger, "Hard link inicial initial_file:BASE -> bloque físico 0 creado");
    }

    free(file_dir);
    free(tag_dir);
    free(logical_dir);
    free(meta_path);
    free(logical_block0);
    free(physical_block0);
}

void fs_inicializar(void) {
    cant_bloques = FS_SIZE / BLOCK_SIZE;

    path_bitmap = fs_path_join(punto_montaje, "bitmap.bin");
    path_hash_index = fs_path_join(punto_montaje, "blocks_hash_index.config");
    path_blocks_dir = fs_path_join(punto_montaje, "physical_blocks");
    path_files_dir = fs_path_join(punto_montaje, "files");

    if (fresh_start) {
        log_info(logger, "FRESH_START=TRUE -> Formateando FS en %s", punto_montaje);
        limpiar_fs_previo();
        crear_blocks_y_files_dirs();
        bitmap_inicializar_fresh_start();
        crear_archivos_blocks();
        crear_archivo_blocks_hash_index();
        crear_initial_file();
    } else {
        log_info(logger, "FRESH_START=FALSE -> Levantando FS existente en %s", punto_montaje);
        crear_blocks_y_files_dirs();
        bitmap_cargar_existente();
    }

    fs_hash_index_load(path_hash_index);
}

void fs_destruir(void) {

    // 1) Hash index
    if (hash_index) {

        if (hash_index->cfg)
            config_destroy(hash_index->cfg);

        if (hash_index->map)
            dictionary_destroy(hash_index->map);

        pthread_mutex_destroy(&hash_index->mutex);
        free(hash_index);
        hash_index = NULL;
    }

    // 2) Bitmap
    if (bitmap) {
        bitarray_destroy(bitmap);  // libera struct + bitarray interno
        bitmap = NULL;
    }

    // 3) Paths
    free(path_bitmap);
    free(path_blocks_dir);
    free(path_files_dir);
    free(path_hash_index);
    path_bitmap     = NULL;
    path_blocks_dir = NULL;
    path_files_dir  = NULL;
    path_hash_index = NULL;

    // No hay más estructuras globales que liberar acá por ahora
}


// --------- Operaciones públicas  ---------

fs_result_t fs_crear_file_tag(const char* file, const char* tag, int query_id) {
    usleep(retardo_operacion * 1000);

    if (file_tag_existe(file, tag)) {
        log_error(logger, "Intento de crear File:Tag ya existente %s:%s", file, tag);
        return FS_ERR_ERROR_INTERNO;
    }

    char* file_dir = path_file_dir(file);
    char* tag_dir = path_tag_dir(file, tag);
    char* logical_dir = fs_path_join(tag_dir, "logical_blocks");
    char* meta_path = fs_path_join(tag_dir, "metadata.config");

    crear_directorio_si_no_existe(file_dir);
    crear_directorio_si_no_existe(tag_dir);
    crear_directorio_si_no_existe(logical_dir);

    FILE* meta = fopen(meta_path, "w");
    if (!meta) {
        log_error(logger, "No se pudo crear metadata para %s:%s", file, tag);
        free(file_dir);
        free(tag_dir);
        free(logical_dir);
        free(meta_path);
        return FS_ERR_ERROR_INTERNO;
    }

    fprintf(meta, "TAMAÑO=0\n");
    fprintf(meta, "BLOCKS=[]\n");
    fprintf(meta, "ESTADO=WORK_IN_PROGRESS\n");
    fclose(meta);

    log_info(logger, "##%d - File Creado %s:%s", query_id, file, tag);

    free(file_dir);
    free(tag_dir);
    free(logical_dir);
    free(meta_path);

    return FS_OK;
}

fs_result_t fs_truncar(const char* file, const char* tag, uint32_t nuevo_tamanio, int query_id) {
    usleep(retardo_operacion * 1000);

    t_config* metadata = metadata_abrir(file, tag);
    if (!metadata) {
        log_error(logger, "TRUNCATE sobre File:Tag inexistente %s:%s", file, tag);
        return FS_ERR_FILE_INEXISTENTE;
    }

    const char* estado = config_get_string_value(metadata, "ESTADO");
    if (estado && strcmp(estado, "COMMITED") == 0) {
        log_error(logger, "TRUNCATE no permitido sobre %s:%s en estado COMMITED", file, tag);
        metadata_guardar_y_cerrar(metadata);
        return FS_ERR_ESCRITURA_NO_PERMITIDA;
    }

    int bloques_actuales_cant = 0;
    int* bloques_actuales = leer_lista_bloques(metadata, &bloques_actuales_cant);

    int bloques_nuevos_cant = nuevo_tamanio / BLOCK_SIZE;

    // Agrandar
    if (bloques_nuevos_cant > bloques_actuales_cant) {
        bloques_actuales = realloc(bloques_actuales, sizeof(int) * bloques_nuevos_cant);
        for (int i = bloques_actuales_cant; i < bloques_nuevos_cant; i++) {
            bloques_actuales[i] = 0; // apuntan al bloque físico 0
            char* logical_path = path_logical_block(file, tag, i);
            char* physical_path = path_physical_block(0);
            if (link(physical_path, logical_path) == -1) {
                log_error(logger, "Error creando hard link en TRUNCATE para %s:%s bloque lógico %d: %s",
                          file, tag, i, strerror(errno));
            } else {
                log_info(logger, "##%d - %s:%s Se agregó el hard link del bloque lógico %d al bloque físico 0",
                         query_id, file, tag, i);
            }
            free(logical_path);
            free(physical_path);
        }
    }

    // Achicar
    if (bloques_nuevos_cant < bloques_actuales_cant) {
        for (int i = bloques_actuales_cant - 1; i >= bloques_nuevos_cant; i--) {
            int bloque_fisico = bloques_actuales[i];

            char* logical_path = path_logical_block(file, tag, i);
            if (unlink(logical_path) == -1) {
                log_error(logger, "Error eliminando hard link lógico %s: %s", logical_path, strerror(errno));
            } else {
                log_info(logger, "##%d - %s:%s Se eliminó el hard link del bloque lógico %d al bloque físico %d",
                         query_id, file, tag, i, bloque_fisico);
            }
            free(logical_path);

            char* physical_path = path_physical_block(bloque_fisico);
            struct stat st;
            if (stat(physical_path, &st) == 0) {
                if (st.st_nlink == 1) {
                    liberar_bloque_fisico(bloque_fisico, query_id);
                }
            }
            free(physical_path);
        }
    }

    if (bloques_nuevos_cant == 0) {
        free(bloques_actuales);
        bloques_actuales = NULL;
    }

    char* size_str = string_from_format("%u", nuevo_tamanio);
    config_set_value(metadata, "TAMAÑO", size_str);
    free(size_str);

    escribir_lista_bloques(metadata, bloques_actuales, bloques_nuevos_cant);

    metadata_guardar_y_cerrar(metadata);
    free(bloques_actuales);

    log_info(logger, "##%d - File Truncado %s:%s - Tamaño: %u", query_id, file, tag, nuevo_tamanio);

    return FS_OK;
}

fs_result_t fs_leer_bloque(const char* file, const char* tag, uint32_t nro_bloque_logico, void* buffer_out, int query_id) {
    usleep(retardo_operacion * 1000);
    usleep(retardo_acceso_bloque * 1000);

    t_config* metadata = metadata_abrir(file, tag);
    if (!metadata) {
        log_error(logger, "READ sobre File:Tag inexistente %s:%s", file, tag);
        return FS_ERR_FILE_INEXISTENTE;
    }

    int cant_bloques_local = 0;
    int* bloques = leer_lista_bloques(metadata, &cant_bloques_local);
    if (nro_bloque_logico >= (uint32_t)cant_bloques_local) {
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        log_error(logger, "READ fuera de límite en %s:%s bloque lógico %u", file, tag, nro_bloque_logico);
        return FS_ERR_FUERA_DE_RANGO;
    }

    int bloque_fisico = bloques[nro_bloque_logico];
    char* physical_path = path_physical_block(bloque_fisico);

    FILE* f = fopen(physical_path, "rb");
    if (!f) {
        log_error(logger, "No se pudo abrir bloque físico %s para lectura", physical_path);
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        free(physical_path);
        return FS_ERR_ERROR_INTERNO;
    }

    size_t leidos = fread(buffer_out, 1, BLOCK_SIZE, f);
    fclose(f);
    if (leidos < (size_t)BLOCK_SIZE) {
        memset((char*)buffer_out + leidos, 0, BLOCK_SIZE - leidos);
    }

    log_info(logger, "##%d - Bloque Lógico Leído %s:%s - Número de Bloque: %u", query_id, file, tag, nro_bloque_logico);

    metadata_guardar_y_cerrar(metadata);
    free(bloques);
    free(physical_path);

    return FS_OK;
}

fs_result_t fs_escribir_bloque(const char* file, const char* tag, uint32_t nro_bloque_logico, const void* buffer_in, int query_id) {
    usleep(retardo_operacion * 1000);
    usleep(retardo_acceso_bloque * 1000);

    t_config* metadata = metadata_abrir(file, tag);
    if (!metadata) {
        log_error(logger, "WRITE sobre File:Tag inexistente %s:%s", file, tag);
        return FS_ERR_FILE_INEXISTENTE;
    }

    const char* estado = config_get_string_value(metadata, "ESTADO");
    if (estado && strcmp(estado, "COMMITED") == 0) {
        log_error(logger, "WRITE no permitido sobre %s:%s en estado COMMITED", file, tag);
        metadata_guardar_y_cerrar(metadata);
        return FS_ERR_ESCRITURA_NO_PERMITIDA;
    }

    int cant_bloques_local = 0;
    int* bloques = leer_lista_bloques(metadata, &cant_bloques_local);
    if (nro_bloque_logico >= (uint32_t)cant_bloques_local) {
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        log_error(logger, "WRITE fuera de límite en %s:%s bloque lógico %u", file, tag, nro_bloque_logico);
        return FS_ERR_FUERA_DE_RANGO;
    }

    int bloque_fisico_actual = bloques[nro_bloque_logico];
    char* physical_path = path_physical_block(bloque_fisico_actual);

    struct stat st;
    if (stat(physical_path, &st) == -1) {
        log_error(logger, "No se pudo hacer stat de %s: %s", physical_path, strerror(errno));
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        free(physical_path);
        return FS_ERR_ERROR_INTERNO;
    }

    // Si el bloque físico está compartido por más de un hard link, hacemos copy-on-write
    if (st.st_nlink > 1) {
        int nuevo_bloque_fisico = reservar_bloque_fisico(query_id);
        if (nuevo_bloque_fisico == -1) {
            metadata_guardar_y_cerrar(metadata);
            free(bloques);
            free(physical_path);
            return FS_ERR_ESPACIO_INSUFICIENTE;
        }

        char* nueva_ruta_fisica = path_physical_block(nuevo_bloque_fisico);

        char* logical_path = path_logical_block(file, tag, nro_bloque_logico);
        if (unlink(logical_path) == -1) {
            log_error(logger, "Error eliminando hard link anterior %s: %s", logical_path, strerror(errno));
        } else {
            log_info(logger, "##%d - %s:%s Se eliminó el hard link del bloque lógico %u al bloque físico %d",
                     query_id, file, tag, nro_bloque_logico, bloque_fisico_actual);
        }

        if (link(nueva_ruta_fisica, logical_path) == -1) {
            log_error(logger, "Error creando nuevo hard link %s -> %s: %s",
                      logical_path, nueva_ruta_fisica, strerror(errno));
        } else {
            log_info(logger, "##%d - %s:%s Se agregó el hard link del bloque lógico %u al bloque físico %d",
                     query_id, file, tag, nro_bloque_logico, nuevo_bloque_fisico);
        }

        if (stat(physical_path, &st) == 0 && st.st_nlink == 1) {
            liberar_bloque_fisico(bloque_fisico_actual, query_id);
        }

        bloques[nro_bloque_logico] = nuevo_bloque_fisico;
        free(physical_path);
        physical_path = nueva_ruta_fisica;
        free(logical_path);
    }

    FILE* f = fopen(physical_path, "rb+");
    if (!f) {
        log_error(logger, "No se pudo abrir bloque físico %s para escritura", physical_path);
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        free(physical_path);
        return FS_ERR_ERROR_INTERNO;
    }

    fwrite(buffer_in, BLOCK_SIZE, 1, f);
    fflush(f);
    fclose(f);

    escribir_lista_bloques(metadata, bloques, cant_bloques_local);
    metadata_guardar_y_cerrar(metadata);

    log_info(logger, "##%d - Bloque Lógico Escrito %s:%s - Número de Bloque: %u", query_id, file, tag, nro_bloque_logico);

    free(bloques);
    free(physical_path);

    return FS_OK;
}

fs_result_t fs_tag_file(const char* file, const char* tag_origen, const char* tag_destino, int query_id)
{
    // ---- 1) Verificar existencia del File ----
    char* path_file = path_file_dir(file);
    if (access(path_file, F_OK) != 0) {
        free(path_file);
        return FS_ERR_FILE_INEXISTENTE;
    }

    // ---- 2) Verificar existencia del tag origen ----
    char* path_tag_origen = path_tag_dir(file, tag_origen);
    if (access(path_tag_origen, F_OK) != 0) {
        free(path_file);
        free(path_tag_origen);
        return FS_ERR_TAG_INEXISTENTE;
    }

    // ---- 3) Verificar inexistencia del tag destino ----
    char* path_tag_destino = path_tag_dir(file, tag_destino);
    if (access(path_tag_destino, F_OK) == 0) {
        free(path_file);
        free(path_tag_origen);
        free(path_tag_destino);
        return FS_ERR_TAG_PREEXISTENTE;
    }

    // Crear estructura del tag destino
    mkdir(path_tag_destino, 0777);

    char* meta_origen   = path_metadata(file, tag_origen);
    char* meta_destino  = path_metadata(file, tag_destino);

    char* logi_origen   = path_logical_blocks_dir(file, tag_origen);
    char* logi_destino  = path_logical_blocks_dir(file, tag_destino);

    mkdir(logi_destino, 0777);

    // ---- 4) Copiar metadata ----
    t_config* meta = config_create(meta_origen);
    if (!meta) {

        // cleanup
        free(path_file);
        free(path_tag_origen);
        free(path_tag_destino);
        free(meta_origen);
        free(meta_destino);
        free(logi_origen);
        free(logi_destino);

        return FS_ERR_ERROR_INTERNO;
    }

    config_set_value(meta, "ESTADO", "WORK_IN_PROGRESS");
    config_save_in_file(meta, meta_destino);
    config_destroy(meta);

    // ---- 5) Copiar hardlinks de bloques ----
    DIR* dir = opendir(logi_origen);
    if (!dir) {

        free(path_file);
        free(path_tag_origen);
        free(path_tag_destino);
        free(meta_origen);
        free(meta_destino);
        free(logi_origen);
        free(logi_destino);

        return FS_ERR_ERROR_INTERNO;
    }

    struct dirent* ent;

    while ((ent = readdir(dir)) != NULL) {

        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;

        char* src = string_from_format("%s/%s", logi_origen,  ent->d_name);
        char* dst = string_from_format("%s/%s", logi_destino, ent->d_name);

        if (link(src, dst) != 0) {

            closedir(dir);
            free(src);
            free(dst);

            free(path_file);
            free(path_tag_origen);
            free(path_tag_destino);
            free(meta_origen);
            free(meta_destino);
            free(logi_origen);
            free(logi_destino);

            return FS_ERR_ERROR_INTERNO;
        }

        free(src);
        free(dst);
    }

    closedir(dir);

    log_info(logger, "##%d - Tag creado %s:%s", query_id, file, tag_destino);

    // Limpieza final
    free(path_file);
    free(path_tag_origen);
    free(path_tag_destino);
    free(meta_origen);
    free(meta_destino);
    free(logi_origen);
    free(logi_destino);

    return FS_OK;
}

fs_result_t fs_commit_tag(const char* file, const char* tag, int query_id)
{
    // Retardo general de la operación
    usleep(retardo_operacion * 1000);

    t_config* metadata = metadata_abrir(file, tag);
    if (!metadata) {
        log_error(logger, "COMMIT sobre File:Tag inexistente %s:%s", file, tag);
        return FS_ERR_FILE_INEXISTENTE;
    }

    const char* estado = config_get_string_value(metadata, "ESTADO");
    if (estado && strcmp(estado, "COMMITED") == 0) {
        // Ya estaba confirmado: no hacemos nada (enunciado lo dice explícitamente)
        log_info(logger,
                 "##%d - Commit de File:Tag %s:%s (ya se encontraba COMMITED, no se realizan cambios)",
                 query_id, file, tag);
        metadata_guardar_y_cerrar(metadata);
        return FS_OK;
    }

    int cant_bloques_logicos = 0;
    int* bloques = leer_lista_bloques(metadata, &cant_bloques_logicos);

    // Si no tiene bloques, simplemente marcamos COMMITED y salimos
    if (!bloques || cant_bloques_logicos == 0) {
        config_set_value(metadata, "ESTADO", "COMMITED");
        metadata_guardar_y_cerrar(metadata);
        free(bloques);

        log_info(logger, "##%d - Commit de File:Tag %s:%s (sin bloques)", query_id, file, tag);
        return FS_OK;
    }

    // Buffer para leer cada bloque físico
    void* buffer = malloc(BLOCK_SIZE);
    if (!buffer) {
        metadata_guardar_y_cerrar(metadata);
        free(bloques);
        return FS_ERR_ERROR_INTERNO;
    }

    for (int i = 0; i < cant_bloques_logicos; i++) {

        // Retardo por acceso a bloque (enunciado)
        usleep(retardo_acceso_bloque * 1000);

        int bloque_fisico = bloques[i];
        char* path_fisica = path_physical_block(bloque_fisico);

        FILE* f = fopen(path_fisica, "rb");
        if (!f) {
            log_error(logger,
                      "COMMIT: no se pudo abrir bloque físico %s (bloque %d) para lectura",
                      path_fisica, bloque_fisico);
            free(path_fisica);
            free(buffer);
            free(bloques);
            metadata_guardar_y_cerrar(metadata);
            return FS_ERR_ERROR_INTERNO;
        }

        size_t leidos = fread(buffer, 1, BLOCK_SIZE, f);
        fclose(f);

        // Si leyó menos, rellenamos con ceros (igual que en READ)
        if (leidos < (size_t)BLOCK_SIZE) {
            memset((char*)buffer + leidos, 0, BLOCK_SIZE - leidos);
        }

        // 1) Calcular hash del contenido del bloque
        char* hash_hex = fs_md5_block(buffer, BLOCK_SIZE);
        if (!hash_hex) {
            log_error(logger, "COMMIT: error calculando MD5 del bloque físico %d", bloque_fisico);
            free(path_fisica);
            free(buffer);
            free(bloques);
            metadata_guardar_y_cerrar(metadata);
            return FS_ERR_ERROR_INTERNO;
        }

        // 2) Buscar si ya existe un bloque físico con ese contenido
        int bloque_fisico_existente = fs_hash_index_find(hash_hex);

        if (bloque_fisico_existente == -1) {
            // No existe aún: agregamos el hash -> bloque_fisico actual
            fs_hash_index_add(hash_hex, bloque_fisico);
        } else if (bloque_fisico_existente != bloque_fisico) {
            // Hay un bloque físico con el mismo contenido: deduplicar

            // Ruta del bloque lógico actual
            char* logical_path = path_logical_block(file, tag, (uint32_t)i);

            // 2.a) Deslinkear el hard link al bloque físico actual
            if (unlink(logical_path) == -1) {
                log_error(logger,
                          "COMMIT: error eliminando hard link lógico %s: %s",
                          logical_path, strerror(errno));
            } else {
                log_info(logger,
                         "##%d - %s:%s Se eliminó el hard link del bloque lógico %d al bloque físico %d",
                         query_id, file, tag, i, bloque_fisico);
            }

            // 2.b) Crear link al bloque físico ya existente
            char* path_fisica_existente = path_physical_block(bloque_fisico_existente);
            if (link(path_fisica_existente, logical_path) == -1) {
                log_error(logger,
                          "COMMIT: error creando nuevo hard link %s -> %s: %s",
                          logical_path, path_fisica_existente, strerror(errno));
            } else {
                log_info(logger,
                         "##%d - %s:%s Se agregó el hard link del bloque lógico %d al bloque físico %d",
                         query_id, file, tag, i, bloque_fisico_existente);
                // Log explícito de reasignación (deduplicación)
                log_info(logger,
                         "##%d - %s:%s Bloque Lógico %d se reasigna de %d a %d",
                         query_id, file, tag, i, bloque_fisico, bloque_fisico_existente);
            }

            // 2.c) Si el bloque físico anterior quedó con un solo link (el propio archivo físico),
            //      quiere decir que ningún bloque lógico lo usa -> liberar en bitmap (y limpiar hash index)
            struct stat st;
            if (stat(path_fisica, &st) == 0 && st.st_nlink == 1) {
                liberar_bloque_fisico(bloque_fisico, query_id);
            }

            // Actualizar metadata para el bloque lógico i
            bloques[i] = bloque_fisico_existente;

            free(path_fisica_existente);
            free(logical_path);
        }

        free(hash_hex);
        free(path_fisica);
    }

    free(buffer);

    // Guardar la nueva lista de bloques (por si hubo reasignaciones de nro de bloque físico)
    escribir_lista_bloques(metadata, bloques, cant_bloques_logicos);

    // Cambiar estado a COMMITED
    config_set_value(metadata, "ESTADO", "COMMITED");
    metadata_guardar_y_cerrar(metadata);

    free(bloques);

    log_info(logger, "##%d - Commit de File:Tag %s:%s", query_id, file, tag);

    return FS_OK;
}

fs_result_t fs_delete_tag(const char* file, const char* tag, int query_id)
{
    usleep(retardo_operacion * 1000);

    // 1) Verificar que el File:Tag exista
    if (!file_tag_existe(file, tag)) {
        log_error(logger, "DELETE_TAG sobre File:Tag inexistente %s:%s", file, tag);
        return FS_ERR_TAG_INEXISTENTE;
    }

    // 2) Abrir metadata para leer la lista de bloques
    t_config* metadata = metadata_abrir(file, tag);
    if (!metadata) {
        log_error(logger, "DELETE_TAG no pudo abrir metadata de %s:%s", file, tag);
        return FS_ERR_ERROR_INTERNO;
    }

    int cant_bloques_local = 0;
    int* bloques = leer_lista_bloques(metadata, &cant_bloques_local);

    // 3) Eliminar hard-links de logical_blocks y liberar bloques físicos si corresponde
    for (int i = cant_bloques_local - 1; i >= 0; i--) {
        int bloque_fisico = bloques[i];

        char* logical_path = path_logical_block(file, tag, i);
        if (unlink(logical_path) == -1) {
            log_error(logger,
                      "Error eliminando hard link lógico %s (File:Tag %s:%s, bloque lógico %d): %s",
                      logical_path, file, tag, i, strerror(errno));
        } else {
            log_info(logger,
                     "##%d - %s:%s Se eliminó el hard link del bloque lógico %d al bloque físico %d",
                     query_id, file, tag, i, bloque_fisico);
        }
        free(logical_path);

        // Ver si el bloque físico quedó sin referencias (solo 1 hard link → el propio archivo de bloque)
        char* physical_path = path_physical_block(bloque_fisico);
        struct stat st;
        if (stat(physical_path, &st) == 0) {
            if (st.st_nlink == 1) {
                // Nadie más lo referencia → liberar en el bitmap (y limpiar hash index)
                liberar_bloque_fisico(bloque_fisico, query_id);
            }
        }
        free(physical_path);
    }

    // No vamos a volver a guardar metadata; simplemente la destruimos y borramos el archivo.
    config_destroy(metadata);
    free(bloques);

    // 4) Borrar metadata.config y el directorio logical_blocks
    char* meta_path = path_metadata(file, tag);
    unlink(meta_path);
    free(meta_path);

    char* logical_dir = path_logical_blocks_dir(file, tag);

    // Por las dudas, limpiar cualquier archivo colgado en logical_blocks (no debería haber, pero es defensivo)
    DIR* dir = opendir(logical_dir);
    if (dir) {
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL) {
            if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
                continue;

            char* extra = string_from_format("%s/%s", logical_dir, ent->d_name);
            unlink(extra);
            free(extra);
        }
        closedir(dir);
    }

    // Intentar borrar el directorio logical_blocks
    if (rmdir(logical_dir) == -1) {
        log_error(logger, "Error eliminando directorio logical_blocks %s: %s",
                  logical_dir, strerror(errno));
    }
    free(logical_dir);

    // 5) Borrar el directorio del tag
    char* tag_dir = path_tag_dir(file, tag);
    if (rmdir(tag_dir) == -1) {
        log_error(logger, "Error eliminando directorio de tag %s: %s",
                  tag_dir, strerror(errno));
    }
    free(tag_dir);

    // 6) Si el directorio del File quedó vacío (sin otros tags), se elimina el File completo
    char* file_dir = path_file_dir(file);
    DIR* dir_file = opendir(file_dir);
    if (dir_file) {
        bool vacio = true;
        struct dirent* ent;
        while ((ent = readdir(dir_file)) != NULL) {
            if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
                // Quedó al menos otro tag u otro archivo
                vacio = false;
                break;
            }
        }
        closedir(dir_file);

        if (vacio) {
            if (rmdir(file_dir) == -1) {
                log_error(logger, "Error eliminando directorio de File %s: %s",
                          file_dir, strerror(errno));
            } else {
                log_info(logger, "Directorio del File %s eliminado al no quedar tags", file);
            }
        }
    }
    free(file_dir);

    // 7) Log final de la operación
    log_info(logger, "##%d - Tag Eliminado %s:%s", query_id, file, tag);

    return FS_OK;
}

// --------- Funcionalidades de HASH ---------

char* fs_md5_block(void* data, size_t size) {
    // crypto_md5 devuelve un string malloc'd de 32 caracteres hex
    char* hash = crypto_md5(data, size);
    return hash;
}

// Carga una entrada del config (hash -> "nro_bloque") al dictionary en memoria
static void _hash_index_cfg_to_map(char* key, void* value) {
    if (!key || !value || !hash_index || !hash_index->map) return;

    int block_num = atoi((char*)value);

    // SANITIZACIÓN:
    // - ignorar fuera de rango
    // - ignorar bloques que el bitmap marca como libres
    //   (evita que quede hash -> bloque huérfano/libre)
    if (block_num < 0 || block_num >= cant_bloques) {
        return;
    }
    if (bitmap && !bitarray_test_bit(bitmap, block_num)) {
        return;
    }

    dictionary_put(hash_index->map, key, int_to_ptr(block_num));
}

// ---- Remoción de entradas del índice por bloque físico ----
static int _aux_block_to_remove = -1;
static t_list* _aux_hashes_to_remove = NULL;

static void _collect_hashes_for_block(char* key, void* value) {
    if (!_aux_hashes_to_remove || !key) return;

    int block_num = ptr_to_int(value);
    if (block_num == _aux_block_to_remove) {
        // copiamos la key para poder liberar luego sin depender del diccionario
        list_add(_aux_hashes_to_remove, strdup(key));
    }
}

static void fs_hash_index_remove_block(int block_num) {
    if (!hash_index || !hash_index->map || !hash_index->cfg) return;

    pthread_mutex_lock(&hash_index->mutex);

    _aux_block_to_remove = block_num;
    _aux_hashes_to_remove = list_create();

    // Recolectar hashes a remover
    dictionary_iterator(hash_index->map, _collect_hashes_for_block);

    // Removerlos del map
    for (int i = 0; i < list_size(_aux_hashes_to_remove); i++) {
        char* hash = (char*)list_get(_aux_hashes_to_remove, i);
        dictionary_remove(hash_index->map, hash);
        free(hash);
    }

    list_destroy(_aux_hashes_to_remove);
    _aux_hashes_to_remove = NULL;
    _aux_block_to_remove = -1;

    // Reescribir config en base al map
    fs_hash_index_save();

    pthread_mutex_unlock(&hash_index->mutex);
}

void fs_hash_index_load(const char* path_blocks_hash_index) {

    hash_index = malloc(sizeof(fs_hash_index_t));
    if (!hash_index) {
        log_error(logger, "No se pudo reservar memoria para hash_index");
        return;
    }
    pthread_mutex_init(&hash_index->mutex, NULL);
    // config_create no acepta const char* en la commons vieja, casteamos
    hash_index->cfg = config_create((char*)path_blocks_hash_index);

    if (!hash_index->cfg) {
        // Si no existe el archivo, lo creamos vacío y volvemos a intentar
        FILE* f = fopen(path_blocks_hash_index, "w");
        if (f) fclose(f);

        hash_index->cfg = config_create((char*)path_blocks_hash_index);
        if (!hash_index->cfg) {
            log_error(logger,
                      "No se pudo crear/abrir blocks_hash_index.config en %s",
                      path_blocks_hash_index);
            pthread_mutex_destroy(&hash_index->mutex);
            free(hash_index);
            hash_index = NULL;
            return;
        }
    }

    hash_index->map = dictionary_create();
    
    dictionary_iterator(hash_index->cfg->properties, _hash_index_cfg_to_map);

    fs_hash_index_save();
}

// Vuelca una entrada del dictionary en memoria al t_config (para luego guardar en disco)
static void _hash_index_add_entry(char* hash, void* value) {
    char* num = string_from_format("%d", ptr_to_int(value));
    config_set_value(hash_index->cfg, hash, num);
    free(num);
}

void fs_hash_index_save(void) {

    if (!hash_index || !hash_index->cfg)
        return;

    // Limpiamos todas las propiedades actuales del config
    if (hash_index->cfg->properties) {
        dictionary_destroy_and_destroy_elements(hash_index->cfg->properties, free);
    }
    hash_index->cfg->properties = dictionary_create();

    // Volcar nuevamente las entradas del dictionary al config
    dictionary_iterator(hash_index->map, _hash_index_add_entry);

    // Guardar en disco
    config_save(hash_index->cfg);
}

int fs_hash_index_find(const char* hash_hex) {

    // Por seguridad
    if (!hash_index || !hash_index->map || !hash_hex)
        return -1;

    // dictionary_* no recibe const, casteamos
    if (dictionary_has_key(hash_index->map, (char*)hash_hex)) {
        return ptr_to_int(dictionary_get(hash_index->map, (char*)hash_hex));
    }

    return -1;
}

void fs_hash_index_add(const char* hash_hex, int block_num) {
    pthread_mutex_lock(&hash_index->mutex);

    dictionary_put(hash_index->map, (char*)hash_hex, int_to_ptr(block_num));

    char* v = string_itoa(block_num);
    config_set_value(hash_index->cfg, (char*)hash_hex, v);
    free(v);

    config_save(hash_index->cfg);

    pthread_mutex_unlock(&hash_index->mutex);
}