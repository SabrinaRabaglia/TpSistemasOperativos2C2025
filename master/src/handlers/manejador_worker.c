#include "manejador_worker.h"
#include "../state/estado_master.h"
#include "../core/master.h"
#include "utils/serverUtils.h"
#include "utils/clientUtils.h"
#include <commons/collections/list.h>
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>

static t_list *WORKERS = NULL;
static pthread_mutex_t MUTEX_WORKER = PTHREAD_MUTEX_INITIALIZER;

// Prototipos de funciones estáticas
static int _enviar_asignacion_al_worker(t_worker* w, t_query* q);

static t_worker* _buscar_worker_por_socket(int socket_worker);
static void _quitar_query_de_exec(t_query* q);

static void _inicializar_lista_workers(void)
{
    static int inited = 0;
    if (!inited)
    {
        WORKERS = list_create();
        inited = 1;
    }
}

static t_worker* _buscar_worker_por_socket(int socket_worker)
{
    t_worker* found = NULL;
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++) {
        t_worker* w = list_get(WORKERS, i);
        if (w && w->socket_worker == socket_worker) {
            found = w;
            break;
        }
    }
    pthread_mutex_unlock(&MUTEX_WORKER);
    return found;
}

static void _quitar_query_de_exec(t_query* q)
{
    if (!q) return;

    pthread_mutex_lock(&MUTEX_READY);
    for (int i = 0; i < list_size(LISTA_EXEC); i++) {
        if (list_get(LISTA_EXEC, i) == q) {
            list_remove(LISTA_EXEC, i);
            break;
        }
    }
    pthread_mutex_unlock(&MUTEX_READY);
}

void registrar_worker(int socket_worker)
{
    _inicializar_lista_workers();

    t_worker *w = malloc(sizeof(t_worker));
    w->socket_worker = socket_worker;
    w->ocupado = 0;
    w->worker_id = -1;
    w->query_actual = NULL;

    pthread_mutex_lock(&MUTEX_WORKER);
    list_add(WORKERS, w);
    int cant = list_size(WORKERS);
    pthread_mutex_unlock(&MUTEX_WORKER);

    if (logger)
        log_info(logger, "## Se conecta un Worker (socket=%d) - Cantidad total de Workers: %d", socket_worker, cant);
}

void remover_worker(int socket_worker)
{
    t_query* q_en_ejecucion = NULL;
    int worker_id = -1;

    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++)
    {
        t_worker *w = list_get(WORKERS, i);
        if (w && w->socket_worker == socket_worker)
        {
            // si estaba ejecutando una query, la capturamos
            q_en_ejecucion = w->query_actual;
            worker_id = w->worker_id;

            list_remove(WORKERS, i);
            free(w);
            break;
        }
    }
    int cant = list_size(WORKERS);
    pthread_mutex_unlock(&MUTEX_WORKER);

    if (logger)
        log_info(logger, "## Se desconecta el Worker %d (socket=%d) - Cantidad total de Workers: %d",
                 worker_id, socket_worker, cant);

    // Si el worker se fue con una query en ejecución, la finalizamos (para no dejarla colgada)
    if (q_en_ejecucion) {
        log_error(logger, "## Se desconecta el Worker %d - Se finaliza la Query %d por desconexión",
                  worker_id, q_en_ejecucion->query_id);

        _quitar_query_de_exec(q_en_ejecucion);

        int socket_qc = q_en_ejecucion->socket_query_control;
        int query_id = q_en_ejecucion->query_id;

        // Notificación mínima (tu QC hoy entiende "QUERY_FINISHED")
        if (socket_qc != -1) {
            enviar_mensaje("QUERY_FINISHED", socket_qc);
            log_info(logger, "## Notificado Query Control (socket=%d) de finalización de Query %d (por desconexión de Worker)",
                     socket_qc, query_id);
        }

        if (q_en_ejecucion->path_query) free(q_en_ejecucion->path_query);
        free(q_en_ejecucion);
    }

    close(socket_worker);
}

int obtener_cantidad_workers(void)
{
    _inicializar_lista_workers();
    pthread_mutex_lock(&MUTEX_WORKER);
    int cant = list_size(WORKERS);
    pthread_mutex_unlock(&MUTEX_WORKER);
    return cant;
}

