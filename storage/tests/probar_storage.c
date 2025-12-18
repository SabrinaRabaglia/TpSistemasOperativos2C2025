// storage/tests/probar_storage.c
//
// Programa de pruebas para el FileSystem de Storage
// Ignora completamente la carpeta "viejo": usa solo la API
// de include/filesystem.h + include/inicializar_estructuras.h.
//
// Cómo compilar (parado en storage/):
//   make test
//
// Cómo ejecutar (parado en storage/):
//   bin/storage_tests
//   # o explícito:
//   bin/storage_tests storage_test.config
//
// Asegurate de que storage_test.config tenga FRESH_START=TRUE
// para empezar siempre con el FS limpio.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include <commons/log.h>
#include <commons/config.h>

#include "inicializar_estructuras.h"
#include "filesystem.h"

// Contadores simples de tests
static int tests_ok   = 0;
static int tests_fail = 0;

// ---------- Helpers de asserts ----------

static void assert_eq(const char* nombre, fs_result_t esperado, fs_result_t real) {
    if (real == esperado) {
        printf("[OK]   %s (rc=%d)\n", nombre, real);
        tests_ok++;
    } else {
        printf("[FAIL] %s (esperado=%d, real=%d)\n", nombre, esperado, real);
        tests_fail++;
    }
}

static void assert_ok(const char* nombre, fs_result_t real) {
    assert_eq(nombre, FS_OK, real);
}

static void assert_bool(const char* nombre, bool condicion) {
    if (condicion) {
        printf("[OK]   %s\n", nombre);
        tests_ok++;
    } else {
        printf("[FAIL] %s\n", nombre);
        tests_fail++;
    }
}

static void assert_buffer_char(const char* nombre, const void* buffer, size_t len, char esperado) {
    const unsigned char* p = buffer;
    bool ok = true;
    for (size_t i = 0; i < len; i++) {
        if (p[i] != (unsigned char)esperado) {
            ok = false;
            break;
        }
    }
    assert_bool(nombre, ok);
}

// ---------- Casos de prueba ----------

// 1) Crea MATERIAS:BASE, trunca a 3 bloques y verifica lecturas/escrituras
static void test_create_truncate_rw(void) {
    printf("\n=== test_create_truncate_rw ===\n");

    fs_result_t r;
    int query_id = 1;

    // 1) Crear file:tag MATERIAS:BASE
    r = fs_crear_file_tag("MATERIAS", "BASE", query_id++);
    assert_ok("CREATE MATERIAS:BASE", r);

    // 2) Truncar a 3 bloques lógicos
    uint32_t nuevo_tamanio = (uint32_t)(3 * BLOCK_SIZE);
    r = fs_truncar("MATERIAS", "BASE", nuevo_tamanio, query_id++);
    assert_ok("TRUNCATE MATERIAS:BASE a 3 bloques", r);

    // 3) Escribir bloques lógicos 0 y 2
    char* buf  = malloc(BLOCK_SIZE);
    char* buf2 = malloc(BLOCK_SIZE);

    // 3.1) WRITE bloque 0 con 'A'
    memset(buf, 'A', BLOCK_SIZE);
    r = fs_escribir_bloque("MATERIAS", "BASE", 0, buf, query_id++);
    assert_ok("WRITE bloque 0 (A...)", r);

    // 3.2) WRITE bloque 2 con 'B'
    memset(buf, 'B', BLOCK_SIZE);
    r = fs_escribir_bloque("MATERIAS", "BASE", 2, buf, query_id++);
    assert_ok("WRITE bloque 2 (B...)", r);

    // 4) READ bloque 0 y verificar 'A'
    memset(buf2, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "BASE", 0, buf2, query_id++);
    assert_ok("READ bloque 0", r);
    assert_buffer_char("Contenido bloque 0 = 'A'", buf2, BLOCK_SIZE, 'A');

    // 5) READ bloque 2 y verificar 'B'
    memset(buf2, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "BASE", 2, buf2, query_id++);
    assert_ok("READ bloque 2", r);
    assert_buffer_char("Contenido bloque 2 = 'B'", buf2, BLOCK_SIZE, 'B');

    // 6) READ bloque 3 (fuera de rango) debería fallar con FS_ERR_FUERA_DE_RANGO
    memset(buf2, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "BASE", 3, buf2, query_id++);
    assert_eq("READ bloque 3 fuera de rango", FS_ERR_FUERA_DE_RANGO, r);

    free(buf);
    free(buf2);
}

