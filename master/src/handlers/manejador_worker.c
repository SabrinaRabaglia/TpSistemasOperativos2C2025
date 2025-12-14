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

static t_list *WORKERS = NULL;
static pthread_mutex_t MUTEX_WORKER = PTHREAD_MUTEX_INITIALIZER;

// Prototipos de funciones estáticas
static int _enviar_asignacion_al_worker(t_worker* w, t_query* q);
static void _liberar_worker_y_reencolar_query(t_worker* w, t_query* q);

static t_query* _obtener_primera_query_en_exec(void)
{
    t_query* found = NULL;
    pthread_mutex_lock(&MUTEX_READY);
    for (int i = 0; i < list_size(LISTA_EXEC); i++) {
        t_query* q = list_get(LISTA_EXEC, i);
        if (q && q->estado == QUERY_EXEC) { found = q; break; }
    }
    pthread_mutex_unlock(&MUTEX_READY);
    return found;
}

static void _inicializar_lista_workers(void)
{
    static int inited = 0;
    if (!inited)
    {
        WORKERS = list_create();
        inited = 1;
    }
}

void registrar_worker(int socket_worker)
{
    _inicializar_lista_workers();
    t_worker *w = malloc(sizeof(t_worker));
    w->socket_worker = socket_worker;
    w->ocupado = 0;

    pthread_mutex_lock(&MUTEX_WORKER);
    list_add(WORKERS, w);
    pthread_mutex_unlock(&MUTEX_WORKER);

    if (logger)
        log_info(logger, "## Se conecta un Worker (socket=%d)", socket_worker);
}

void remover_worker(int socket_worker)
{
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++)
    {
        t_worker *w = list_get(WORKERS, i);
        if (w->socket_worker == socket_worker)
        {
            list_remove(WORKERS, i);
            free(w);
            break;
        }
    }
    pthread_mutex_unlock(&MUTEX_WORKER);

    if (logger)
        log_info(logger, "## Se desconecta un Worker (socket=%d)", socket_worker);
    close(socket_worker);
}

static t_worker *_tomar_worker_libre(void)
{
    t_worker *freew = NULL;
    pthread_mutex_lock(&MUTEX_WORKER);
    for (int i = 0; i < list_size(WORKERS); i++)
    {
        t_worker *w = list_get(WORKERS, i);
        if (!w->ocupado)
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
        // No había worker libre → devolvemos la query a READY
        pthread_mutex_lock(&MUTEX_READY);
        q->estado = QUERY_READY;
        list_add(COLA_READY, q);
        pthread_mutex_unlock(&MUTEX_READY);
        return;
    }

    log_info(logger, "## Se asigna la Query %d (path=%s, prio=%d, PC=%d) al Worker (socket=%d)",
             q->query_id, q->path_query, q->prioridad, q->pc, w->socket_worker);

    int rc = _enviar_asignacion_al_worker(w, q);
    if (rc < 0)
    {
        // Falló envío → liberamos worker y finalizamos la query con error (o la devolvemos a READY)
        log_error(logger, "Error enviando Query %d al Worker %d. Se reintenta o se finaliza con error.",
                  q->query_id, w->socket_worker);

        // Devolvemos la query a READY para no perderla (comportamiento simple)
        pthread_mutex_lock(&MUTEX_READY);
        q->estado = QUERY_READY;
        // Decrementar el PC porque no se ejecutó
        if (q->pc > 1) q->pc--;
        // Sacamos de EXEC si se agregó
        for (int i = 0; i < list_size(LISTA_EXEC); i++)
        {
            if (list_get(LISTA_EXEC, i) == q)
            {
                list_remove(LISTA_EXEC, i);
                break;
            }
        }
        list_add(COLA_READY, q);
        pthread_mutex_unlock(&MUTEX_READY);

        // Marcar worker libre
        pthread_mutex_lock(&MUTEX_WORKER);
        w->ocupado = 0;
        pthread_mutex_unlock(&MUTEX_WORKER);
        return;
    }
    log_warning(logger, ">>> DEBUG: Despacho EXITOSO. Query %d enviada a Worker %d", q->query_id, w->socket_worker);
    // Envío OK: la query queda en EXEC (ya movida) y el worker queda ocupado.
    // Cuando el Worker envíe QUERY_OK, volveremos a despacharla con el PC incrementado
}


