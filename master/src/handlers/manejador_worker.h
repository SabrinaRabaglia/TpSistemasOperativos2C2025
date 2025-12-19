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
void planificador_intentar_despachar(void);    // Planificación: intenta despachar una Query si hay Worker libre

// Funciones para obtener info de Workers
int obtener_cantidad_workers(void);            // Devuelve cantidad de Workers conectados (nivel multiprocesamiento)

// Funciones para desalojo (preemption)
int intentar_desalojar_query_menor_prioridad(t_query* query_nueva);  // Retorna 1 si se envió desalojo, 0 si no
int intentar_desalojar_por_aging(void);  // Evalúa si después del aging hay que desalojar. Retorna 1 si se envió desalojo, 0 si no

#endif