// Busca un Worker ocupado con una query de menor prioridad que la nueva.
// Si encuentra, envía PREEMPT_QUERY para desalojar.
// Retorna 1 si se envió desalojo, 0 si no.
int intentar_desalojar_query_menor_prioridad(t_query* query_nueva)
{
    if (!query_nueva) return 0;
    
    // Solo desalojamos si el algoritmo es por prioridad
    if (ALGORITMO_ACTUAL != ALGO_PRIORIDAD) return 0;
    
    t_worker* worker_a_desalojar = NULL;
    t_query* query_a_desalojar = NULL;
    
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++) {
        t_worker* w = list_get(WORKERS, i);
        if (w && w->ocupado && w->query_actual) {
            // Menor número = mayor prioridad
            // Si la query nueva tiene mayor prioridad (menor número) que la actual
            if (query_nueva->prioridad < w->query_actual->prioridad) {
                // Encontramos candidato a desalojar
                if (!worker_a_desalojar || w->query_actual->prioridad > query_a_desalojar->prioridad) {
                    worker_a_desalojar = w;
                    query_a_desalojar = w->query_actual;
                }
            }
        }
    }
    pthread_mutex_unlock(&MUTEX_WORKER);
    
    if (worker_a_desalojar && query_a_desalojar) {
        log_info(logger, "## Desalojando Query %d (prioridad %d) del Worker %d por Query %d (prioridad %d)",
                 query_a_desalojar->query_id, query_a_desalojar->prioridad,
                 worker_a_desalojar->worker_id,
                 query_nueva->query_id, query_nueva->prioridad);
        
        // Enviar señal de PREEMPT al Worker
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = PREEMPT_QUERY;
        enviar_paquete(paquete, worker_a_desalojar->socket_worker);
        eliminar_paquete(paquete);
        
        return 1;
    }
    
    return 0;
}

// Evalúa si después del aging alguna query en READY tiene mayor prioridad que alguna en ejecución.
// Si encuentra, intenta desalojar la query de menor prioridad en ejecución.
// Retorna 1 si se envió desalojo, 0 si no.
int intentar_desalojar_por_aging(void)
{
    // Solo desalojamos si el algoritmo es por prioridad
    if (ALGORITMO_ACTUAL != ALGO_PRIORIDAD) return 0;
    
    // Obtener la query de mayor prioridad en READY (sin quitarla)
    t_query* query_ready_top = NULL;
    pthread_mutex_lock(&MUTEX_READY);
    if (list_size(COLA_READY) > 0) {
        query_ready_top = list_get(COLA_READY, 0);
    }
    pthread_mutex_unlock(&MUTEX_READY);
    
    if (!query_ready_top) return 0;
    
    // Buscar el worker con la query de menor prioridad (mayor número) en ejecución
    t_worker* worker_a_desalojar = NULL;
    t_query* query_a_desalojar = NULL;
    
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++) {
        t_worker* w = list_get(WORKERS, i);
        if (w && w->ocupado && w->query_actual) {
            // Si la query en READY tiene mayor prioridad (menor número) que la actual en ejecución
            if (query_ready_top->prioridad < w->query_actual->prioridad) {
                // Encontramos candidato a desalojar (el de menor prioridad)
                if (!worker_a_desalojar || w->query_actual->prioridad > query_a_desalojar->prioridad) {
                    worker_a_desalojar = w;
                    query_a_desalojar = w->query_actual;
                }
            }
        }
    }
    pthread_mutex_unlock(&MUTEX_WORKER);
    
    if (worker_a_desalojar && query_a_desalojar) {
        log_info(logger, "## AGING: Desalojando Query %d (prioridad %d) del Worker %d por Query %d en READY (prioridad %d)",
                 query_a_desalojar->query_id, query_a_desalojar->prioridad,
                 worker_a_desalojar->worker_id,
                 query_ready_top->query_id, query_ready_top->prioridad);
        
        // Enviar señal de PREEMPT al Worker
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = PREEMPT_QUERY;
        enviar_paquete(paquete, worker_a_desalojar->socket_worker);
        eliminar_paquete(paquete);
        
        return 1;
    }
    
    return 0;
}

