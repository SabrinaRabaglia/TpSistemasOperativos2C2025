#!/bin/bash

# Script para ejecutar una prueba específica con el algoritmo de PRIORIDADES y AGING.

set -e

echo "Iniciando la prueba de AGING con algoritmo de PRIORIDADES..."
echo

# --- Configuración ---
NUM_WORKERS=2
SCRIPT_DIR=$( cd -- "$( dirname -- "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )
PROJECT_ROOT=$(realpath "$SCRIPT_DIR/..")

MASTER_CONFIG_PATH="$PROJECT_ROOT/master/master.config"
STORAGE_CONFIG_PATH="$PROJECT_ROOT/storage/storage.config"

# --- Limpieza de Logs Previos ---
echo "Limpiando logs de ejecuciones anteriores..."
"$SCRIPT_DIR/clear_logs.sh"
echo


# --- Funciones de Utilidad ---

cleanup() {
    echo -e "\nRestaurando archivos de configuración originales..."
    [ -f "$MASTER_CONFIG_PATH.bak" ] && mv "$MASTER_CONFIG_PATH.bak" "$MASTER_CONFIG_PATH"
    [ -f "$STORAGE_CONFIG_PATH.bak" ] && mv "$STORAGE_CONFIG_PATH.bak" "$STORAGE_CONFIG_PATH"

    echo "Cerrando todos los módulos..."
    # Usamos pkill para encontrar y terminar los procesos por su nombre de ejecutable
    pkill -f "bin/master" || true
    pkill -f "bin/storage" || true
    pkill -f "bin/worker" || true
    echo "Limpieza completada."
    exit 0
}

# Capturar la salida del script (CTRL+C) para limpiar
trap cleanup INT

# --- Modificación de Configuraciones ---

echo "Modificando configuraciones para la prueba..."

# Validar que los archivos de config existen antes de modificarlos
if [ ! -f "$MASTER_CONFIG_PATH" ] || [ ! -f "$STORAGE_CONFIG_PATH" ]; then
    echo "Error: No se encontraron los archivos de configuración 'master.config' o 'storage.config'."
    exit 1
fi

# Hacer backup y modificar el algoritmo del Master
sed -i.bak 's/^\(ALGORITMO_PLANIFICACION\s*=\s*\).*/\1PRIORIDADES/' "$MASTER_CONFIG_PATH"
echo "  - Master: ALGORITMO_PLANIFICACION = PRIORIDADES"

# Hacer backup y modificar el fresh start del Storage
sed -i.bak 's/^\(FRESH_START\s*=\s*\).*/\1false/' "$STORAGE_CONFIG_PATH"
echo "  - Storage: FRESH_START = false"
echo

# --- Detección de Terminal ---

TERMINAL_CMD=""
TERMINAL_TITLE_OPT=""
TERMINAL_EXEC_OPT=""

if command -v gnome-terminal &> /dev/null; then
    TERMINAL_CMD="gnome-terminal"; TERMINAL_TITLE_OPT="--title"; TERMINAL_EXEC_OPT="--"
elif command -v konsole &> /dev/null; then
    TERMINAL_CMD="konsole"; TERMINAL_TITLE_OPT="--title"; TERMINAL_EXEC_OPT="-e"
elif command -v xfce4-terminal &> /dev/null; then
    TERMINAL_CMD="xfce4-terminal"; TERMINAL_TITLE_OPT="--title"; TERMINAL_EXEC_OPT="-e"
elif command -v xterm &> /dev/null; then
    TERMINAL_CMD="xterm"; TERMINAL_TITLE_OPT="-T"; TERMINAL_EXEC_OPT="-e"
fi

if [ -z "$TERMINAL_CMD" ]; then
    echo "Error: No se encontró un emulador de terminal compatible."
    cleanup
    exit 1
fi

# --- Funciones de Ejecución ---

run_module_bg() {
    local module_name="$1"
    local window_title="$2"
    shift 2
    local args="$@"
    local module_dir="$PROJECT_ROOT/$module_name"
    local executable_path="$module_dir/bin/$module_name"

    local command="echo 'Compilando y ejecutando $window_title...'; \
        cd '$module_dir' && make clean && make; \
        if [ -f '$executable_path' ]; then \
            '$executable_path' $args; \
        else \
            echo 'Error: Falló la compilación de $module_name.'; \
        fi; \
        echo 'Este proceso se cerrará cuando finalice la prueba principal.'; sleep 3600"

    if [ "$TERMINAL_EXEC_OPT" == "--" ]; then
        "$TERMINAL_CMD" "$TERMINAL_TITLE_OPT" "$window_title" "$TERMINAL_EXEC_OPT" bash -c "$command" &
    else
        "$TERMINAL_CMD" "$TERMINAL_TITLE_OPT" "$window_title" "$TERMINAL_EXEC_OPT" "bash -c \"$command\"" &
    fi
}

run_query_fg() {
    local script_name="$1"
    local priority="$2"
    local query_path="query_control/src/queries/${script_name}"

    echo "-----------------------------------------------------"
    echo "Ejecutando Query: $script_name con Prioridad: $priority"
    echo "-----------------------------------------------------"

    if [ ! -f "$PROJECT_ROOT/$query_path" ]; then
        echo "ADVERTENCIA: No se encontró el archivo de query 'src/queries/${script_name}' dentro del módulo query_control. Saltando..."
        return
    fi

    (cd "$PROJECT_ROOT/query_control" && \
     ./bin/query_control queryControl.config "src/queries/${script_name}" "$priority")

    echo "Query $script_name finalizada."
}

# --- Ejecución Principal ---

echo "Iniciando módulos base en segundo plano..."
run_module_bg "storage" "Storage" "storage.config"
sleep 2
run_module_bg "master" "Master" "master.config"
sleep 2

echo "Iniciando Workers..."
for i in $(seq 1 $NUM_WORKERS); do
    worker_config="worker${i}.config"
    run_module_bg "worker" "Worker $i" "$worker_config" "$i"
done

echo -e "\nTodos los módulos base están inicializándose. Esperando 5 segundos..."
sleep 5

echo "Compilando Query Control una vez..."
(cd "$PROJECT_ROOT/query_control" && make)
echo

echo "Iniciando la ejecución secuencial de las queries..."
run_query_fg "AGING_1" "4"
run_query_fg "AGING_2" "3"
run_query_fg "AGING_3" "5"
run_query_fg "AGING_4" "1"

echo -e "\n============================================="
echo "Todas las queries han finalizado."
echo "============================================="

# --- Finalización ---
read -p "Presiona Enter para cerrar todos los módulos y finalizar la prueba..."

cleanup