// 2) Prueba errores básicos: file inexistente, File:Tag inexistente
static void test_errores_basicos(void) {
    printf("\n=== test_errores_basicos ===\n");

    fs_result_t r;
    int query_id = 50;

    // TRUNCATE sobre file inexistente
    r = fs_truncar("NO_EXISTO", "BASE", BLOCK_SIZE, query_id++);
    assert_eq("TRUNCATE sobre file inexistente", FS_ERR_FILE_INEXISTENTE, r);

    // READ sobre File:Tag inexistente (tu implementación usa FILE_INEXISTENTE para este caso genérico)
    char* buf = malloc(BLOCK_SIZE);
    memset(buf, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "TAG_INEXISTENTE", 0, buf, query_id++);
    assert_eq("READ sobre File:Tag inexistente", FS_ERR_FILE_INEXISTENTE, r);
    free(buf);
}

// 3) Prueba TAG, escritura sobre tag, COMMIT (deduplicación) y DELETE_TAG
static void test_tags_y_commit(void) {
    printf("\n=== test_tags_y_commit ===\n");

    fs_result_t r;
    int query_id = 100;

    char* buf  = malloc(BLOCK_SIZE);
    char* buf2 = malloc(BLOCK_SIZE);

    // 1) Crear tag TMP a partir de BASE
    r = fs_tag_file("MATERIAS", "BASE", "TMP", query_id++);
    assert_ok("TAG MATERIAS:BASE -> TMP", r);

    // 2) Escribir en tag TMP (bloque lógico 1)
    memset(buf, 'C', BLOCK_SIZE);
    r = fs_escribir_bloque("MATERIAS", "TMP", 1, buf, query_id++);
    assert_ok("WRITE bloque 1 en tag TMP (C...)", r);

    // 3) COMMIT_TAG TMP
    r = fs_commit_tag("MATERIAS", "TMP", query_id++);
    assert_ok("COMMIT_TAG MATERIAS:TMP", r);

    // 4) Leer desde el propio tag TMP el bloque 1 y esperar 'C'
    memset(buf2, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "TMP", 1, buf2, query_id++);
    assert_ok("READ bloque 1 desde TMP luego de COMMIT", r);
    assert_buffer_char("Contenido bloque 1 en TMP = 'C' luego de COMMIT", buf2, BLOCK_SIZE, 'C');

    // 5) DELETE_TAG TMP (caso exitoso)
    r = fs_delete_tag("MATERIAS", "TMP", query_id++);
    assert_ok("DELETE_TAG TMP", r);

    free(buf);
    free(buf2);
}

