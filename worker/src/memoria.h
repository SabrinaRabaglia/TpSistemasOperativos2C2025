#ifndef MEMORIA_H_
#define MEMORIA_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <commons/collections/list.h>
#include <commons/log.h>
#include <commons/config.h>
//#include "algoritmos.h"


// frame real de la memoria interna
typedef struct {
    int id_marco;           
    bool esta_libre;        
    
    // U y M de los algoritmos 
    bool bit_uso;
    bool bit_modificado;   
    
    int timestamp_lru;

    // util para cuando haya que desalojar
    char* path_file_tag; // Ej: "scripts/operaciones.txt:TAG"
    int num_pagina; 
} t_marco;

// entrada de la tabla de paginas
typedef struct {
    int nro_pagina;        
    int marco_asignado;     
} t_entrada_pagina;

// tabla de paginas completa de cada file:tag
typedef struct {
    char* path_file;        // Identificador del archivo (File:Tag)
    t_list* paginas;        // Lista de t_entrada_pagina
} t_tabla_paginas;

// vars globales
extern void* espacio_memoria;        
extern t_list* tabla_de_marcos;      // Lista global de t_marco
extern t_list* lista_tablas_paginas; // Lista global de t_tabla_paginas
extern int TAM_PAGINA;
extern int CANT_MARCOS;

// prototipos de las funciones
void inicializar_memoria_worker(int tam_memoria_total, int tam_pagina);
void finalizar_memoria(void);

//t_tabla_paginas* obtener_tabla_de_paginas(char* path_archivo);
//t_entrada_pagina* buscar_pagina_en_tabla(t_tabla_paginas* tabla, int nro_pagina) ;


void escribir_en_memoria(char* path, int num_pag, int offset, void* datos, int tamanio_datos, int conexion_storage);

void* leer_de_memoria(char* path, int num_pag, int offset, int tamanio_leer, int conexion_storage);

void memoria_hacer_flush(char* path, int conexion_storage);

//t_marco* cargar_pagina_en_memoria(char* archivo, int nro_pagina, void* contenido) ;

//t_marco* ejecutar_algoritmo_reemplazo();
//t_marco* buscar_marco_libre();

/*
void test_escritura_memoria() ;
void test_lectura_memoria();
void test_reemplazo_clock();
void test_reemplazo_lru();

*/
//test


#endif 