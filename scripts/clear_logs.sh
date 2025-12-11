#!/bin/bash

# Este script busca y elimina el directorio de logs generado por otros scripts.

# Obtenemos la ruta del directorio del script actual y subimos un nivel para encontrar la raíz del proyecto.
PROJECT_ROOT=$(dirname "$0")/..
LOG_DIR="$PROJECT_ROOT/logs"

echo "Buscando el directorio de logs..."

if [ -d "$LOG_DIR" ]; then
    echo "Directorio de logs encontrado en '$LOG_DIR'. Eliminando..."
    rm -rf "$LOG_DIR"
    echo "¡Directorio de logs eliminado exitosamente!"
else
    echo "No se encontró el directorio de logs. No hay nada que limpiar."
fi