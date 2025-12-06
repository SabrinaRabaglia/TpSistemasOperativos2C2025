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
    // Tomamos una query READY y un worker libre; si cualquiera falta, no hacemos nada.
    t_query *q = obtener_proxima_query_ready();
    if (!q)
        return;

    t_worker *w = _tomar_worker_libre();
    if (!w)
    {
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

    // Envío OK: la query queda en EXEC (ya movida) y el worker queda ocupado.
    // Cuando el Worker envíe QUERY_OK, volveremos a despacharla con el PC incrementado
}/* original

void manejar_worker(int socket_worker)
{
    registrar_worker(socket_worker);

    // Tras registrar, intentamos despachar (por si ya hay READY esperando)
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
                // El worker terminó una instrucción exitosamente
                // La query debe volver a READY para ejecutar la siguiente instrucción
                
                log_info(logger, "## Worker (socket=%d) completó una instrucción", socket_worker);
                
                // Buscar el worker y marcarlo como libre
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
                
                // Buscar la query que estaba ejecutando este worker (primera de EXEC que tiene estado EXEC)
                // Por simplicidad, asumimos que la primera query en EXEC es la que estaba ejecutando
                pthread_mutex_lock(&MUTEX_READY);
                if (list_size(LISTA_EXEC) > 0) {
                    // Tomamos la última query agregada (la que acabamos de ejecutar)
                    // En una implementación más robusta, el worker debería enviar el query_id
                    for (int i = 0; i < list_size(LISTA_EXEC); i++) {
                        t_query* q = list_get(LISTA_EXEC, i);
                        if (q && q->estado == QUERY_EXEC) {
                            // Mover la query de EXEC a READY para continuar con la siguiente instrucción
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
                // La query terminó completamente (instrucción END)
                log_info(logger, "## Worker (socket=%d) finalizó una query", socket_worker);
                
                // Marcar worker como libre
                pthread_mutex_lock(&MUTEX_WORKER);
                for (int i = 0; i < list_size(WORKERS); i++) {
                    t_worker* w = list_get(WORKERS, i);
                    if (w->socket_worker == socket_worker) {
                        w->ocupado = 0;
                        break;
                    }
                }
                pthread_mutex_unlock(&MUTEX_WORKER);
                
                // Remover la query de EXEC y cambiar su estado a EXIT
                pthread_mutex_lock(&MUTEX_READY);
                for (int i = 0; i < list_size(LISTA_EXEC); i++) {
                    t_query* q = list_get(LISTA_EXEC, i);
                    if (q && q->estado == QUERY_EXEC) {
                        q->estado = QUERY_EXIT;
                        log_info(logger, "## Query %d finalizada exitosamente (PC final=%d)", q->query_id, q->pc);
                        
                        // TODO: Notificar al Query Control que la query terminó
                        // Por ahora solo la removemos de EXEC
                        list_remove(LISTA_EXEC, i);
                        
                        // Liberar la query ya que terminó
                        free(q->path_query);
                        free(q);
                        break;
                    }
                }
                pthread_mutex_unlock(&MUTEX_READY);
                
                planificador_intentar_despachar();
                break;
            }
            
            case READ_RESULT: {
                // El worker envía resultados de una operación READ
                int size;
                void* buffer = recibir_buffer(&size, socket_worker);
                
                log_info(logger, "## Resultado de READ recibido del Worker (socket=%d)", socket_worker);
                
                // TODO: Enviar el resultado al Query Control correspondiente
                
                free(buffer);
                break;
            }
            
            default:
                log_warning(logger, "Operación desconocida del Worker %d: %d", socket_worker, cod_op);
                break;
        }
    }
}
*/

void manejar_worker(int socket_worker)
{
    registrar_worker(socket_worker);

    // --- FIX: CONSUMIR HANDSHAKE INICIAL ---
    // El Worker manda su ID apenas se conecta. Tenemos que sacarlo del buffer
    // antes de empezar a esperar respuestas de queries.
    int cod_op_handshake = recibir_operacion(socket_worker);
    
    if (cod_op_handshake > 0) {
        int size;
        // Recibimos el buffer con el ID (lo descartamos o lo guardamos si quisieramos)
        void* buffer = recibir_buffer(&size, socket_worker);
        free(buffer); 
        log_info(logger, "## Handshake inicial con Worker completado (socket=%d)", socket_worker);
    } else {
        log_error(logger, "## Error al recibir handshake del Worker. Desconectando.");
        remover_worker(socket_worker);
        return;
    }
    // ----------------------------------------

    // Tras registrar y limpiar el handshake, intentamos despachar
    planificador_intentar_despachar();

    // Escuchamos las respuestas del worker
    while (1)
    {
        int cod_op = recibir_operacion(socket_worker);
        log_info(logger, "Este es el codigo de operacion: %d", cod_op);
        if (cod_op <= 0) {
            // Worker desconectado
            remover_worker(socket_worker);
            // IMPORTANTE: Si se va, hay que ver si hay otro libre para la query pendiente
            planificador_intentar_despachar(); 
            break;
        }

        switch (cod_op) {
            // ... (el resto de tu switch queda igual) ...
            case QUERY_OK: 
                // ...
                break;
            case QUERY_FINISHED:
                // ...
                break;
            case READ_RESULT:
                // ...
                break;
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
