#!/bin/bash

run_remote_command() {
    local ip_addr="$1"
    local ssh_user="$2"
    local command="$3"
    
    echo "Ejecutando en $ssh_user@$ip_addr: $command"
    ssh -T "$ssh_user@$ip_addr" "$command"
    return $?
}

main() {
    read -p "Ingrese nombre de prueba: " TEST_NAME
    read -p "Ingrese tamaño de proceso (para Kernel): " PROC_SIZE
    
    declare -a MODULE_INPUTS
    declare -A unique_ips_set
    
    echo "Asignación de modules:"
    echo "  Formato: IP:MODULO[:ID] (ej: 192.168.1.1:cpu:1, 192.168.1.2:io:DISCO, 1.168:kernel, 3.123:memoria)"
    echo "  modules disponibles: kernel, memoria, cpu, io"
    echo "  IDs requeridos para cpu/io"
    
    while true; do
        read -p "Ingrese IP y rol (o 'fin' para terminar): " input
        [ "$input" == "fin" ] && break
        MODULE_INPUTS+=("$input")
    done

    KERNEL_IP=""
    MEMORIA_IP=""

    for input in "${MODULE_INPUTS[@]}"; do
        IFS=':' read -r ip module id <<< "$input"
        
        if [[ "$ip" =~ ^[0-9]{1,3}\.[0-9]{1,3}$ ]]; then
            ip="192.168.$ip"
        fi

        if [[ ! "$ip" =~ ^[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}$ ]]; then
            echo "Error | IP inválida: $ip"
            exit 1
        fi

        if ! [[ "$module" =~ ^(kernel|memoria|cpu|io)$ ]]; then
            echo "Error | Modulo inválido: $module"
            exit 1
        fi

        if [[ "$module" == "cpu" || "$module" == "io" ]] && [[ -z "$id" ]]; then
            echo "Error | Se requiere ID para $module"
            exit 1
        fi

        unique_ips_set["$ip"]=1

        [ "$module" == "kernel" ] && KERNEL_IP="$ip"
        [ "$module" == "memoria" ] && MEMORIA_IP="$ip"
    done

    [ -z "$KERNEL_IP" ] && echo "Error | No se especificó Kernel" && exit 1
    [ -z "$MEMORIA_IP" ] && echo "Error | No se especificó Memoria" && exit 1

    local -a UNIQUE_IPS=("${!unique_ips_set[@]}")

    SSH_USERNAME="utnso"
    PUBLIC_REPO_URL="https://github.com/sisoputnfrba/so-commons-library"
    TP_REPO_NAME="TU_NOMBRE_GRUPO"
    GITHUB_USERNAME="TU_USUARIO_DE_GITHUB"
    PAT="TU_PERSONAL_ACCESS_TOKEN"

    if [ "$GITHUB_USERNAME" == "TU_USUARIO_DE_GITHUB" ] || [ "$PAT" == "TU_PERSONAL_ACCESS_TOKEN" ] || [ "$TP_REPO_NAME" == "TU_NOMBRE_GRUPO"  ]; then
        echo "Error: Configura tu usuario de GitHub, tu Personal Access Token (PAT) y el nombre de tu grupo en el script."
        exit 1
    fi
    
    PRIVATE_REPO_URL="https://${GITHUB_USERNAME}:${PAT}@github.com/sisoputnfrba/${TP_REPO_NAME}.git"

    echo -e "\n==== Realizando configuración inicial en VMs únicas ===="
    for ip in "${UNIQUE_IPS[@]}"; do
        echo -e "\n--- Configurando $ip (inicial) ---"
        INITIAL_SETUP_COMMAND="
            git clone $PUBLIC_REPO_URL || true && \
            cd so-commons-library && \
            echo \"utnso\" | sudo -S make install || true && \
            cd .. && \
            git clone $PRIVATE_REPO_URL || true
        "
        run_remote_command "$ip" "$SSH_USERNAME" "$INITIAL_SETUP_COMMAND"
        if [ $? -ne 0 ]; then
            echo "Advertencia: La configuración inicial en $ip falló o encontró errores. Continuando..."
            exit 1
        else
            echo "Configuración inicial completada en $ip."
        fi
    done

    echo -e "\n==== Configurando y compilando módulos ===="
    for input in "${MODULE_INPUTS[@]}"; do
        IFS=':' read -r ip module id <<< "$input"
        
        if [[ "$ip" =~ ^[0-9]{1,3}\.[0-9]{1,3}$ ]]; then
            ip="192.168.$ip"
        fi

        echo -e "\n--- Procesando $module:$id en $ip ---"
        
        local MODULE_COMMAND="cd $TP_REPO_NAME && "
        
        case "$module" in
            kernel)
                MODULE_COMMAND+="cd kernel && chmod +x ./kernel.sh && ./kernel.sh $TEST_NAME $PROC_SIZE -c=IP_MEMORIA=$MEMORIA_IP"
                ;;
            memoria)
                MODULE_COMMAND+="cd memoria && chmod +x ./memoria.sh && ./memoria.sh $TEST_NAME"
                ;;
            cpu)
                MODULE_COMMAND+="cd cpu && chmod +x ./cpu.sh && ./cpu.sh $TEST_NAME $id -c=IP_KERNEL=$KERNEL_IP -c=IP_MEMORIA=$MEMORIA_IP"
                ;;
            io)
                MODULE_COMMAND+="cd io && chmod +x ./io.sh && ./io.sh -c=IP_KERNEL=$KERNEL_IP"
                ;;
        esac

        run_remote_command "$ip" "$SSH_USERNAME" "$MODULE_COMMAND"
        if [ $? -ne 0 ]; then
            echo "Error: Falló la configuración del módulo $module:$id en $ip."
            exit 1
        else
            echo "Módulo $module:$id configurado y ejecutado en $ip."
        fi
    done

    echo -e "\n=== Resumen de configuración ==="
    echo "Prueba: $TEST_NAME"
    echo "Tamaño proceso: $PROC_SIZE"
    echo "Kernel: $KERNEL_IP"
    echo "Memoria: $MEMORIA_IP"
    echo -e "\nVMs y modules Asignados:"
    for input in "${MODULE_INPUTS[@]}"; do
        IFS=':' read -r ip module id <<< "$input"
        if [[ "$ip" =~ ^[0-9]{1,3}\.[0-9]{1,3}$ ]]; then
            ip="192.168.$ip"
        fi
        echo "  $ip: $module${id:+:$id}"
    done
}

main
