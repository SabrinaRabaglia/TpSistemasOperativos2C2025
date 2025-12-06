// storage/tests/probar_storage.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include <commons/log.h>
#include <commons/config.h>

#include "inicializar_estructuras.h"
#include "filesystem.h"

// Contadores simples de tests
static int tests_ok = 0;
static int tests_fail = 0;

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

static void assert_bool(const char* nombre, int condicion) {
    if (condicion) {
        printf("[OK]   %s\n", nombre);
        tests_ok++;
    } else {
        printf("[FAIL] %s\n", nombre);
        tests_fail++;
    }
}

// Escenario principal: crea file/tag, trunca, escribe, lee, taggea, commitea y borra tag
static void probar_create_truncate_write_read_tag(void) {
    fs_result_t r;

    printf("\n=== Escenario: CREATE / TRUNCATE / WRITE / READ / TAG / COMMIT / DELETE_TAG ===\n");

    // 1) CREATE MATERIAS:BASE
    r = fs_crear_file_tag("MATERIAS", "BASE", 1);
    assert_ok("CREATE MATERIAS:BASE", r);

    // 2) CREATE MATERIAS:BASE de nuevo -> TAG ya existe
    r = fs_crear_file_tag("MATERIAS", "BASE", 2);
    assert_eq("CREATE MATERIAS:BASE (repetido)", FS_ERR_TAG_PREEXISTENTE, r);

    // 3) CREATE MATERIAS:HISTORIA
    r = fs_crear_file_tag("MATERIAS", "HISTORIA", 3);
    assert_ok("CREATE MATERIAS:HISTORIA", r);

    // 4) TRUNCATE MATERIAS:BASE a 3 bloques
    uint32_t tam_3_bloques = BLOCK_SIZE * 3;
    r = fs_truncar("MATERIAS", "BASE", tam_3_bloques, 4);
    assert_ok("TRUNCATE MATERIAS:BASE a 3 bloques", r);

    // 5) TRUNCATE sobrepasando el tamaño total del FS -> FS_ERR_ESPACIO_INSUFICIENTE
    uint32_t tam_fuera = (uint32_t)FS_SIZE * (uint32_t)BLOCK_SIZE + BLOCK_SIZE;
    r = fs_truncar("MATERIAS", "BASE", tam_fuera, 5);
    assert_eq("TRUNCATE superando FS_SIZE*BLOCK_SIZE", FS_ERR_ESPACIO_INSUFICIENTE, r);

    // 6) WRITE bloque lógico 0 con 'A'
    char* buf = malloc(BLOCK_SIZE);
    memset(buf, 'A', BLOCK_SIZE);
    r = fs_escribir_bloque("MATERIAS", "BASE", 0, buf, 6);
    assert_ok("WRITE bloque 0 (A...)", r);

    // 7) WRITE bloque lógico 2 con 'B'
    memset(buf, 'B', BLOCK_SIZE);
    r = fs_escribir_bloque("MATERIAS", "BASE", 2, buf, 7);
    assert_ok("WRITE bloque 2 (B...)", r);

    // 8) WRITE bloque fuera de rango (3) -> FS_ERR_FUERA_DE_RANGO
    r = fs_escribir_bloque("MATERIAS", "BASE", 3, buf, 8);
    assert_eq("WRITE bloque fuera de rango (3)", FS_ERR_FUERA_DE_RANGO, r);

    // 9) READ bloque 0 y verificar que quedó 'A'
    memset(buf, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "BASE", 0, buf, 9);
    if (r == FS_OK && buf[0] == 'A') {
        assert_bool("READ bloque 0 -> datos 'A...'", 1);
    } else {
        printf("[FAIL] READ bloque 0 (rc=%d, primer byte='%c')\n", r, buf[0]);
        tests_fail++;
    }

    // 10) READ bloque 2 y verificar que quedó 'B'
    memset(buf, 0, BLOCK_SIZE);
    r = fs_leer_bloque("MATERIAS", "BASE", 2, buf, 10);
    if (r == FS_OK && buf[0] == 'B') {
        assert_bool("READ bloque 2 -> datos 'B...'", 1);
    } else {
        printf("[FAIL] READ bloque 2 (rc=%d, primer byte='%c')\n", r, buf[0]);
        tests_fail++;
    }

    // 11) READ bloque fuera de rango -> FS_ERR_FUERA_DE_RANGO
    char dummy[16];
    r = fs_leer_bloque("MATERIAS", "BASE", 3, dummy, 11);
    assert_eq("READ bloque fuera de rango (3)", FS_ERR_FUERA_DE_RANGO, r);

    // 12) TAG MATERIAS:BASE -> BACKUP
    r = fs_tag_file("MATERIAS", "BASE", "BACKUP", 12);
    assert_ok("TAG MATERIAS:BASE -> BACKUP", r);

    // 13) COMMIT MATERIAS:BACKUP
    r = fs_commit_tag("MATERIAS", "BACKUP", 13);
    assert_ok("COMMIT MATERIAS:BACKUP", r);

    // 14) DELETE_TAG MATERIAS:BACKUP
    r = fs_delete_tag("MATERIAS", "BACKUP", 14);
    assert_ok("DELETE_TAG MATERIAS:BACKUP", r);

    // 15) DELETE_TAG MATERIAS:BACKUP de nuevo -> FS_ERR_TAG_INEXISTENTE
    r = fs_delete_tag("MATERIAS", "BACKUP", 15);
    assert_eq("DELETE_TAG MATERIAS:BACKUP (inexistente)", FS_ERR_TAG_INEXISTENTE, r);

    free(buf);
}

// Errores básicos de file / tag inexistentes
static void probar_errores_basicos(void) {
    fs_result_t r;
    char buf[16];

    printf("\n=== Escenario: Errores básicos (file/tag inexistentes) ===\n");

    // READ de file inexistente
    r = fs_leer_bloque("INEXISTENTE", "BASE", 0, buf, 20);
    assert_eq("READ file inexistente", FS_ERR_FILE_INEXISTENTE, r);

    // TRUNCATE de tag inexistente
    r = fs_truncar("MATERIAS", "INEXISTENTE", BLOCK_SIZE, 21);
    assert_eq("TRUNCATE tag inexistente", FS_ERR_TAG_INEXISTENTE, r);

    // READ de tag inexistente
    r = fs_leer_bloque("MATERIAS", "INEXISTENTE", 0, buf, 22);
    assert_eq("READ tag inexistente", FS_ERR_TAG_INEXISTENTE, r);
}

int main(int argc, char** argv) {
    const char* cfg_path = (argc > 1) ? argv[1] : "storage_test.config";

    // Inicializa logger, config, superblock y fs_inicializar()
    inicializar_storage((char*)cfg_path);

    printf("== Probando Storage con config %s ==\n", cfg_path);
    printf("FS_SIZE = %d bloques, BLOCK_SIZE = %d bytes\n", FS_SIZE, BLOCK_SIZE);

    probar_create_truncate_write_read_tag();
    probar_errores_basicos();

    printf("\n== Resultado final: %d OK, %d FAIL ==\n", tests_ok, tests_fail);

    // Liberar recursos globales de Storage
    fs_destruir();

    if (logger) {
        log_destroy(logger);
        logger = NULL;
    }
    if (configStorage) {
        config_destroy(configStorage);
        configStorage = NULL;
    }
    if (configSuperBlock) {
        config_destroy(configSuperBlock);
        configSuperBlock = NULL;
    }

    return (tests_fail == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
