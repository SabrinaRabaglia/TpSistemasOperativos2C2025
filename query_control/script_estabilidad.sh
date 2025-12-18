#!/bin/bash


echo "Empieza prueba de estabilidad"

for N in {1..4}
do
    echo "--- Lanzando lote para AGING_$N ---"
    for i in {1..25}
    do
        # OPCIÓN 1: Si la carpeta 'src' está ahí mismo donde estás parado:
        ./bin/query_control queryControl.config src/queries/AGING_$N 20 &
    done
done

echo "Se lanzaron las 100 instancias."
wait
echo "Fin."