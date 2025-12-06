/*#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "protocol.h"   // MENSAJE, OP_STORAGE_CREATE, etc.

static uint32_t g_block_size = 64;   // lo pisamos con argv[3]

// ================== helpers de red ==================

static bool send_all(int fd, const void* buf, size_t len) {
    const char* p = buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) {
            if (errno == EINTR) continue;
            perror("send");
            return false;
        }
        p   += n;
        len -= (size_t)n;
    }
    return true;
}

static bool recv_all(int fd, void* buf, size_t len) {
    char* p = buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) {
            if (errno == EINTR) continue;
            if (n == 0) {
                fprintf(stderr, "[ERROR] Conexion cerrada por el servidor\n");
            } else {
                perror("recv");
            }
            return false;
        }
        p   += n;
        len -= (size_t)n;
    }
    return true;
}

// envía: [int opcode][int size][payload], igual que serializar_paquete()
static bool send_op_with_buffer(int fd, int opcode, const void* payload, int size) {
    if (!send_all(fd, &opcode, sizeof(int))) return false;
    if (!send_all(fd, &size,   sizeof(int))) return false;
    if (size > 0 && !send_all(fd, payload, (size_t)size)) return false;
    return true;
}

// ================== operaciones Storage ==================

// CREATE: payload = [int query_id][string file][string tag]
//  string = [int len][bytes]
static int storage_create(int fd, int query_id, const char* file, const char* tag) {
    // armamos el payload tal como lo espera atender_worker
    int file_len = (int)strlen(file);
    int tag_len  = (int)strlen(tag);

    int size = sizeof(int)                  // query_id
             + sizeof(int) + file_len       // len + file
             + sizeof(int) + tag_len;       // len + tag

    void* buf = malloc((size_t)size);
    int offset = 0;

    memcpy(buf + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    memcpy(buf + offset, &file_len, sizeof(int));
    offset += sizeof(int);
    memcpy(buf + offset, file, file_len);
    offset += file_len;

    memcpy(buf + offset, &tag_len, sizeof(int));
    offset += sizeof(int);
    memcpy(buf + offset, tag, tag_len);
    offset += tag_len;

    // enviamos todo
    if (!send_op_with_buffer(fd, OP_STORAGE_CREATE, buf, size)) {
        fprintf(stderr, "[ERROR] fallo al enviar CREATE\n");
        free(buf);
        return -1;
    }
    free(buf);

    // Storage responde un int resultado
    int resultado = 0;
    if (!recv_all(fd, &resultado, sizeof(int))) {
        fprintf(stderr, "[ERROR] fallo al recibir resultado de CREATE\n");
        return -1;
    }
    return resultado;
}

// ================== main ==================

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "Uso: %s <IP> <PUERTO> <BLOCK_SIZE>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char* ip    = argv[1];
    uint16_t    puerto = (uint16_t)atoi(argv[2]);
    g_block_size      = (uint32_t)atoi(argv[3]);

    // crear socket y conectar
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(puerto);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) <= 0) {
        perror("inet_pton");
        close(fd);
        return EXIT_FAILURE;
    }

    if (connect(fd, (struct sockaddr*)&addr, sizeof addr) < 0) {
        perror("connect");
        close(fd);
        return EXIT_FAILURE;
    }

    printf("[INFO] Conectado a Storage en %s:%u\n", ip, (unsigned)puerto);
    printf("[INFO] Usando BLOCK_SIZE = %u\n", g_block_size);

    // ======= TEST CREATE =======
    printf("[TEST] CREATE clientes:BASE\n");
    int res = storage_create(fd, 1, "clientes", "BASE");
    printf("  resultado CREATE = %d\n", res);

    close(fd);
    return EXIT_SUCCESS;
}
*/