#include "memoria.h"
#include "algoritmos.h"
#include <inicializar_estructuras.h>

//  variables globles
void* espacio_memoria = NULL;
t_list* tabla_de_marcos = NULL;
t_list* lista_tablas_paginas = NULL;
int TAM_PAGINA = 0;
int CANT_MARCOS = 0;
int cronometro_global = 0; //actualiza con cada acceso a memoria

// privadas 
static char* aux_path_buscado = NULL;
static int aux_nro_pagina_buscado = -1;
// Variable auxiliar para el borrado (desvinculación)
static int aux_pag_a_borrar = -1;

extern int QUERY_ID_ACTUAL;


// --------------criterios de busqueda de cosas --------------------
//estas funciones son los criterios q usa list_find , PRIVADAS DEL ARCHIVOO
// Condición para list_remove_by_condition
bool _es_la_entrada_a_borrar(void* elemento) {
    t_entrada_pagina* entrada = (t_entrada_pagina*)elemento;
    return entrada->nro_pagina == aux_pag_a_borrar;
}
// compara una tabla con la variable auxiliar
bool _es_la_tabla_del_archivo(void* elemento) {
    t_tabla_paginas* tabla = (t_tabla_paginas*)elemento;
    return strcmp(tabla->path_file, aux_path_buscado) == 0;
}

// compara una pagina y la variable auxiliar
bool _es_pagina_buscada(void* elemento) {
    t_entrada_pagina* entrada = (t_entrada_pagina*)elemento;
    return entrada->nro_pagina == aux_nro_pagina_buscado;
}

//si el frame esta libre o no
bool _esta_libre(void* elemento) {
        t_marco* marco = (t_marco*)elemento;
        return marco->esta_libre;
    }
// --------- funciones q "van adentro" de las ppales,

t_marco* buscar_marco_libre() {
    
    // Si encuentra devuelve el puntero, si no devuelve NULL
    return (t_marco*) list_find(tabla_de_marcos, _esta_libre);
}


int enviar_escritura_a_storage(char* path_file_tag, int nro_pagina, void* contenido, int conexion_storage) {
    char** partes = string_split(path_file_tag, ":");
    char* file = partes[0];
    char* tag = partes[1];

    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_WRITE_BLOCK;
    
    // --- CORRECCIÓN: ENVIAR QUERY_ID PRIMERO ---
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file, strlen(file) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &nro_pagina, sizeof(int));
    
    // Contenido del bloque
    agregar_a_paquete(paquete, contenido, TAM_PAGINA);

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    // Esperar confirmación
    int resultado = -1;
        ssize_t n = recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL);
        if (n <= 0) {
            log_error(logger, "Storage desconectado mientras esperaba resultado READ_BLOCK (recv=%ld)", (long)n);
            return -1;
        }
    
    if (resultado != 0) {
        log_error(logger, "Fallo WRITE_BLOCK en Storage. Error: %d", resultado);
    }

    string_array_destroy(partes);
    return 0;
}

