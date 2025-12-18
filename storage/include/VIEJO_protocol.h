#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

/*typedef enum {
    MENSAJE = 1,
    PAQUETE = 2,

    OP_STORAGE_HANDSHAKE = 10,
    OP_STORAGE_CREATE    = 11,
    OP_STORAGE_TRUNCATE  = 12,
    OP_STORAGE_READ_BLOCK  = 13,
    OP_STORAGE_WRITE_BLOCK = 14,
    OP_STORAGE_TAG          = 15,
    OP_STORAGE_COMMIT_TAG   = 16,
    OP_STORAGE_DELETE_TAG   = 17
} op_code;*/

// PROTOTIPOS de protocol.c
int proto_send_frame(int fd, uint32_t opcode, const void* payload, uint32_t length);
int proto_recv_frame(int fd, uint32_t* opcode, void** payload, uint32_t* length);
int proto_send_u32(int fd, uint32_t opcode, uint32_t value);
int proto_recv_u32_payload(int fd, uint32_t* value_out);

#endif // PROTOCOL_H