void manejar_worker(int socket_worker)
{
    registrar_worker(socket_worker);

    // --- FIX 1: LIMPIEZA DE HANDSHAKE (ID del Worker) ---
    // Consumimos el primer mensaje (ID) para limpiar el socket antes del bucle
    int cod_op_handshake = recibir_operacion(socket_worker);
    if (cod_op_handshake != -1) {
        int size;
        void* buffer = recibir_buffer(&size, socket_worker);
        free(buffer);
        log_info(logger, "## Handshake inicial completado y limpiado (socket=%d)", socket_worker);
    } else {
        remover_worker(socket_worker);
        return;
    }
    // ----------------------------------------------------

    // Tras registrar, intentamos despachar
    planificador_intentar_despachar();

    // Escuchamos las respuestas del worker
    while (1)
    {
        int cod_op = recibir_operacion(socket_worker);
        
        if (cod_op <= 0) {
            // Worker desconectado
            remover_worker(socket_worker);
            planificador_intentar_despachar();
            break;
        }

        switch (cod_op) {
            case QUERY_OK: {
                /*
                // --- FIX 2: CONSUMIR EL RESTO DEL PAQUETE ---
                // Aunque no traiga datos útiles, hay que leer el tamaño (0) del socket
                int size;
                void* buffer = recibir_buffer(&size, socket_worker);
                free(buffer); 
                // --------------------------------------------

                log_info(logger, "## Worker (socket=%d) completó una instrucción", socket_worker);
                */
                int size;
                recv(socket_worker, &size, sizeof(int), MSG_WAITALL);

                // Si por casualidad el Worker mandó algo extra (size > 0), lo consumimos para limpiar
                if (size > 0) {
                    void* buffer_basura = malloc(size);
                    recv(socket_worker, buffer_basura, size, MSG_WAITALL);
                    free(buffer_basura);
                }
                // ---------------------------

                log_info(logger, "## Worker (socket=%d) completó una instrucción", socket_worker);
                
                
                t_worker* worker_actual = NULL;
                pthread_mutex_lock(&MUTEX_WORKER);
                for (int i = 0; i < list_size(WORKERS); i++) {
                    t_worker* w = list_get(WORKERS, i);
                    if (w->socket_worker == socket_worker) {
                        w->ocupado = 0;
                        worker_actual = w;
                        break;
                    }
                }
                pthread_mutex_unlock(&MUTEX_WORKER);
                
                pthread_mutex_lock(&MUTEX_READY);
                if (list_size(LISTA_EXEC) > 0) {
                    for (int i = 0; i < list_size(LISTA_EXEC); i++) {
                        t_query* q = list_get(LISTA_EXEC, i);
                        if (q && q->estado == QUERY_EXEC) {
                            list_remove(LISTA_EXEC, i);
                            q->estado = QUERY_READY;
                            list_add(COLA_READY, q);
                            log_info(logger, "## Query %d vuelve a READY para ejecutar PC=%d", q->query_id, q->pc);
                            break;
                        }
                    }
                }
                pthread_mutex_unlock(&MUTEX_READY);
                
                planificador_intentar_despachar();
                break;
            }
            
            case QUERY_FINISHED: {
                int size;
                recv(socket_worker, &size, sizeof(int), MSG_WAITALL);
                if (size > 0) {
                    void* basura = malloc(size);
                    recv(socket_worker, basura, size, MSG_WAITALL);
                    free(basura);
                }

                log_info(logger, "## Worker (socket=%d) finalizó una query", socket_worker);

                int socket_qc = -1;
                int query_id = -1;

                // Buscar query en EXEC y marcar como EXIT
                pthread_mutex_lock(&MUTEX_READY);
                for (int i = 0; i < list_size(LISTA_EXEC); i++) {
                    t_query* q = list_get(LISTA_EXEC, i);
                    if (q && q->estado == QUERY_EXEC) {
                        q->estado = QUERY_EXIT;
                        socket_qc = q->socket_query_control;
                        query_id = q->query_id;
                        log_info(logger, "## Query %d finalizada exitosamente (PC final=%d)", q->query_id, q->pc);

                        list_remove(LISTA_EXEC, i);
                        if(q->path_query) free(q->path_query);
                        free(q);
                        break;
                    }
                }
                pthread_mutex_unlock(&MUTEX_READY);

                // Notificar al Query Control
                if (socket_qc != -1) {
                    enviar_mensaje("QUERY_FINISHED", socket_qc);
                    log_info(logger, "## Notificado Query Control (socket=%d) de finalización de Query %d", socket_qc, query_id);
                } else {
                    log_warning(logger, "No se encontró Query en EXEC para notificar a QC");
                }

                // Liberar worker
                pthread_mutex_lock(&MUTEX_WORKER);
                for (int i = 0; i < list_size(WORKERS); i++) {
                    t_worker* w = list_get(WORKERS, i);
                    if (w->socket_worker == socket_worker) {
                        w->ocupado = 0;
                        break;
                    }
                }
                pthread_mutex_unlock(&MUTEX_WORKER);

                planificador_intentar_despachar();
                break;
            }
            
            case READ_RESULT: {
                int size;
                void* buffer = recibir_buffer(&size, socket_worker);

                log_info(logger, "## Resultado de READ recibido del Worker (socket=%d)", socket_worker);

                t_query* q = _obtener_primera_query_en_exec();
                if (!q) {
                    log_warning(logger, "No hay Query en EXEC para reenviar READ_RESULT. Se descarta.");
                    free(buffer);
                    break;
                }
                t_paquete* paquete = malloc(sizeof(t_paquete));
                paquete->codigo_operacion = READ_RESULT;
                paquete->buffer = malloc(sizeof(t_buffer));
                paquete->buffer->size = size;
                paquete->buffer->stream = buffer; // tomamos ownership

                enviar_paquete(paquete, q->socket_query_control);
                eliminar_paquete(paquete);

                log_info(logger, "## READ_RESULT reenviado a Query Control (socket=%d) (Query %d)", q->socket_query_control, q->query_id);
                break;
            }
            
            default:
                log_warning(logger, "Operación desconocida del Worker %d: %d", socket_worker, cod_op);
                break;
        }
    }
}