void* solicitar_valor_a_storage(char* path_file_tag, int nro_pagina, int conexion_storage) {
    char** partes = string_split(path_file_tag, ":");
    char* file = partes[0];
    char* tag = partes[1];

    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = OP_STORAGE_READ_BLOCK;
    
    // --- CORRECCIÓN: ENVIAR QUERY_ID PRIMERO ---
    agregar_a_paquete(paquete, &QUERY_ID_ACTUAL, sizeof(int));
    agregar_a_paquete(paquete, file, strlen(file) + 1);
    agregar_a_paquete(paquete, tag, strlen(tag) + 1);
    agregar_a_paquete(paquete, &nro_pagina, sizeof(int)); 

    enviar_paquete(paquete, conexion_storage);
    eliminar_paquete(paquete);

    // Recibir respuesta: int resultado + contenido
    int resultado;
    recv(conexion_storage, &resultado, sizeof(int), MSG_WAITALL);

    void* bloque = malloc(TAM_PAGINA);
    
    if (resultado == 0) { // FS_OK
        recv(conexion_storage, bloque, TAM_PAGINA, MSG_WAITALL);
    } else {
        log_error(logger, "Fallo READ_BLOCK en Storage. Error: %d", resultado);
        memset(bloque, 0, TAM_PAGINA);
    }

    string_array_destroy(partes);
    return bloque;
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


//cuando pasa el PF
void cargar_pagina_en_memoria(char* path, int nro_pagina, int conexion_storage) {
    
    // 1. Buscamos un marco para usar
    t_marco* marco_destino = buscar_marco_libre();

    if (marco_destino == NULL) {
        // --- MEMORIA LLENA: EJECUTAR REEMPLAZO ---
        // Si no hay libres, el algoritmo nos dice a quién matar
        marco_destino = ejecutar_algoritmo_reemplazo();
        
        // A. FLUSH: Si la víctima estaba sucia, guardamos en disco
        if (marco_destino->bit_modificado) {
            void* datos_sucios = (char*)espacio_memoria + (marco_destino->id_marco * TAM_PAGINA);
            enviar_escritura_a_storage(marco_destino->path_file_tag, marco_destino->num_pagina, datos_sucios, conexion_storage);
            log_info(logger, "REEMPLAZO: Flush realizado de %s Pag %d", marco_destino->path_file_tag, marco_destino->num_pagina);
        }

        // B. DESVINCULACIÓN (Lo que faltaba)
        // Tenemos que borrar la entrada en la tabla de páginas del proceso desalojado
        if (marco_destino->path_file_tag != NULL) {
            
            // Buscamos la tabla del "ex-dueño"
            t_tabla_paginas* tabla_vieja = obtener_tabla_de_paginas(marco_destino->path_file_tag);
            
            // Seteamos la variable auxiliar para que el 'remove' sepa qué borrar
            aux_pag_a_borrar = marco_destino->num_pagina;

            // Borramos la entrada de la lista lógica
            list_remove_and_destroy_by_condition(tabla_vieja->paginas, _es_la_entrada_a_borrar, free);
            
            log_info(logger, "REEMPLAZO: Desvinculado Marco %d de %s - Pag %d", 
                     marco_destino->id_marco, marco_destino->path_file_tag, marco_destino->num_pagina);
            
            // Liberamos el string del nombre viejo en el marco físico
            free(marco_destino->path_file_tag);
            marco_destino->path_file_tag = NULL;
        }
    }

    // --- A PARTIR DE ACÁ EL MARCO ES "NUESTRO" ---

    // 2. Traer contenido nuevo del Storage
    void* contenido = solicitar_valor_a_storage(path, nro_pagina, conexion_storage);

    // 3. Escribir en RAM (User Space)
    void* destino = (char*)espacio_memoria + (marco_destino->id_marco * TAM_PAGINA);
    memcpy(destino, contenido, TAM_PAGINA);
    free(contenido); // Liberamos el buffer temporal de red

    // 4. Actualizar Marco Físico (Tabla Global)
    marco_destino->esta_libre = false;
    marco_destino->path_file_tag = strdup(path); // Nuevo dueño
    marco_destino->num_pagina = nro_pagina;
    marco_destino->bit_uso = true;
    marco_destino->bit_modificado = false; // Recién traída = limpia

    // 5. Actualizar Tabla Lógica (Del nuevo dueño)
    t_tabla_paginas* tabla = obtener_tabla_de_paginas(path);
    t_entrada_pagina* entrada = malloc(sizeof(t_entrada_pagina));
    entrada->nro_pagina = nro_pagina;
    entrada->marco_asignado = marco_destino->id_marco;
    
    list_add(tabla->paginas, entrada);

    log_info(logger, "CARGA: Cargada %s Pag %d en Marco %d", path, nro_pagina, marco_destino->id_marco);
}


//funciones llamadas desde afuera - API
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
        marco->timestamp_lru = 0;
        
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


//funciones sobre frames de la "ram" - leer y escribir
void escribir_en_memoria(char* path, int num_pag, int offset, void* datos, int tamanio_datos, int conexion_storage){
    // IMPORTANTE: una escritura puede cruzar páginas (ej: BLOCK_SIZE=16 y un string de 20 bytes)
    int pagina_actual = num_pag;
    int offset_actual = offset;
    int bytes_restantes = tamanio_datos;
    int desplazamiento = 0;

    while (bytes_restantes > 0) {
        int espacio_en_pagina = TAM_PAGINA - offset_actual;
        int bytes_a_escribir = (bytes_restantes < espacio_en_pagina) ? bytes_restantes : espacio_en_pagina;

        t_tabla_paginas* tabla_buscada = obtener_tabla_de_paginas(path);
        t_entrada_pagina* pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, pagina_actual);

        if (pagina_buscada == NULL) {
            log_info(logger, "##%d - PAGE FAULT WRITE %s - Página: %d", QUERY_ID_ACTUAL, path, pagina_actual);
            cargar_pagina_en_memoria(path, pagina_actual, conexion_storage);

            pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, pagina_actual);
            if (pagina_buscada == NULL) {
                log_error(logger, "No se pudo cargar la página %d de %s para WRITE", pagina_actual, path);
                return;
            }
        }

        int frame = pagina_buscada->marco_asignado;
        void* dir_fisica = (char*)espacio_memoria + (frame * TAM_PAGINA) + offset_actual;
        memcpy(dir_fisica, (char*)datos + desplazamiento, bytes_a_escribir);

        // Actualizo U y M en la tabla global (para los algoritmos)
        t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, frame);
        marco_fisico->bit_uso = true;
        marco_fisico->bit_modificado = true;
        marco_fisico->timestamp_lru = ++cronometro_global;

        // Avanzar
        bytes_restantes -= bytes_a_escribir;
        desplazamiento += bytes_a_escribir;
        pagina_actual++;
        offset_actual = 0;

        usleep(retardo_memoria * 1000);
    }
}