// 4) Errores de TAG: file inexistente, tag origen inexistente, tag destino preexistente
static void test_tag_errores(void) {
    printf("\n=== test_tag_errores ===\n");

    fs_result_t r;
    int query_id = 130;

    // Crear un file nuevo para este test
    r = fs_crear_file_tag("CURSOS", "BASE", query_id++);
    assert_ok("CREATE CURSOS:BASE", r);

    // TAG correcto
    r = fs_tag_file("CURSOS", "BASE", "V1", query_id++);
    assert_ok("TAG CURSOS:BASE -> V1", r);

    // TAG con destino preexistente
    r = fs_tag_file("CURSOS", "BASE", "V1", query_id++);
    assert_eq("TAG con tag destino preexistente", FS_ERR_TAG_PREEXISTENTE, r);

    // TAG con tag origen inexistente
    r = fs_tag_file("CURSOS", "NO_EXISTE", "V2", query_id++);
    assert_eq("TAG con tag origen inexistente", FS_ERR_TAG_INEXISTENTE, r);

    // TAG con file inexistente
    r = fs_tag_file("NO_FILE", "BASE", "TMP", query_id++);
    assert_eq("TAG con file inexistente", FS_ERR_FILE_INEXISTENTE, r);

    // Limpieza opcional: borrar V1
    r = fs_delete_tag("CURSOS", "V1", query_id++);
    // No importa demasiado si falla acá; es limpieza.
    if (r == FS_OK) {
        printf("[OK]   DELETE_TAG CURSOS:V1 (limpieza)\n");
        tests_ok++;
    } else {
        printf("[WARN] DELETE_TAG CURSOS:V1 (limpieza) devolvió rc=%d\n", r);
    }
}

// 5) Errores de DELETE_TAG: tag inexistente
static void test_delete_tag_inexistente(void) {
    printf("\n=== test_delete_tag_inexistente ===\n");

    fs_result_t r;
    int query_id = 150;

    // MATERIAS:TMP fue creado y borrado en test_tags_y_commit.
    // Acá verificamos que borrar de nuevo devuelva TAG_INEXISTENTE.
    r = fs_delete_tag("MATERIAS", "TMP", query_id++);
    assert_eq("DELETE_TAG sobre tag inexistente", FS_ERR_TAG_INEXISTENTE, r);
}

// 6) WRITE/TRUNCATE no permitidos sobre tag en estado COMMITED
static void test_commit_write_truncate_prohibidos(void) {
    printf("\n=== test_commit_write_truncate_prohibidos ===\n");

    fs_result_t r;
    int query_id = 160;

    char* buf = malloc(BLOCK_SIZE);

    // Crear file COMMIT:BASE
    r = fs_crear_file_tag("COMMIT", "BASE", query_id++);
    assert_ok("CREATE COMMIT:BASE", r);

    // Truncar a 1 bloque
    r = fs_truncar("COMMIT", "BASE", BLOCK_SIZE, query_id++);
    assert_ok("TRUNCATE COMMIT:BASE a 1 bloque", r);

    // Crear tag TMP a partir de BASE
    r = fs_tag_file("COMMIT", "BASE", "TMP", query_id++);
    assert_ok("TAG COMMIT:BASE -> TMP", r);

    // Escribir en tag TMP
    memset(buf, 'Z', BLOCK_SIZE);
    r = fs_escribir_bloque("COMMIT", "TMP", 0, buf, query_id++);
    assert_ok("WRITE COMMIT:TMP antes de COMMIT", r);

    // COMMIT_TAG
    r = fs_commit_tag("COMMIT", "TMP", query_id++);
    assert_ok("COMMIT_TAG COMMIT:TMP", r);

    // WRITE sobre tag COMMITED debería fallar con ESCRITURA_NO_PERMITIDA
    memset(buf, 'Y', BLOCK_SIZE);
    r = fs_escribir_bloque("COMMIT", "TMP", 0, buf, query_id++);
    assert_eq("WRITE sobre tag COMMITED", FS_ERR_ESCRITURA_NO_PERMITIDA, r);

    // TRUNCATE sobre tag COMMITED debería fallar igual
    r = fs_truncar("COMMIT", "TMP", 0, query_id++);
    assert_eq("TRUNCATE sobre tag COMMITED", FS_ERR_ESCRITURA_NO_PERMITIDA, r);

    // Limpieza: borrar el tag TMP (si todavía existe)
    r = fs_delete_tag("COMMIT", "TMP", query_id++);
    if (r == FS_OK) {
        printf("[OK]   DELETE_TAG COMMIT:TMP (limpieza)\n");
        tests_ok++;
    } else {
        printf("[WARN] DELETE_TAG COMMIT:TMP (limpieza) rc=%d\n", r);
    }

    free(buf);
}