// ==================== FUNCIONES ESTÁTICAS ====================

static int _enviar_asignacion_al_worker(t_worker* w, t_query* q) {
    if (!w || !q) return -1;
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = EXECUTE_QUERY;
    log_info(logger, "DEBUG: Voy a enviar OpCode: %d (Enum vale: %d)", 
                paquete->codigo_operacion, EXECUTE_QUERY);
    
    // Enviamos: path_query (string) + PC (int)
    agregar_a_paquete(paquete, q->path_query, strlen(q->path_query) + 1);
    agregar_a_paquete(paquete, &(q->pc), sizeof(int));
    
    enviar_paquete(paquete, w->socket_worker);
    eliminar_paquete(paquete);
    
    log_info(logger, "## Enviada Query %d al Worker (socket=%d) en PC=%d", 
             q->query_id, w->socket_worker, q->pc);
    
    // Incrementar el PC para la próxima instrucción
    incrementar_pc_query(q);
    
    return 0;
}

static void _liberar_worker_y_reencolar_query(t_worker* w, t_query* q) {
    pthread_mutex_lock(&MUTEX_WORKER);
    w->ocupado = 0;
    pthread_mutex_unlock(&MUTEX_WORKER);
    
    pthread_mutex_lock(&MUTEX_READY);
    q->estado = QUERY_READY;
    list_add(COLA_READY, q);
    pthread_mutex_unlock(&MUTEX_READY);
}