static t_worker *_tomar_worker_libre(void)
{
    t_worker *freew = NULL;
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++)
    {
        t_worker *w = list_get(WORKERS, i);
        if (w && !w->ocupado)
        {
            freew = w;
            break;
        }
    }
    if (freew)
        freew->ocupado = 1; // lo marcamos ocupado al asignar
    pthread_mutex_unlock(&MUTEX_WORKER);
    return freew;
}

void planificador_intentar_despachar(void)
{
    log_warning(logger, ">>> DEBUG: Entrando a planificador_intentar_despachar");

    // Tomamos una query READY y un worker libre; si cualquiera falta, no hacemos nada.
    t_query *q = obtener_proxima_query_ready();
    if (!q){
        log_warning(logger, ">>> DEBUG: No hay queries en READY. Cancelando despacho.");
        return;
    }

    log_warning(logger, ">>> DEBUG: Se tomó la Query ID %d (PC: %d). Buscando Worker libre...", q->query_id, q->pc);

    t_worker *w = _tomar_worker_libre();
    if (!w)
    {
        log_warning(logger, ">>> DEBUG: No se encontró Worker LIBRE. Devolviendo Query %d a READY.", q->query_id);

        // Quitar de LISTA_EXEC antes de reencolar
        _quitar_query_de_exec(q);
        q->estado = QUERY_READY;
        encolar_en_ready(q);  // Reencolar respetando el algoritmo de planificación
        return;
    }

    // *** CLAVE: asociar la query a ESTE worker ***
    pthread_mutex_lock(&MUTEX_WORKER);
    w->query_actual = q;
    pthread_mutex_unlock(&MUTEX_WORKER);

    log_info(logger, "## Se envía la Query %d al Worker %d (socket=%d) (PC=%d)",
             q->query_id, w->worker_id, w->socket_worker, q->pc);

    int rc = _enviar_asignacion_al_worker(w, q);
    if (rc < 0)
    {
        log_error(logger, "Error enviando Query %d al Worker %d (socket=%d).",
                  q->query_id, w->worker_id, w->socket_worker);

        // limpiamos asociación
        pthread_mutex_lock(&MUTEX_WORKER);
        w->ocupado = 0;
        w->query_actual = NULL;
        pthread_mutex_unlock(&MUTEX_WORKER);

        // devolvemos la query
        q->estado = QUERY_READY;
        if (q->pc > 1) q->pc--; // si ya se incrementó
        _quitar_query_de_exec(q);
        encolar_en_ready(q);  // Reencolar respetando el algoritmo de planificación
        return;
    }

    log_warning(logger, ">>> DEBUG: Despacho EXITOSO. Query %d enviada a Worker %d", q->query_id, w->worker_id);
}

