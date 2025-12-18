#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

//#include "protocol.h"
#include <utils/protocol.h>

static uint32_t g_block_size = 0;

int storage_client_connect(const char* host, int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port   = htons((uint16_t)port);

    if (inet_pton(AF_INET, host, &sin.sin_addr) != 1) {
        perror("inet_pton");
        close(fd);
        return -1;
    }

    if (connect(fd, (struct sockaddr*)&sin, sizeof sin) < 0) {
        perror("connect");
        close(fd);
        return -1;
    }

    return fd;
}

/* === Helpers internos para usar el MISMO formato que Storage === */

static int send_frame(int fd, int opcode, const void* payload, int length) {
    if (send(fd, &opcode, sizeof(int), 0) <= 0) return -1;
    if (send(fd, &length, sizeof(int), 0) <= 0) return -1;

    if (length > 0 && payload != NULL) {
        if (send(fd, payload, length, 0) <= 0) return -1;
    }
    return 0;
}

static int recv_int(int fd, int* value) {
    if (recv(fd, value, sizeof(int), MSG_WAITALL) <= 0)
        return -1;
    return 0;
}

static void write_string(char* buffer, int* offset, const char* str) {
    int len = (int)strlen(str);
    memcpy(buffer + *offset, &len, sizeof(int));
    *offset += sizeof(int);

    memcpy(buffer + *offset, str, len);
    *offset += len;
}

int storage_handshake(int fd, uint32_t worker_id, uint32_t* out_block_size) {
    int payload_len = sizeof(uint32_t);
    uint32_t wid = worker_id;

    if (send_frame(fd, OP_STORAGE_HANDSHAKE, &wid, payload_len) != 0)
        return -1;

    int opcode_resp = 0;
    if (recv_int(fd, &opcode_resp) != 0)
        return -1;

    if (opcode_resp != MENSAJE) {
        return -1;
    }

    int size_resp = 0;
    if (recv_int(fd, &size_resp) != 0)
        return -1;

    if (size_resp != sizeof(int)) {
        return -1;
    }

    int bs = 0;
    if (recv_int(fd, &bs) != 0)
        return -1;

    g_block_size = (uint32_t)bs;
    if (out_block_size) {
        *out_block_size = g_block_size;
    }

    return 0;
}

int storage_get_block_size(int fd, uint32_t* out_bs) {
    (void)fd; // no lo usamos, está todo en g_block_size

    if (!out_bs) return -1;
    if (g_block_size == 0) return -1; // aún no hiciste handshake

    *out_bs = g_block_size;
    return 0;
}

int storage_create(int fd, const char* file_tag) {
    if (!file_tag) return -1;

    char* dup = strdup(file_tag);
    if (!dup) return -1;

    char* sep = strchr(dup, ':');
    if (!sep) {
        free(dup);
        return -1; // formato inválido, esperamos "FILE:TAG"
    }

    *sep = '\0';
    const char* file = dup;
    const char* tag  = sep + 1;

    int query_id = 0; // TODO: cuando tengas Query ID real, pásalo por parámetro

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag;        // string tag

    char* payload = malloc(payload_len);
    if (!payload) {
        free(dup);
        return -1;
    }

    int offset = 0;
    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    if (send_frame(fd, OP_STORAGE_CREATE, payload, payload_len) != 0) {
        free(payload);
        free(dup);
        return -1;
    }

    free(payload);
    free(dup);

    // Respuesta: int resultado
    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;     // 0 == FS_OK
}

int storage_truncate(int fd, int query_id, const char* file,
                     const char* tag, uint32_t nuevo_tamanio) {
    if (!file || !tag) return -1;

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag +       // string tag
        sizeof(uint32_t);             // nuevo_tamanio

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    memcpy(payload + offset, &nuevo_tamanio, sizeof(uint32_t));
    offset += sizeof(uint32_t);

    if (send_frame(fd, OP_STORAGE_TRUNCATE, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;   // 0 == FS_OK
}

int storage_read_block(int fd, int query_id, const char* file,
                       const char* tag, uint32_t nro_bloque_logico,
                       void* buffer_out, uint32_t block_size) {
    if (!file || !tag || !buffer_out || block_size == 0) return -1;

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag +       // string tag
        sizeof(uint32_t);             // nro_bloque_logico

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    memcpy(payload + offset, &nro_bloque_logico, sizeof(uint32_t));
    offset += sizeof(uint32_t);

    if (send_frame(fd, OP_STORAGE_READ_BLOCK, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    if (resultado != 0) {
        // FS_NO_OK, no hay bloque que leer
        return resultado;
    }

    // Leer BLOCK_SIZE bytes (el caller nos pasa block_size, que debe matchear BLOCK_SIZE)
    if (recv(fd, buffer_out, block_size, MSG_WAITALL) <= 0)
        return -1;

    return 0;
}

int storage_write_block(int fd, int query_id, const char* file,
                        const char* tag, uint32_t nro_bloque_logico,
                        const void* buffer_in, uint32_t block_size) {
    if (!file || !tag || !buffer_in || block_size == 0) return -1;

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag +       // string tag
        sizeof(uint32_t) +            // nro_bloque_logico
        (int)block_size;              // datos del bloque

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    memcpy(payload + offset, &nro_bloque_logico, sizeof(uint32_t));
    offset += sizeof(uint32_t);

    memcpy(payload + offset, buffer_in, block_size);
    offset += (int)block_size;

    if (send_frame(fd, OP_STORAGE_WRITE_BLOCK, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;
}

int storage_tag(int fd, int query_id, const char* file,
                const char* tag_origen, const char* tag_destino) {
    if (!file || !tag_origen || !tag_destino) return -1;

    int len_file        = (int)strlen(file);
    int len_tag_origen  = (int)strlen(tag_origen);
    int len_tag_destino = (int)strlen(tag_destino);

    int payload_len =
        sizeof(int) +                     // query_id
        sizeof(int) + len_file +          // string file
        sizeof(int) + len_tag_origen +    // string tag_origen
        sizeof(int) + len_tag_destino;    // string tag_destino

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag_origen);
    write_string(payload, &offset, tag_destino);

    if (send_frame(fd, OP_STORAGE_TAG, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;
}

int storage_commit_tag(int fd, int query_id, const char* file,
                       const char* tag) {
    if (!file || !tag) return -1;

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag;        // string tag

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    if (send_frame(fd, OP_STORAGE_COMMIT_TAG, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;
}

int storage_delete_tag(int fd, int query_id, const char* file,
                       const char* tag) {
    if (!file || !tag) return -1;

    int len_file = (int)strlen(file);
    int len_tag  = (int)strlen(tag);

    int payload_len =
        sizeof(int) +                 // query_id
        sizeof(int) + len_file +      // string file
        sizeof(int) + len_tag;        // string tag

    char* payload = malloc(payload_len);
    if (!payload) return -1;

    int offset = 0;

    memcpy(payload + offset, &query_id, sizeof(int));
    offset += sizeof(int);

    write_string(payload, &offset, file);
    write_string(payload, &offset, tag);

    if (send_frame(fd, OP_STORAGE_DELETE_TAG, payload, payload_len) != 0) {
        free(payload);
        return -1;
    }

    free(payload);

    int resultado = 0;
    if (recv_int(fd, &resultado) != 0)
        return -1;

    return resultado;
}
