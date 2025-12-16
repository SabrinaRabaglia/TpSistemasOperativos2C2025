#ifndef MANEJADOR_WORKER_H
#define MANEJADOR_WORKER_H

#include "../state/estado_master.h"

typedef struct {
    int socket_worker;
    int ocupado;
    int worker_id;
    t_query* query_actual;

    bool desalojo_pendiente;
    int reemplazo_query_id;
    int reemplazo_prioridad;
} t_worker;

// Inicialización y registro de Worker
void manejar_worker(int socket_worker);
void registrar_worker(int socket_worker);
void remover_worker(int socket_worker);
void planificador_intentar_despachar(void);    // Planificación FIFO: intenta despachar una Query si hay Worker libre

#endif