void manejar_worker(int socket_worker)
{
    registrar_worker(socket_worker);

    // --- Handshake: leer ID del Worker (int o string) ---
    int cod_op_handshake = recibir_operacion(socket_worker);
    if (cod_op_handshake == -1) {
        remover_worker(socket_worker);
        return;
    }

    int size = 0;
    void* buffer = recibir_buffer(&size, socket_worker);
    int id_worker = -1;

    if (buffer && size == (int)sizeof(int)) {
        memcpy(&id_worker, buffer, sizeof(int));
    } else if (buffer && size > 0) {
        // por si mandan un string
        id_worker = atoi((char*)buffer);
    }

    free(buffer);

    // guardamos el ID en la estructura
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++) {
        t_worker* w = list_get(WORKERS, i);
        if (w && w->socket_worker == socket_worker) {
            w->worker_id = id_worker;
            break;
        }
    }
    int cant = list_size(WORKERS);
    pthread_mutex_unlock(&MUTEX_WORKER);

    log_info(logger, "## Se conecta el Worker %d - Cantidad total de Workers: %d", id_worker, cant);
    // ----------------------------------------------------

    // Tras registrar, intentamos despachar
    planificador_intentar_despachar();

    while (1)
    {
        int cod_op = recibir_operacion(socket_worker);

        if (cod_op <= 0) {
            remover_worker(socket_worker);
            planificador_intentar_despachar();
            break;
        }

        switch (cod_op) {

            case QUERY_OK: {
                int size_ok;
                recv(socket_worker, &size_ok, sizeof(int), MSG_WAITALL);
                if (size_ok > 0) {
                    void* basura = malloc(size_ok);
                    recv(socket_worker, basura, size_ok, MSG_WAITALL);
                    free(basura);
                }

                // obtener el worker y su query asociada
                t_worker* w = _buscar_worker_por_socket(socket_worker);
                if (!w) {
                    log_warning(logger, "QUERY_OK de worker desconocido (socket=%d)", socket_worker);
                    planificador_intentar_despachar();
                    break;
                }

                t_query* q = NULL;
                pthread_mutex_lock(&MUTEX_WORKER);
                q = w->query_actual;
                pthread_mutex_unlock(&MUTEX_WORKER);

                log_info(logger, "## Worker %d (socket=%d) completó instrucción PC=%d", w->worker_id, socket_worker, q ? q->pc : -1);

                if (!q) {
                    log_warning(logger, "QUERY_OK recibido pero el worker %d no tenía query_actual asociada", w->worker_id);
                    pthread_mutex_lock(&MUTEX_WORKER);
                    w->ocupado = 0;
                    pthread_mutex_unlock(&MUTEX_WORKER);
                    planificador_intentar_despachar();
                    break;
                }

                // Incrementar el PC para la próxima instrucción
                incrementar_pc_query(q);

                // El Worker ejecutó una instrucción exitosamente.
                // Enviamos la siguiente instrucción al MISMO Worker (ejecución secuencial).
                log_info(logger, "## Enviando siguiente instrucción de Query %d al Worker %d (PC=%d)",
                         q->query_id, w->worker_id, q->pc);

                int rc = _enviar_asignacion_al_worker(w, q);
                if (rc < 0) {
                    log_error(logger, "Error enviando siguiente instrucción de Query %d al Worker %d.",
                              q->query_id, w->worker_id);

                    // Liberamos el worker y re-encolamos la query
                    pthread_mutex_lock(&MUTEX_WORKER);
                    w->ocupado = 0;
                    w->query_actual = NULL;
                    pthread_mutex_unlock(&MUTEX_WORKER);

                    _quitar_query_de_exec(q);
                    pthread_mutex_lock(&MUTEX_READY);
                    q->estado = QUERY_READY;
                    list_add(COLA_READY, q);
                    pthread_mutex_unlock(&MUTEX_READY);

                    planificador_intentar_despachar();
                }
                break;
            }

            case QUERY_FINISHED: {
                int size_fin;
                recv(socket_worker, &size_fin, sizeof(int), MSG_WAITALL);
                if (size_fin > 0) {
                    void* basura = malloc(size_fin);
                    recv(socket_worker, basura, size_fin, MSG_WAITALL);
                    free(basura);
                }

                t_worker* w = _buscar_worker_por_socket(socket_worker);
                if (!w) {
                    log_warning(logger, "QUERY_FINISHED de worker desconocido (socket=%d)", socket_worker);
                    planificador_intentar_despachar();
                    break;
                }

                t_query* q = NULL;
                pthread_mutex_lock(&MUTEX_WORKER);
                q = w->query_actual;
                w->ocupado = 0;
                w->query_actual = NULL;
                pthread_mutex_unlock(&MUTEX_WORKER);

                log_info(logger, "## Se terminó la Query en el Worker %d (socket=%d)", w->worker_id, socket_worker);

                if (!q) {
                    log_warning(logger, "QUERY_FINISHED recibido pero el worker %d no tenía query_actual asociada", w->worker_id);
                    planificador_intentar_despachar();
                    break;
                }

                // sacarla de EXEC y liberar
                _quitar_query_de_exec(q);

                int socket_qc = q->socket_query_control;
                int query_id = q->query_id;

                // Notificar al Query Control
                if (socket_qc != -1) {
                    enviar_mensaje("QUERY_FINISHED", socket_qc);
                    log_info(logger, "## Notificado Query Control (socket=%d) de finalización de Query %d (Worker %d)",
                             socket_qc, query_id, w->worker_id);
                } else {
                    log_warning(logger, "No se encontró socket de Query Control para Query %d", query_id);
                }

                if (q->path_query) free(q->path_query);
                free(q);

                planificador_intentar_despachar();
                break;
            }

            case READ_RESULT: {
                int size_rr;
                void* buffer_rr = recibir_buffer(&size_rr, socket_worker);

                t_worker* w = _buscar_worker_por_socket(socket_worker);
                if (!w) {
                    log_warning(logger, "READ_RESULT de worker desconocido (socket=%d). Se descarta.", socket_worker);
                    free(buffer_rr);
                    break;
                }

                // IMPORTANTE: reenviar al QC de la query de ESTE worker
                t_query* q = NULL;
                pthread_mutex_lock(&MUTEX_WORKER);
                q = w->query_actual;
                pthread_mutex_unlock(&MUTEX_WORKER);

                if (!q) {
                    log_warning(logger, "READ_RESULT pero worker %d no tiene query_actual. Se descarta.", w->worker_id);
                    free(buffer_rr);
                    break;
                }

                log_info(logger, "## Se envía un mensaje de lectura de la Query %d en el Worker %d al Query Control",
                         q->query_id, w->worker_id);

                t_paquete* paquete = malloc(sizeof(t_paquete));
                paquete->codigo_operacion = READ_RESULT;
                paquete->buffer = malloc(sizeof(t_buffer));
                paquete->buffer->size = size_rr;
                paquete->buffer->stream = buffer_rr; // ownership

                enviar_paquete(paquete, q->socket_query_control);
                eliminar_paquete(paquete);

                break;
            }

            case PREEMPT_RESPONSE: {
                // El Worker fue desalojado y devuelve el PC actual
                int size_preempt;
                void* buffer_preempt = recibir_buffer(&size_preempt, socket_worker);
                
                int pc_actual = 0;
                if (buffer_preempt && size_preempt >= (int)sizeof(int)) {
                    // Leer el tamaño del int (protocolo incluye tamaño)
                    int desplazamiento = 0;
                    int size_pc;
                    memcpy(&size_pc, buffer_preempt + desplazamiento, sizeof(int));
                    desplazamiento += sizeof(int);
                    memcpy(&pc_actual, buffer_preempt + desplazamiento, sizeof(int));
                }
                free(buffer_preempt);

                t_worker* w = _buscar_worker_por_socket(socket_worker);
                if (!w) {
                    log_warning(logger, "PREEMPT_RESPONSE de worker desconocido (socket=%d)", socket_worker);
                    planificador_intentar_despachar();
                    break;
                }

                t_query* q = NULL;
                pthread_mutex_lock(&MUTEX_WORKER);
                q = w->query_actual;
                w->ocupado = 0;
                w->query_actual = NULL;
                pthread_mutex_unlock(&MUTEX_WORKER);

                if (!q) {
                    log_warning(logger, "PREEMPT_RESPONSE pero worker %d no tenía query_actual", w->worker_id);
                    planificador_intentar_despachar();
                    break;
                }

                // Actualizar el PC de la query con el valor devuelto por el Worker
                q->pc = pc_actual;

                log_info(logger, "## Se desaloja la Query %d (prioridad %d) del Worker %d. PC guardado: %d. Motivo: PRIORIDAD",
                         q->query_id, q->prioridad, w->worker_id, q->pc);

                // Quitar de EXEC y volver a encolar en READY
                _quitar_query_de_exec(q);
                
                pthread_mutex_lock(&MUTEX_READY);
                q->estado = QUERY_READY;
                pthread_mutex_unlock(&MUTEX_READY);
                
                // Reencolar según algoritmo (respetando prioridades)
                encolar_en_ready(q);

                // Intentar despachar (la query de mayor prioridad debería salir primero)
                planificador_intentar_despachar();
                break;
            }

            default:
                log_warning(logger, "Operación desconocida del Worker (socket=%d): %d", socket_worker, cod_op);
                break;
        }
    }
}

// ==================== FUNCIONES ESTÁTICAS ====================

static int _enviar_asignacion_al_worker(t_worker* w, t_query* q) {
    if (!w || !q) return -1;

    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = EXECUTE_QUERY;

    // Enviamos: path_query (string) + PC (int)
    agregar_a_paquete(paquete, q->path_query, strlen(q->path_query) + 1);
    agregar_a_paquete(paquete, &(q->pc), sizeof(int));

    enviar_paquete(paquete, w->socket_worker);
    eliminar_paquete(paquete);

    log_info(logger, "## Enviada Query %d al Worker %d (socket=%d) en PC=%d",
             q->query_id, w->worker_id, w->socket_worker, q->pc);

    // NOTA: El PC se incrementa en el handler de QUERY_OK, no aquí.
    // Esto permite que si hay error, el PC no se haya modificado.

    return 0;
}