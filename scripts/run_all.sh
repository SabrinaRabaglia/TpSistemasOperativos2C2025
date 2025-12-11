#!/bin/bash

# Script para compilar y ejecutar todos los módulos del sistema en terminales separadas.

set -e

echo "Iniciando la configuración del sistema..."
echo "Módulos a iniciar: 1 Storage, 1 Master, 2 Workers, 4 Query Controls"
echo

# --- Configuración ---
NUM_WORKERS=2
SCRIPT_DIR=$( cd -- "$( dirname -- "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )
PROJECT_ROOT=$(realpath "$SCRIPT_DIR/..")

# Detect available terminal emulator and its specific command syntax
TERMINAL_CMD=""
TERMINAL_TITLE_OPT=""
TERMINAL_EXEC_OPT=""

if command -v gnome-terminal &> /dev/null; then
    TERMINAL_CMD="gnome-terminal"
    TERMINAL_TITLE_OPT="--title"
    TERMINAL_EXEC_OPT="--" # gnome-terminal uses -- to separate options from command
elif command -v konsole &> /dev/null; then
    TERMINAL_CMD="konsole"
    TERMINAL_TITLE_OPT="--title"
    TERMINAL_EXEC_OPT="-e" # konsole uses -e for command execution
elif command -v xfce4-terminal &> /dev/null; then
    TERMINAL_CMD="xfce4-terminal"
    TERMINAL_TITLE_OPT="--title"
    TERMINAL_EXEC_OPT="-e" # xfce4-terminal uses -e
elif command -v xterm &> /dev/null; then
    TERMINAL_CMD="xterm"
    TERMINAL_TITLE_OPT="-T" # xterm uses -T for title
    TERMINAL_EXEC_OPT="-e" # xterm uses -e
fi

if [ -z "$TERMINAL_CMD" ]; then
    echo "Error: No se encontró un emulador de terminal compatible (gnome-terminal, konsole, xfce4-terminal, xterm)."
    echo "Por favor, instala uno o ajusta el script para usar tu emulador de terminal."
    exit 1
fi

# --- Funciones ---

# Función para compilar y ejecutar un módulo en una nueva terminal.
# Argumentos:
#   $1: Nombre del módulo (directorio)
#   $2: Título de la ventana
#   $3+: Argumentos adicionales para el ejecutable
run_module() {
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
            echo 'Error: Falló la compilación de $module_name. No se encontró el ejecutable.'; \
        fi; \
        echo 'Presiona Enter para cerrar esta terminal...'; read" # Keep terminal open after command finishes

    # Execute the command in the detected terminal emulator
    if [ "$TERMINAL_EXEC_OPT" == "--" ]; then # For gnome-terminal
        "$TERMINAL_CMD" "$TERMINAL_TITLE_OPT" "$window_title" "$TERMINAL_EXEC_OPT" bash -c "$command"
    else # For konsole, xfce4-terminal, xterm
        "$TERMINAL_CMD" "$TERMINAL_TITLE_OPT" "$window_title" "$TERMINAL_EXEC_OPT" "bash -c \"$command\""
    fi
}

# --- Ejecución de Módulos ---

echo "Iniciando módulos base..."
run_module "storage" "Storage" "storage.config"
sleep 2

run_module "master" "Master" "master.config"
sleep 2

echo "Iniciando Workers..."
for i in $(seq 1 $NUM_WORKERS); do
    run_module "worker" "Worker $i" "worker.config" "$i"
done
sleep 2

echo "Iniciando Query Controls..."
run_module "query_control" "Query Control 1 (P: 4)" "queryControl.config" "src/queries/FIFO_1.query" "4"
run_module "query_control" "Query Control 2 (P: 3)" "queryControl.config" "src/queries/FIFO_2.query" "3"
run_module "query_control" "Query Control 3 (P: 5)" "queryControl.config" "src/queries/FIFO_3.query" "5"
run_module "query_control" "Query Control 4 (P: 1)" "queryControl.config" "src/queries/FIFO_4.query" "1"

echo
echo "Todos los módulos se han iniciado en ventanas separadas."