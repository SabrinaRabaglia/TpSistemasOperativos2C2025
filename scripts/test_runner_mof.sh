#!/bin/bash

# --- Configuración ---
TEST_DIR_NAME="master-of-files-pruebas"
GREEN='\033[0;32m'
RED='\033[0;31m'
NC='\033[0m' # No Color

# --- Validación de Argumentos ---
if [ "$#" -ne 1 ]; then
    echo "Uso: $0 <ruta_al_ejecutable>"
    echo "Ejemplo: $0 ../query_control/bin/query_control"
    exit 1
fi

# --- Lógica de Rutas (Más Robusta) ---
# Encontrar la ruta absoluta del ejecutable que se probará.
if ! EXECUTABLE_PATH=$(realpath "$1"); then
    echo -e "${RED}Error: No se pudo resolver la ruta para '$1'.${NC}"
    exit 1
fi

if [ ! -f "$EXECUTABLE_PATH" ]; then
    echo -e "${RED}Error: El archivo ejecutable '$EXECUTABLE_PATH' no fue encontrado.${NC}"
    exit 1
fi

# Encontrar el directorio donde reside este mismo script.
# Esto es más robusto que `dirname "$0"` y maneja symlinks y otras edge cases.
SOURCE="${BASH_SOURCE[0]}"
while [ -h "$SOURCE" ]; do
  SCRIPT_DIR="$( cd -P "$( dirname "$SOURCE" )" >/dev/null 2>&1 && pwd )"
  SOURCE="$(readlink "$SOURCE")"
  [[ $SOURCE != /* ]] && SOURCE="$SCRIPT_DIR/$SOURCE"
done
SCRIPT_DIR="$( cd -P "$( dirname "$SOURCE" )" >/dev/null 2>&1 && pwd )"

# La carpeta de pruebas debería estar junto al script.
TEST_DIR_PATH="$SCRIPT_DIR/$TEST_DIR_NAME"

if [ ! -d "$TEST_DIR_PATH" ]; then
    echo -e "${RED}Error: El directorio de pruebas '$TEST_DIR_PATH' no fue encontrado.${NC}"
    exit 1
fi

# --- Lógica Principal de Pruebas ---
TEST_FILES=$(find "$TEST_DIR_PATH" -type f ! -name "*.md" ! -name "*.py" | sort)

passed_count=0
failed_count=0
total_count=0

echo "======================================================"
echo "  INICIANDO PRUEBAS DE MASTER OF FILES "
echo "  Ejecutor: $EXECUTABLE_PATH"
echo "======================================================"

for test_file in $TEST_FILES; do
    test_name=$(basename "$test_file")
    total_count=$((total_count + 1))
    
    echo -n "--- Ejecutando prueba: $test_name ... "
    
    output=$(cat "$test_file" | "$EXECUTABLE_PATH" 2>&1)
    exit_code=$?
    
    if [ $exit_code -eq 0 ]; then
        echo -e "${GREEN}PASÓ${NC}"
        passed_count=$((passed_count + 1))
    else
        echo -e "${RED}FALLÓ${NC} (Código de salida: $exit_code)"
        failed_count=$((failed_count + 1))
        echo "----------------- SALIDA -----------------"
        echo "$output"
        echo "------------------------------------------"
    fi
done

echo
echo "========================================="
echo "          RESUMEN DE PRUEBAS           "
echo "========================================="
echo -e "Pruebas ejecutadas: $total_count"
echo -e "Pruebas pasadas:    ${GREEN}$passed_count${NC}"
echo -e "Pruebas fallidas:   ${RED}$failed_count${NC}"
echo "========================================="

if [ $failed_count -gt 0 ]; then
    exit 1
fi
