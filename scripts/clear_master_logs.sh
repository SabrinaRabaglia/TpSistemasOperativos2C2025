#!/bin/bash

# Este script busca y elimina el archivo de log específico del módulo 'master'.

# Obtenemos la ruta del directorio del script actual y subimos un nivel para encontrar la raíz del proyecto.
PROJECT_ROOT=$(realpath "$(dirname "$0")/..")
MASTER_LOG_FILE="$PROJECT_ROOT/master/master.log"

echo "Buscando el archivo de log del master..."

if [ -f "$MASTER_LOG_FILE" ]; then
    echo "Archivo de log encontrado en '$MASTER_LOG_FILE'. Eliminando..."
    rm -f "$MASTER_LOG_FILE"
    echo "¡Archivo de log del master eliminado exitosamente!"
else
    echo "No se encontró el archivo de log del master. No hay nada que limpiar."
fi