#ifndef STORAGE_CLIENT_H_
#define STORAGE_CLIENT_H_

#include <stdint.h>

int storage_client_connect(const char* host, int port);
int storage_handshake(int fd, uint32_t worker_id, uint32_t* out_block_size);
int storage_get_block_size(int fd, uint32_t* out_bs);

int storage_create(int fd, const char* file_tag);

/* === Operaciones completas con query_id y file/tag separados === */

int storage_truncate(int fd, int query_id, const char* file,
                     const char* tag, uint32_t nuevo_tamanio);

int storage_read_block(int fd, int query_id, const char* file,
                       const char* tag, uint32_t nro_bloque_logico,
                       void* buffer_out, uint32_t block_size);

int storage_write_block(int fd, int query_id, const char* file,
                        const char* tag, uint32_t nro_bloque_logico,
                        const void* buffer_in, uint32_t block_size);

int storage_tag(int fd, int query_id, const char* file,
                const char* tag_origen, const char* tag_destino);

int storage_commit_tag(int fd, int query_id, const char* file,
                       const char* tag);

int storage_delete_tag(int fd, int query_id, const char* file,
                       const char* tag);

#endif