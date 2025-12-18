#ifndef PROTOCOL_H_
#define PROTOCOL_H_

#include <stdint.h> 
#include <stddef.h>
typedef enum {
    MENSAJE =1,
    PAQUETE =2,
    CREATE_FILE=3,
    TRUNCATE_FILE=4,
    WRITE_FILE=5,
    READ_FILE=6,
    TAG_FILE=7,
    FILE_CONTENT=8,
    READ_RESULT=9,
    EXECUTE_QUERY=10,
    COMMIT_FILE=11,
    FLUSH_FILE=12,
    DELETE_FILE=13,
    QUERY_OK=14,
    QUERY_FINISHED=15,

    OP_STORAGE_HANDSHAKE =16,
    OP_STORAGE_CREATE    =17,
    OP_STORAGE_TRUNCATE  =18,
    OP_STORAGE_READ_BLOCK=19,
    OP_STORAGE_WRITE_BLOCK=20,
    OP_STORAGE_TAG        =21,
    OP_STORAGE_COMMIT_TAG =22,
    OP_STORAGE_DELETE_TAG=23,

    // Operaciones de desalojo (preemption)
    PREEMPT_QUERY=24,        // Master -> Worker: ordena detener ejecución
    PREEMPT_RESPONSE=25      // Worker -> Master: devuelve PC actual
} op_code;


//si funciona lloro
int proto_send_frame(int fd, uint32_t opcode, const void* payload, uint32_t length);
int proto_recv_frame(int fd, uint32_t* opcode, void** payload, uint32_t* length);
int proto_send_u32(int fd, uint32_t opcode, uint32_t value);
int proto_recv_u32_payload(int fd, uint32_t* value_out);

#endif /* PROTOCOL_H_ */
