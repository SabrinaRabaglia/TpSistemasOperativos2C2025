# Master of Files — Sistema Distribuido de Ejecución de Queries y Almacenamiento por Bloques

![C](https://img.shields.io/badge/Language-C-00599C?style=flat-square&logo=c&logoColor=white)
![Platform](https://img.shields.io/badge/Platform-Linux%20%2F%20POSIX-FCC624?style=flat-square&logo=linux&logoColor=black)
![Concurrency](https://img.shields.io/badge/Concurrency-Pthreads%20%26%20TCP%20Sockets-2E8B57?style=flat-square)
![Build](https://img.shields.io/badge/Build-Make-427819?style=flat-square&logo=gnu&logoColor=white)

> **Trabajo Práctico Cuatrimestral — Sistemas Operativos (UTN FRBA, 2C2025)**  
> Simulación de un sistema distribuido escrito íntegramente en **C**, compuesto por múltiples procesos concurrentes que se comunican mediante **sockets TCP** y un protocolo binario propio para planificar *queries*, administrar memoria virtual paginada y gestionar un *filesystem* por bloques con *Copy-on-Write* y deduplicación por hash MD5.

---

## Aspectos Destacados de Ingeniería

Este proyecto implementa de forma práctica conceptos fundamentales de Sistemas Operativos y programación de sistemas de bajo nivel:

- **Arquitectura Distribuida Multi-Proceso:** Cuatro módulos ejecutables independientes (`Query Control`, `Master`, `Worker`, `Storage`) desacoplados sobre red TCP, más una biblioteca estática compartida (`utils`).
- **Concurrencia y Sincronización:** Servidores multihilo basados en `pthread` con protección de secciones críticas mediante `pthread_mutex_t` y operaciones atómicas.
- **Planificación con Desalojo (*Preemption*) y *Aging*:** Soporte para **FIFO** y **Prioridades** con desalojo dinámico mediante intercambio de Program Counter (`PC`) y envejecimiento periódico en segundo plano para evitar inanición (*starvation*).
- **Memoria Virtual Paginada en Espacio de Usuario:** Administración de marcos globales, tablas de páginas bajo demanda por `File:Tag`, manejo de *Page Faults* (incluyendo lecturas/escrituras que cruzan límites de página), *dirty bit* y algoritmos de reemplazo **LRU** y **CLOCK-M** (*Clock Mejorado*).
- **Filesystem Basado en Bloques con CoW y Deduplicación:** Persistencia en disco con *bitmap* de bloques libres, *hard links* POSIX (`link`/`unlink`) para compartir bloques físicos, **Copy-on-Write** al modificar bloques compartidos y **deduplicación por MD5** en operaciones `COMMIT`.

---

## Arquitectura del Sistema

El sistema se organiza en cuatro procesos que siguen un orden estricto de dependencias al iniciar (**Storage → Master → Workers → Query Controls**):

```mermaid
flowchart LR
    QC["Query Control<br/>(Cliente de Queries)"] -->|TCP: Path + Prioridad| M["Master<br/>(Orquestador y Planificador)"]
    M -->|TCP: READ_RESULT / QUERY_FINISHED| QC
    M <-->|TCP: EXECUTE_QUERY / PREEMPT / QUERY_OK| W1["Worker 1..N<br/>(Intérprete + Memoria Paginada)"]
    W1 <-->|TCP: Bloques y Metadata| S["Storage<br/>(Filesystem Distribuido)"]
```

### Flujo de Ejecución

1. **`Storage`** monta o inicializa el *filesystem* en disco (`superblock.config`, `bitmap.bin`, `physical_blocks/`, `files/`, `blocks_hash_index.config`) y queda escuchando peticiones de Workers.
2. **`Master`** inicia su servidor TCP, inicializa las colas de planificación (`READY` y `EXEC`) y, si corresponde, lanza el hilo de *Aging*.
3. **`Worker`** realiza un *handshake* con `Storage` para obtener el `BLOCK_SIZE`, inicializa su memoria interna paginada (`TAM_MEMORIA / BLOCK_SIZE` marcos) y se registra ante el `Master` con su ID.
4. **`Query Control`** envía la ruta de una *query* y su prioridad al `Master`, y permanece a la escucha de lecturas (`READ_RESULT`) hasta recibir la notificación de finalización (`QUERY_FINISHED`).

---

## Módulos del Proyecto

### 1. `master` — Orquestador y Planificador Central
Responsable de coordinar la ejecución concurrente de *queries* sobre el *pool* de Workers conectados.
- **Algoritmos de planificación:**
  - `FIFO`: Atención por orden de llegada.
  - `PRIORIDAD` / `PRIORIDADES`: Cola ordenada donde menor número implica mayor prioridad.
- **Desalojo (*Preemption*):** Al ingresar una *query* más prioritaria (o tras un ciclo de *aging*), el `Master` envía `PREEMPT_QUERY` al Worker que ejecuta la tarea de menor prioridad. El Worker devuelve su `PC` actual (`PREEMPT_RESPONSE`) y la *query* vuelve a `READY` sin perder progreso.
- **Hilo de *Aging*:** Decrementa periódicamente (cada `TIEMPO_AGING` ms) la prioridad de las *queries* en espera en `READY`, reordena la cola y evalúa desalojos.
- **Tolerancia a desconexiones:** Detecta caídas de Workers o Query Controls y limpia/notifica los recursos asociados.

### 2. `worker` — Motor de Ejecución y Memoria Interna
Ejecuta las instrucciones de las *queries* paso a paso según el `PC` indicado por el `Master` y administra una caché paginada en RAM.
- **Query Interpreter:** Parsea y ejecuta instrucciones sobre archivos identificados como `NombreFile:Tag`. Antes de devolver `QUERY_OK` al `Master`, verifica de forma no bloqueante (`select`) si hay una señal de desalojo pendiente (`PREEMPT_QUERY`).
- **Memoria Interna (MMU simulada):**
  - Reserva un bloque contiguo de memoria de tamaño `TAM_MEMORIA` dividido en marcos de tamaño `BLOCK_SIZE`.
  - Mantiene una tabla de marcos global (`esta_libre`, `bit_uso`, `bit_modificado`, `timestamp_lru`) y una tabla de páginas por cada `File:Tag`.
  - Ante un *Page Fault* en `READ` o `WRITE`, solicita el bloque lógico al `Storage`. Si no hay marcos libres, ejecuta el algoritmo configurado:
    - **LRU (*Least Recently Used*):** Selecciona como víctima el marco con menor `timestamp_lru`.
    - **CLOCK-M (*Clock Mejorado*):** Busca en dos pasadas `(U=0, M=0)` y luego `(U=0, M=1)` bajando el bit de uso `U` en el recorrido.
  - Si el marco víctima tiene `bit_modificado == true`, realiza un *flush* hacia `Storage` antes de reemplazarlo.

### 3. `storage` — Filesystem por Bloques
Servidor multihilo que gestiona la persistencia física y lógica de archivos versionados por *tags*.
- **Estructura en disco (`PUNTO_MONTAJE`):**
  - `superblock.config`: Define `FS_SIZE` y `BLOCK_SIZE`.
  - `bitmap.bin`: Bitmap persistido en disco (`t_bitarray`) para asignar y liberar bloques físicos (el bloque `0` se reserva para `initial_file:BASE`).
  - `physical_blocks/`: Archivos `blockXXXX.dat` de tamaño fijo `BLOCK_SIZE`.
  - `files/<FILE>/<TAG>/`: Contiene `metadata.config` (`TAMAÑO`, `BLOCKS`, `ESTADO`: `WORK_IN_PROGRESS` | `COMMITED`) y `logical_blocks/XXXXXX.dat`.
  - `blocks_hash_index.config`: Índice persistente de hashes MD5 → número de bloque físico.
- **Hard Links & Copy-on-Write (CoW):** Los bloques lógicos se vinculan a los físicos mediante *hard links* POSIX. Si un bloque físico tiene más de una referencia (`st_nlink > 1`) al intentar escribirlo, se reserva un bloque nuevo antes de modificarlo.
- **Deduplicación en `COMMIT`:** Al confirmar un `File:Tag`, calcula el hash MD5 de cada bloque lógico; si ya existe un bloque físico idéntico en el índice, reasigna el *hard link* hacia el bloque existente y libera el redundante si queda sin referencias.
- **Control de errores:** Valida operaciones devolviendo códigos específicos (`FS_ERR_FILE_INEXISTENTE`, `FS_ERR_TAG_INEXISTENTE`, `FS_ERR_ESPACIO_INSUFICIENTE`, `FS_ERR_ESCRITURA_NO_PERMITIDA`, `FS_ERR_FUERA_DE_RANGO`, `FS_ERR_TAG_PREEXISTENTE`).

### 4. `query_control` — Cliente de Solicitud de Queries
Proceso CLI que solicita la ejecución de un script de *query* al `Master` indicando su prioridad, imprime las lecturas recibidas (`READ_RESULT`) y finaliza al recibir `QUERY_FINISHED`.

### 5. `utils` — Biblioteca Estática Compartida
Provee utilidades reutilizables para todos los módulos (`libutils.a`):
- Gestión de sockets servidor/cliente (`serverUtils`, `clientUtils`).
- Definición de códigos de operación (`op_code`) y serialización de paquetes/frames (`protocol.h`, `protocol.c`).

---

## Lenguaje de Queries

Los archivos de *queries* contienen instrucciones secuenciales que manipulan archivos identificados como `<FILE>:<TAG>`:

| Instrucción | Sintaxis | Descripción |
| :--- | :--- | :--- |
| **CREATE** | `CREATE <FILE>:<TAG>` | Crea un nuevo archivo y tag vacío en estado `WORK_IN_PROGRESS`. |
| **TRUNCATE** | `TRUNCATE <FILE>:<TAG> <TAMAÑO>` | Ajusta el tamaño lógico del archivo (agrega o libera bloques). |
| **WRITE** | `WRITE <FILE>:<TAG> <DIR_BASE> <CONTENIDO>` | Escribe datos en la memoria paginada del Worker desde `DIR_BASE`. |
| **READ** | `READ <FILE>:<TAG> <DIR_BASE> <TAMAÑO>` | Lee `TAMAÑO` bytes desde `DIR_BASE` y los envía al `Query Control`. |
| **TAG** | `TAG <FILE>:<TAG_ORIG> <FILE>:<TAG_DEST>` | Crea una copia lógica del tag mediante *hard links* a los bloques existentes. |
| **FLUSH** | `FLUSH <FILE>:<TAG>` | Persiste en `Storage` todas las páginas modificadas del `File:Tag` en RAM. |
| **COMMIT** | `COMMIT <FILE>:<TAG>` | Ejecuta un *flush* implícito, deduplica bloques por MD5 y marca el tag como `COMMITED`. |
| **DELETE** | `DELETE <FILE>:<TAG>` | Ejecuta un *flush* implícito y elimina el tag (y el file si no quedan otros tags). |
| **END** | `END` | Finaliza la ejecución de la *query* y notifica al `Master`. |

Ejemplo (`query_control/src/queries/STORAGE_1`):

```text
CREATE RESIDENT_EVIL:0
TRUNCATE RESIDENT_EVIL:0 64
WRITE RESIDENT_EVIL:0 0 _RESIDENT_EVIL:_0
COMMIT RESIDENT_EVIL:0
END
```

---

## Estructura del Repositorio

```text
TpSistemasOperativos2C2025/
├── master/                  # Módulo planificador (core, handlers, state, utils)
├── worker/                  # Intérprete de queries, MMU, reemplazo LRU / CLOCK-M
├── storage/                 # Filesystem distribuido por bloques, CoW y MD5
├── query_control/           # Cliente CLI + set de queries de prueba (src/queries/)
├── utils/                   # Biblioteca estática compartida (sockets y protocolo)
├── configs_pruebas/         # 7 suites de configuración prearmadas para testing
├── scripts/                 # Scripts de compilación, limpieza y ejecución automatizada
└── tp.code-workspace        # Workspace multi-carpeta para Visual Studio Code
```

---

## Requisitos y Compilación

### Dependencias (Linux / Ubuntu)
- `gcc`, `make`, `pthread`, `readline`, `libcrypto` (OpenSSL)
- Biblioteca de la cátedra [`so-commons-library`](https://github.com/sisoputnfrba/so-commons-library):

```bash
git clone https://github.com/sisoputnfrba/so-commons-library.git
cd so-commons-library
make debug
sudo make install
```

### Compilar el Proyecto
Cada módulo posee su propio `Makefile` y compila automáticamente la dependencia estática `../utils` cuando corresponde:

```bash
# Compilar utils primero y luego cada módulo
for dir in utils storage master worker query_control; do
  make -C "$dir"
done
```

Los binarios se generan dentro de `<modulo>/bin/<modulo>`.

---

## Ejecución y Pruebas

### Ejecución Manual (en terminales separadas)
Respetando el orden de arranque requerido por la arquitectura:

```bash
# 1. Iniciar Storage
cd storage && ./bin/storage storage.config

# 2. Iniciar Master
cd master && ./bin/master master.config

# 3. Iniciar uno o más Workers (pasando archivo de config e ID numérico)
cd worker && ./bin/worker worker.config 1

# 4. Lanzar una Query desde Query Control (config, ruta de query, prioridad)
cd query_control && ./bin/query_control queryControl.config src/queries/STORAGE_1 1
```

### Ejecución con Escenarios de Prueba (`configs_pruebas/` y `scripts/tp.sh`)
El repositorio incluye 7 suites de configuración en `configs_pruebas/`:

| Suite | Escenario Evaluado |
| :--- | :--- |
| `01_planificacion_fifo` | Planificación secuencial por orden de llegada (`FIFO`) con múltiples Workers. |
| `02_planificacion_prioridades_aging` | Planificación por prioridades, desalojo y envejecimiento (`AGING`). |
| `03_memoria_worker_clock-m` | Reemplazo de páginas en memoria interna con algoritmo `CLOCK-M`. |
| `04_memoria_worker_lru` | Reemplazo de páginas en memoria interna con algoritmo `LRU`. |
| `05_errores` | Validación de errores de FS (`FILE_EXISTENTE`, `TAG_EXISTENTE`, escritura en `COMMITED`, fuera de rango). |
| `06_storage` | Operaciones de FS, *Copy-on-Write*, *hard links* y deduplicación por MD5. |
| `07_estabilidad_general` | Prueba de estrés concurrente con 6 Workers y múltiples *queries*. |

El script auxiliar `scripts/tp.sh` permite lanzar cada módulo apuntando directamente a una de las suites:

```bash
./scripts/tp.sh prueba2 storage
./scripts/tp.sh prueba2 master
./scripts/tp.sh prueba2 worker1
./scripts/tp.sh prueba2 worker2
./scripts/tp.sh prueba2 qc src/queries/AGING_1 4
```

También se incluyen scripts de automatización para entornos con terminal gráfica en `scripts/` (`run_all.sh`, `run_fifo_test.sh`, `run_aging_test.sh`, `clear_logs.sh`).

---

## Parámetros de Configuración

<details>
<summary>Ver claves de configuración por módulo</summary>

**`master.config`**
- `PUERTO_ESCUCHA`: Puerto TCP donde escucha el Master.
- `ALGORITMO_PLANIFICACION`: `FIFO` o `PRIORIDADES`.
- `TIEMPO_AGING`: Intervalo en ms para decrementar prioridad en `READY`.
- `LOG_LEVEL`: Nivel de logging (`INFO`, `DEBUG`, etc.).

**`worker.config`**
- `IP_MASTER` / `PUERTO_MASTER`: Dirección del Master.
- `IP_STORAGE` / `PUERTO_STORAGE`: Dirección del Storage.
- `TAM_MEMORIA`: Tamaño total de memoria interna del Worker en bytes.
- `RETARDO_MEMORIA`: Retardo simulado de acceso a memoria en ms.
- `ALGORITMO_REEMPLAZO`: `LRU` o `CLOCK-M`.
- `PATH_QUERIES`: Ruta base de scripts de *queries*.
- `LOG_LEVEL`: Nivel de logging.

**`storage.config` y `superblock.config`**
- `PUERTO_ESCUCHA`: Puerto TCP del Storage.
- `FRESH_START`: `TRUE` (formatea el FS e inicializa `initial_file:BASE`) o `FALSE` (monta FS existente).
- `PUNTO_MONTAJE`: Directorio raíz del *filesystem*.
- `RETARDO_OPERACION` / `RETARDO_ACCESO_BLOQUE`: Retardos simulados en ms.
- `FS_SIZE` / `BLOCK_SIZE` (en `superblock.config`): Tamaño total del FS y tamaño de bloque en bytes.

**`queryControl.config`**
- `IP_MASTER` / `PUERTO_MASTER`: Dirección del Master.
- `LOG_LEVEL`: Nivel de logging.

</details>

---

## Stack Tecnológico

- **Lenguaje:** C (estándar GNU/POSIX)
- **Red y Concurrencia:** BSD Sockets (TCP/IP), `pthread`, mutexes y `select`
- **Criptografía / Hashing:** MD5 (`commons/crypto` / `libcrypto`)
- **Utilidades y Estructuras de Datos:** `so-commons-library` (`t_list`, `t_dictionary`, `t_bitarray`, `t_config`, `t_log`)
- **Build & Tooling:** GNU Make, Bash, VS Code (`tp.code-workspace`)