void* leer_de_memoria(char* path, int num_pag, int offset, int tamanio_leer, int conexion_storage) {

    // IMPORTANTE: una lectura puede cruzar páginas
    int pagina_actual = num_pag;
    int offset_actual = offset;
    int bytes_restantes = tamanio_leer;
    int desplazamiento = 0;

    void* buffer_leido = malloc(tamanio_leer);
    if (buffer_leido == NULL) {
        log_error(logger, "No se pudo alocar buffer de lectura (size=%d)", tamanio_leer);
        return NULL;
    }

    while (bytes_restantes > 0) {
        int espacio_en_pagina = TAM_PAGINA - offset_actual;
        int bytes_a_leer = (bytes_restantes < espacio_en_pagina) ? bytes_restantes : espacio_en_pagina;

        t_tabla_paginas* tabla_buscada = obtener_tabla_de_paginas(path);
        t_entrada_pagina* pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, pagina_actual);

        if (pagina_buscada == NULL) {
            log_info(logger, "##%d - PAGE FAULT READ %s - Página: %d", QUERY_ID_ACTUAL, path, pagina_actual);
            cargar_pagina_en_memoria(path, pagina_actual, conexion_storage);

            pagina_buscada = buscar_pagina_en_tabla(tabla_buscada, pagina_actual);
            if (pagina_buscada == NULL) {
                free(buffer_leido);
                return NULL;
            }
        }

        int frame = pagina_buscada->marco_asignado;
        void* dir_fisica = (char*)espacio_memoria + (frame * TAM_PAGINA) + offset_actual;
        memcpy((char*)buffer_leido + desplazamiento, dir_fisica, bytes_a_leer);

        // Actualizo U (lectura no marca M)
        t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, frame);
        marco_fisico->bit_uso = true;
        marco_fisico->timestamp_lru = ++cronometro_global;

        // Avanzar
        bytes_restantes -= bytes_a_leer;
        desplazamiento += bytes_a_leer;
        pagina_actual++;
        offset_actual = 0;

        usleep(retardo_memoria * 1000);
    }

    return buffer_leido;
}

// flush --- 

