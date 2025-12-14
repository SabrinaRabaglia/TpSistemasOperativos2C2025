#include "query_control.h"
#include "comunicacion.h"

#include "utils/serverUtils.h"
#include <commons/string.h>
#include <stdbool.h>

static void _descartar_payload(int socket)
{
    int size = 0;
    if (recv(socket, &size, sizeof(int), MSG_WAITALL) <= 0)
        return;

    if (size > 0)
    {
        void *basura = malloc(size);
        if (!basura)
            return;
        recv(socket, basura, size, MSG_WAITALL);
        free(basura);
    }
}

static void _free_elem(void *e) { free(e); }

static void _esperar_hasta_finalizacion(int conexion, t_log *logger)
{
    bool finalizar = false;

    while (!finalizar)
    {
        int cod_op = recibir_operacion(conexion);
        if (cod_op <= 0)
        {
            log_warning(logger, "Se desconectó el Master mientras se esperaba el resultado");
            break;
        }

        switch (cod_op)
        {
        case MENSAJE:
        {
            int size = 0;
            char *msg = recibir_buffer(&size, conexion);
            if (!msg)
            {
                log_warning(logger, "Mensaje del Master inválido (buffer NULL)");
                break;
            }

            // ACK / estado
            log_info(logger, "Mensaje recibido del Master: %s", msg);

            // Evento para cerrar el QC (lo manda el Master cuando termina la query)
            if (string_starts_with(msg, "QUERY_FINISHED"))
            {
                log_info(logger, "## Query Finalizada - OK");
                finalizar = true;
            }

            free(msg);
            break;
        }

        case READ_RESULT:
        {
            // Esperamos un paquete con 2 campos: ["Archivo:Tag", "contenido"]
            // Si llega solo 1 campo, lo mostramos igual.
            t_list *valores = recibir_paquete(conexion);

            if (!valores || list_size(valores) == 0)
            {
                log_warning(logger, "READ_RESULT recibido pero sin datos");
                if (valores) list_destroy(valores);
                break;
            }

            if (list_size(valores) >= 2)
            {
                char *archivo_tag = list_get(valores, 0);
                char *contenido   = list_get(valores, 1);
                log_info(logger, "## Lectura realizada: Archivo %s, contenido: %s", archivo_tag, contenido);
            }
            else
            {
                char *contenido = list_get(valores, 0);
                log_info(logger, "## Lectura realizada: contenido: %s", contenido);
            }

            list_destroy_and_destroy_elements(valores, _free_elem);
            break;
        }

        default:
            log_warning(logger, "Opcode desconocido del Master: %d (se descarta payload)", cod_op);
            _descartar_payload(conexion);
            break;
        }
    }
}

void ejecutar_query_control(t_argumentos* args, t_config* config, t_log* logger)
{
    // 1. Conectar al Master
    int conexion = conectar_a_master(config, logger);

    // 1.5 Avisarle a master el tipo de cliente (0 para QC)
    int tipo = 0;
    send(conexion, &tipo, sizeof(tipo), 0);

    // 2. Enviar solicitud de query
    enviar_solicitud_query(conexion, args, logger);

    // 3. Quedarse escuchando hasta que el Master nos mande la finalización
    // (y potencialmente READ_RESULT en el medio)
    _esperar_hasta_finalizacion(conexion, logger);

    // 4. Recién ahí cerramos.
    liberar_conexion(conexion);
    log_info(logger, "Conexión con Master cerrada");
}
