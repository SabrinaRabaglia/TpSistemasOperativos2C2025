#include "algoritmos.h"
#include <inicializar_estructuras.h> 


//var privada
static int puntero_clock = 0;

// clock mejorado
t_marco* algoritmo_clock_m() {
    log_info(logger, "ALGORITMO: Ejecutando CLOCK-M");

    while (true) {
        // paso 1 , busca 0 0 
        for (int i = 0; i < CANT_MARCOS; i++) {
            int idx = (puntero_clock + i) % CANT_MARCOS;
            t_marco* marco = (t_marco*) list_get(tabla_de_marcos, idx);
            
            if (!marco->bit_uso && !marco->bit_modificado) {
                puntero_clock = (idx + 1) % CANT_MARCOS;
                return marco; 
            }
        }
        // paso 2 busca solo M y actualiza los U
        for (int i = 0; i < CANT_MARCOS; i++) {
            int idx = (puntero_clock + i) % CANT_MARCOS;
            t_marco* marco = (t_marco*) list_get(tabla_de_marcos, idx);
            
            if (!marco->bit_uso && marco->bit_modificado) {
                puntero_clock = (idx + 1) % CANT_MARCOS;
                return marco; 
            }
            
            // Si tenía U=1, se lo bajamos a 0 (Segunda oportunidad)
            if (marco->bit_uso) {
                marco->bit_uso = false;
            }
        }
        // paso 3, volvemos a iterar buscando 0 0 pero ahora tengo los U modificados
    }
}

//lru
t_marco* algoritmo_lru() {
    log_info(logger, "ALGORITMO: Ejecutando LRU");

    t_marco* victima = NULL;
    int min_timestamp = -1;

    // va por cada frame
    for (int i = 0; i < CANT_MARCOS; i++) {
        t_marco* marco_actual = (t_marco*) list_get(tabla_de_marcos, i);

        // empiezo x el primer frame
        if (i == 0) {
            victima = marco_actual;
            min_timestamp = marco_actual->timestamp_lru;
            continue;
        }

        // si hay uno usado antes se actualiza
        if (marco_actual->timestamp_lru < min_timestamp) {
            min_timestamp = marco_actual->timestamp_lru;
            victima = marco_actual;
        }
    }

    return victima;
}

// ejecutor ppal del algoritmo, selecciona el algoritmo q corresponde
t_marco* ejecutar_algoritmo_reemplazo() {
    
    if (strcmp(algoritmo_reemplazo, "CLOCK-M") == 0 ) {
        return algoritmo_clock_m();
    } 
    else if (strcmp(algoritmo_reemplazo, "LRU") == 0) { 
        return algoritmo_lru();
    }

    log_error(logger, "ALGORITMO DESCONOCIDO: %s (Usando marco 0 por defecto)", algoritmo_reemplazo);
    return (t_marco*) list_get(tabla_de_marcos, 0);
}