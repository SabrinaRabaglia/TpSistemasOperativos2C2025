#include "memoria.h"
#include <inicializar_estructuras.h>

//  variables globles
void* espacio_memoria = NULL;
t_list* tabla_de_marcos = NULL;
t_list* lista_tablas_paginas = NULL;
int TAM_PAGINA = 0;
int CANT_MARCOS = 0;

// privadas 
static char* aux_path_buscado = NULL;
static int aux_nro_pagina_buscado = -1;

void inicializar_memoria_worker(int tam_memoria_total, int tam_pagina) {
    TAM_PAGINA = tam_pagina;

    // malloc de la memoria interna
    espacio_memoria = malloc(tam_memoria_total);
    if (espacio_memoria == NULL) {
        log_error(logger," No se pudo hacer el malloc de la memoria interna");
        exit(EXIT_FAILURE);
    }
    // por las dudas seteo todo en 0
    memset(espacio_memoria, 0, tam_memoria_total);

    CANT_MARCOS = tam_memoria_total / tam_pagina;
    
    //aca inicializo la tabla de marcos con frames vacios 

    tabla_de_marcos = list_create();

    for (int i = 0; i < CANT_MARCOS; i++) {
        t_marco* marco = malloc(sizeof(t_marco));
        
        marco->id_marco = i;
        marco->esta_libre = true;       
        marco->bit_uso = false;
        marco->bit_modificado = false;
        
        // Como no esta ocupada tampoco tiene "dueño" , el dueño es el tag:file que le corresponde
        marco->path_file_tag = NULL; 
        marco->num_pagina = -1;

        list_add(tabla_de_marcos, marco);
    }

    //aca inicializa la tabla de paginas, que arranca vacia
    lista_tablas_paginas = list_create();

    // debug
    log_debug(logger, "entre a memoria.c");
    log_debug(logger,"Total RAM: %d bytes\n", tam_memoria_total);
    log_debug(logger,"Tam Página: %d bytes\n", tam_pagina);
    log_debug(logger,"Marcos Totales: %d\n", CANT_MARCOS);
}



//estas funciones son los criterios q usa list_find , PRIVADAS DEL ARCHIVOO

// compara una tabla con la variable auxiliar
bool _es_la_tabla_del_archivo(void* elemento) {
    t_tabla_paginas* tabla = (t_tabla_paginas*)elemento;
    // ¡Acá está el truco! Leemos la variable global static
    return strcmp(tabla->path_file, aux_path_buscado) == 0;
}

// compara una pagina y la variable auxiliar
bool _es_pagina_buscada(void* elemento) {
    t_entrada_pagina* entrada = (t_entrada_pagina*)elemento;
    return entrada->nro_pagina == aux_nro_pagina_buscado;
}

t_tabla_paginas* obtener_tabla_de_paginas(char* path_archivo) {
    
    aux_path_buscado = path_archivo;
    t_tabla_paginas* tabla = (t_tabla_paginas*) list_find(lista_tablas_paginas, _es_la_tabla_del_archivo);

    if (tabla != NULL) {
        return tabla; // si la encuentra
    }

    // si no existe, la crea , bajo demanda
    t_tabla_paginas* nueva_tabla = malloc(sizeof(t_tabla_paginas));
    nueva_tabla->path_file = strdup(path_archivo); // Copia del string
    nueva_tabla->paginas = list_create();          // Lista vacía
    
    list_add(lista_tablas_paginas, nueva_tabla);
    
    log_debug(logger, "MMU: Tabla creada para %s", path_archivo);
    return nueva_tabla;
}

t_entrada_pagina* buscar_pagina_en_tabla(t_tabla_paginas* tabla, int nro_pagina) {    
    
    aux_nro_pagina_buscado = nro_pagina;
    return (t_entrada_pagina*) list_find(tabla->paginas, _es_pagina_buscada);
}

//funciones sobre frames de la "ram" - leer y escribir
void escribir_en_memoria(char* path, int num_pag, int offset, void* datos, int tamanio_datos){
    t_tabla_paginas* tabla_buscada = obtener_tabla_de_paginas(path);
    t_entrada_pagina* pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, num_pag);
    if (pagina_buscada == NULL){
        //TODO: page fault
    }
    if(pagina_buscada!=NULL) {
        int frame = pagina_buscada->marco_asignado;
        //int dir_fisica = espacio_memoria + (frame* TAM_PAGINA) + offset;
        void* dir_fisica = (char*)espacio_memoria + (frame * TAM_PAGINA) + offset;
        memcpy(dir_fisica, datos, tamanio_datos);

        //actualizo U y M en la global, la que se revisa en los algoritmos
        t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, frame);
        
        marco_fisico->bit_uso = true;
        marco_fisico->bit_modificado = true;
        
        usleep(retardo_memoria* 1000);
    }

}

void* leer_de_memoria(char* path, int num_pag, int offset, int tamanio_leer) {
    
    usleep(retardo_memoria * 1000); 

    t_tabla_paginas* tabla_buscada = obtener_tabla_de_paginas(path);
    t_entrada_pagina* pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, num_pag);

    if (pagina_buscada == NULL) {
        log_debug(logger, "Page Fault (Lectura): %s - Pag %d", path, num_pag);
        // TODO: cargar_pagina_en_memoria(...)
        // pagina_buscada = buscar_pagina_en_tabla(...)
        
        // Si sigue siendo NULL después de cargar, es un error grave
        if (pagina_buscada == NULL) return NULL;
    }
    
    // Preparar el buffer para devolver los datos
    void* buffer_leido = malloc(tamanio_leer);

    int frame = pagina_buscada->marco_asignado;
    void* dir_fisica = (char*)espacio_memoria + (frame * TAM_PAGINA) + offset;
    memcpy(buffer_leido, dir_fisica, tamanio_leer); //copia de la memoria al buffer

    // actualizo U
    t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, frame);
    marco_fisico->bit_uso = true;
    
    log_debug(logger, "Lectura OK en Marco %d", frame);
    
    return buffer_leido;
}

//clean up

//  elementos de la lista de marcos
void _destruir_marco(void* elemento) {
    t_marco* marco = (t_marco*)elemento;
    if (marco-> path_file_tag != NULL) free(marco->path_file_tag);
    free(marco);
}

// elementos de la lista de tablas
void _destruir_tabla(void* elemento) {
    t_tabla_paginas* tabla = (t_tabla_paginas*)elemento;
    if (tabla->path_file != NULL) free(tabla->path_file);
    list_destroy_and_destroy_elements(tabla->paginas, free); // Las entradas no tienen punteros internos
    free(tabla);
}

void finalizar_memoria(void) {
    if (espacio_memoria != NULL) free(espacio_memoria);
    if (tabla_de_marcos != NULL) list_destroy_and_destroy_elements(tabla_de_marcos, _destruir_marco);
    if (lista_tablas_paginas != NULL) list_destroy_and_destroy_elements(lista_tablas_paginas, _destruir_tabla);
    log_debug(logger,"finaliza memoria correctamente");
}