void memoria_hacer_flush(char* path, int conexion_storage) {
    
    // 1. Buscamos la tabla de páginas del archivo
    // Usamos el helper que ya tenés. Si no existe la tabla, no hay nada que flushear.
    t_tabla_paginas* tabla = obtener_tabla_de_paginas(path);
    
    // Si la lista de páginas está vacía, nos vamos
    if (tabla == NULL || list_is_empty(tabla->paginas)) {
        log_info(logger, "FLUSH: No hay páginas cargadas para %s", path);
        return;
    }

    log_info(logger, "FLUSH: Iniciando volcado de %s", path);

    // 2. Recorremos todas las páginas que este archivo tiene en RAM
    for (int i = 0; i < list_size(tabla->paginas); i++) {
        
        t_entrada_pagina* entrada = (t_entrada_pagina*) list_get(tabla->paginas, i);
        
        // Obtenemos el marco físico real
        t_marco* marco = (t_marco*) list_get(tabla_de_marcos, entrada->marco_asignado);

        // 3. Chequeamos si está "sucia" (bit M = 1)
        if (marco->bit_modificado) {
            
            // Calculamos la dirección de memoria real
            void* datos_reales = (char*)espacio_memoria + (marco->id_marco * TAM_PAGINA);
            
            // Enviamos a Storage usando tu helper 'enviar_escritura_a_storage'
            // (Asegurate de que este helper tenga la lógica de sockets real ahora)
            enviar_escritura_a_storage(path, entrada->nro_pagina, datos_reales, conexion_storage);
            
            // 4. ¡IMPORTANTE! Marcamos como limpia (M = 0)
            marco->bit_modificado = false; 
            
            log_info(logger, "FLUSH: Página %d guardada correctamente.", entrada->nro_pagina);
        }
    }
    log_info(logger, "FLUSH: Finalizado para %s", path);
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

/*
//test de cosas locas :p
void test_escritura_memoria() {
    printf("\n--- TEST DE ESCRITURA (Simulando HIT) ---\n");

    char* archivo = "archivo_prueba.txt:TAG";
    int pagina = 0;
    char* texto_a_escribir = "HOLA MEMORIA";

    // 1. PREPARACIÓN MANUAL (La trampa)
    // Buscamos/Creamos la tabla del archivo
    t_tabla_paginas* tabla = obtener_tabla_de_paginas(archivo);
    
    // Asignamos manualmente el Marco 0 a la Página 0 de este archivo
    // (Esto es lo que haría cargar_pagina más adelante)
    t_entrada_pagina* entrada = malloc(sizeof(t_entrada_pagina));
    entrada->nro_pagina = pagina;
    entrada->marco_asignado = 0; // Usamos el marco 0 físico
    list_add(tabla->paginas, entrada);

    // Marcamos el marco físico 0 como ocupado en la tabla global
    t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, 0);
    marco_fisico->esta_libre = false;
    marco_fisico->path_file_tag = strdup(archivo);
    marco_fisico->num_pagina = pagina;

    printf("✅ Setup: Página 0 asignada manualmente al Marco 0.\n");


    // 2. PROBAR ESCRITURA
    printf(">> Intentando escribir '%s' en Memoria...\n", texto_a_escribir);
    
    // Llamamos a tu función real
    escribir_en_memoria(archivo, pagina, 0, texto_a_escribir, strlen(texto_a_escribir) + 1,-1);


    // 3. VERIFICACIÓN
    // Vamos al puntero real de memoria a ver si están los bytes
    char* contenido_ram = (char*)espacio_memoria; // Offset 0 porque es Marco 0
    
    if (strcmp(contenido_ram, texto_a_escribir) == 0) {
        printf("✅ ÉXITO: El contenido en RAM es: '%s'\n", contenido_ram);
    } else {
        printf("❌ FALLO: Leí '%s' pero esperaba '%s'\n", contenido_ram, texto_a_escribir);
    }

    // Verificar Bits
    if (marco_fisico->bit_uso && marco_fisico->bit_modificado) {
        printf("✅ ÉXITO: Bits de Uso y Modificado se encendieron.\n");
    } else {
        printf("❌ FALLO: Los bits no se actualizaron correctamente.\n");
    }

    printf("--- FIN TEST ESCRITURA ---\n");
}

void test_lectura_memoria() {
    printf("\n--- TEST DE LECTURA (Simulando HIT) ---\n");

    char* archivo = "archivo_lectura.txt:TAG";
    int pagina = 0;
    char* texto_esperado = "DATOS LEIDOS OK";
    int tam_lectura = strlen(texto_esperado) + 1;

    // 1. SETUP: Preparar el escenario manualmente
    // A. Crear tabla y entrada
    t_tabla_paginas* tabla = obtener_tabla_de_paginas(archivo);
    
    t_entrada_pagina* entrada = malloc(sizeof(t_entrada_pagina));
    entrada->nro_pagina = pagina;
    entrada->marco_asignado = 1; // Usamos el Marco 1 esta vez
    list_add(tabla->paginas, entrada);

    // B. Ocupar el marco físico 1
    t_marco* marco_fisico = (t_marco*) list_get(tabla_de_marcos, 1);
    marco_fisico->esta_libre = false;
    marco_fisico->path_file_tag = strdup(archivo);
    marco_fisico->num_pagina = pagina;
    
    // Resetear bits para probar que la lectura los prenda
    marco_fisico->bit_uso = false;
    marco_fisico->bit_modificado = false; 

    // C. "Inyectar" datos en la RAM (Trampa)
    // Escribimos directo en el malloc sin usar tu función escribir
    void* dir_fisica_marco_1 = (char*)espacio_memoria + (1 * TAM_PAGINA);
    memcpy(dir_fisica_marco_1, texto_esperado, tam_lectura);
    
    printf("✅ Setup: Datos '%s' inyectados manualmente en Marco 1.\n", texto_esperado);


    // 2. EJECUTAR LECTURA
    printf(">> Llamando a leer_de_memoria...\n");
    char* resultado = (char*) leer_de_memoria(archivo, pagina, 0, tam_lectura,-1);


    // 3. VERIFICACIÓN
    // A. Validar contenido
    if (resultado != NULL && strcmp(resultado, texto_esperado) == 0) {
        printf("✅ ÉXITO: El contenido leído es correcto: '%s'\n", resultado);
    } else {
        printf("❌ FALLO: Leí '%s' pero esperaba '%s'\n", resultado ? resultado : "NULL", texto_esperado);
    }

    // B. Validar Bits (Lectura prende USO, pero NO Modificado)
    if (marco_fisico->bit_uso == true) {
        printf("✅ ÉXITO: Bit de Uso se encendió.\n");
    } else {
        printf("❌ FALLO: Bit de Uso no se actualizó.\n");
    }

    if (marco_fisico->bit_modificado == false) {
        printf("✅ ÉXITO: Bit Modificado se mantuvo en false (correcto para lectura).\n");
    } else {
        printf("❌ FALLO: La lectura encendió el bit Modificado por error.\n");
    }

    // Limpieza del test
    if (resultado) free(resultado);
    printf("--- FIN TEST LECTURA ---\n");
}

void test_reemplazo_clock() {
    printf("\n--- TEST REEMPLAZO (CLOCK-M) ---\n");

    // 1. LLENAR LA MEMORIA (Simulamos que no hay lugar)
    // Ocupamos todos los marcos con basura para forzar al algoritmo a trabajar
    for(int i = 0; i < list_size(tabla_de_marcos); i++) {
        t_marco* m = (t_marco*) list_get(tabla_de_marcos, i);
        m->esta_libre = false;
        m->path_file_tag = strdup("RELENO");
        m->num_pagina = i;
        // Seteamos bits "malos" (1,1) por defecto para que no los elija fácil
        m->bit_uso = true;
        m->bit_modificado = true; 
    }

    // 2. PREPARAR ESCENARIO ESPECÍFICO (Asumiendo que tenemos al menos 3 marcos)
    if (CANT_MARCOS < 3) {
        printf("⚠️ Error: El test necesita al menos 3 marcos en config.\n");
        return;
    }

    // Marco 0: (1, 0) -> El Clock lo va a mirar, poner U=0 y seguir de largo.
    t_marco* m0 = (t_marco*) list_get(tabla_de_marcos, 0);
    m0->bit_uso = true; 
    m0->bit_modificado = false;

    // Marco 1: (1, 1) -> El Clock lo va a mirar, poner U=0 y seguir de largo.
    t_marco* m1 = (t_marco*) list_get(tabla_de_marcos, 1);
    m1->bit_uso = true; 
    m1->bit_modificado = true;

    // Marco 2: (0, 0) -> ¡LA VÍCTIMA! El Clock debería frenar acá.
    t_marco* m2 = (t_marco*) list_get(tabla_de_marcos, 2);
    m2->bit_uso = false; 
    m2->bit_modificado = false;

    printf("Escenario seteado:\n");
    printf("Marco 0 (1,0) - Marco 1 (1,1) - Marco 2 (0,0) [VÍCTIMA ESPERADA]\n");


    // 3. EJECUTAR CARGA (Disparar el reemplazo)
    printf(">> Intentando cargar 'NUEVO_ARCHIVO' (Forzando desalojo)...\n");
    cargar_pagina_en_memoria("NUEVO_ARCHIVO", 99, -1);


    // 4. VERIFICAR RESULTADO
    // Chequeamos si el Marco 2 es el que tiene el archivo nuevo
    if (m2->num_pagina == 99 && strcmp(m2->path_file_tag, "NUEVO_ARCHIVO") == 0) {
        printf("✅ ÉXITO: El algoritmo eligió correctamente al Marco 2.\n");
    } else {
        printf("❌ FALLO: El algoritmo no eligió al Marco 2.\n");
        // Debug: Ver quién fue
        for(int i=0; i<3; i++) {
            t_marco* m = (t_marco*) list_get(tabla_de_marcos, i);
            printf("Marco %d: %s (Pag %d)\n", i, m->path_file_tag, m->num_pagina);
        }
    }
    
    // Verificar que el Marco 0 haya quedado con U=0 (El clock pasó por ahí)
    if (m0->bit_uso == false) {
        printf("✅ ÉXITO: El puntero pasó por Marco 0 y le bajó el bit de Uso.\n");
    } else {
        printf("❌ FALLO: El Marco 0 sigue con U=1 (El clock no lo revisó).\n");
    }

    printf("--- FIN TEST CLOCK-M ---\n");
}

void test_reemplazo_lru() {
    printf("\n--- TEST REEMPLAZO (LRU) ---\n");

    // 1. LLENAR LA MEMORIA (Simulamos que no hay lugar)
    // Ocupamos todos los marcos con basura
    for(int i = 0; i < list_size(tabla_de_marcos); i++) {
        t_marco* m = (t_marco*) list_get(tabla_de_marcos, i);
        m->esta_libre = false;
        // Liberamos nombre anterior si tenía para evitar leaks en el test
        if(m->path_file_tag) free(m->path_file_tag); 
        m->path_file_tag = strdup("RELLENO");
        m->num_pagina = i;
        // Seteamos un tiempo base alto
        m->timestamp_lru = 1000 + i; 
    }

    // 2. PREPARAR ESCENARIO ESPECÍFICO
    if (CANT_MARCOS < 3) {
        printf("⚠️ Error: El test necesita al menos 3 marcos configurados.\n");
        return;
    }

    // Marco 0: Acceso reciente (Time=500)
    t_marco* m0 = (t_marco*) list_get(tabla_de_marcos, 0);
    m0->timestamp_lru = 500;

    // Marco 1: EL MÁS VIEJO (Time=10) -> ¡Esta debe ser la víctima!
    t_marco* m1 = (t_marco*) list_get(tabla_de_marcos, 1);
    m1->timestamp_lru = 10; 

    // Marco 2: Acceso muy reciente (Time=900)
    t_marco* m2 = (t_marco*) list_get(tabla_de_marcos, 2);
    m2->timestamp_lru = 900;

    printf("Escenario LRU seteado:\n");
    printf("Marco 0 (T=500) - Marco 1 (T=10) [VÍCTIMA ESPERADA] - Marco 2 (T=900)\n");


    // 3. EJECUTAR CARGA (Forzar desalojo)
    printf(">> Intentando cargar 'ARCHIVO_NUEVO'...\n");
    cargar_pagina_en_memoria("ARCHIVO_NUEVO", 99, -1);


    // 4. VERIFICAR RESULTADO
    // Chequeamos si el Marco 1 ahora tiene el archivo nuevo
    if (m1->num_pagina == 99 && strcmp(m1->path_file_tag, "ARCHIVO_NUEVO") == 0) {
        printf("✅ ÉXITO: LRU eligió correctamente al Marco 1 (Timestamp más bajo).\n");
    } else {
        printf("❌ FALLO: LRU eligió otro marco.\n");
        // Debug para ver qué pasó
        for(int i=0; i<3; i++) {
            t_marco* m = (t_marco*) list_get(tabla_de_marcos, i);
            printf("Marco %d: %s (Pag %d) - Time: %d\n", 
                   i, m->path_file_tag, m->num_pagina, m->timestamp_lru);
        }
    }
    
    printf("--- FIN TEST LRU ---\n");
}

*/