// 7) FS_ERR_ESPACIO_INSUFICIENTE llenando todos los bloques físicos
static void test_espacio_insuficiente(void) {
    printf("\n=== test_espacio_insuficiente ===\n");

    fs_result_t r;
    int query_id = 200;

    char* buf = malloc(BLOCK_SIZE);
    memset(buf, 'X', BLOCK_SIZE);

    bool got_err = false;

    // Vamos creando muchos files distintos:
    // cada uno truncado a 1 bloque y con un WRITE sobre el bloque 0.
    // Cada WRITE hace copy-on-write y reserva un bloque físico distinto,
    // hasta que el bitmap no tiene más espacio y devuelve FS_ERR_ESPACIO_INSUFICIENTE.
    //
    // Usamos cant_bloques*2 como límite "de seguridad" para evitar loops infinitos.
    for (int i = 0; i < cant_bloques * 2; i++) {
        char nombre_file[64];
        snprintf(nombre_file, sizeof(nombre_file), "LLENO_%02d", i);

        r = fs_crear_file_tag(nombre_file, "BASE", query_id++);
        if (r != FS_OK) {
            printf("[WARN] No se pudo crear %s (rc=%d)\n", nombre_file, r);
            break;
        }

        r = fs_truncar(nombre_file, "BASE", BLOCK_SIZE, query_id++);
        if (r != FS_OK) {
            printf("[WARN] No se pudo truncar %s (rc=%d)\n", nombre_file, r);
            break;
        }

        r = fs_escribir_bloque(nombre_file, "BASE", 0, buf, query_id++);
        if (r == FS_ERR_ESPACIO_INSUFICIENTE) {
            got_err = true;
            assert_eq("WRITE devolvió ESPACIO_INSUFICIENTE al quedarse sin bloques",
                      FS_ERR_ESPACIO_INSUFICIENTE, r);
            break;
        } else if (r != FS_OK) {
            printf("[WARN] WRITE en %s devolvió rc=%d\n", nombre_file, r);
            break;
        }
    }

    free(buf);

    // Verificamos que en algún momento hayamos obtenido el error de espacio insuficiente
    assert_bool("Se alcanzó FS_ERR_ESPACIO_INSUFICIENTE en algún momento", got_err);
}

// ---------- main de pruebas ----------

int main(int argc, char* argv[]) {
    const char* path_cfg;

    if (argc >= 2) {
        path_cfg = argv[1];
    } else {
        // Por defecto, asumir que se ejecuta parado en storage/
        path_cfg = "storage_test.config";
    }

    printf("Usando config: %s\n", path_cfg);

    // Inicializa logger, configs y FS (incluye FRESH_START si está en config)
    inicializar_storage((char*)path_cfg);

    printf("FS_SIZE   = %d\n", FS_SIZE);
    printf("BLOCK_SIZE= %d\n", BLOCK_SIZE);
    printf("PUNTO_MONTAJE = %s\n", punto_montaje);
    printf("\n--- Comienzo de tests del FileSystem ---\n");

    // Orden sugerido de pruebas
    test_create_truncate_rw();
    test_errores_basicos();
    test_tags_y_commit();
    test_tag_errores();
    test_delete_tag_inexistente();
    test_commit_write_truncate_prohibidos();
    test_espacio_insuficiente();   // al final, porque deja el FS sin bloques

    printf("\n--- Fin de tests ---\n");
    printf("Tests OK   : %d\n", tests_ok);
    printf("Tests FAIL : %d\n", tests_fail);

    // Para evitar segmentation fault raros al destruir cosas globales,
    // dejamos que el proceso termine y el SO libere todo.
    // Si algún día querés hacer análisis fino de memoria, podés
    // armar otra versión que llame a fs_destruir() y usar valgrind.

    return (tests_fail == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}