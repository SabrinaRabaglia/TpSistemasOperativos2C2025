#!/usr/bin/env bash
set -euo pipefail

# ====== RUTAS BASE (templates actuales) ======
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

MASTER_TMPL="$REPO_ROOT/master/master.config"
QC_TMPL="$REPO_ROOT/query_control/queryControl.config"
STORAGE_TMPL="$REPO_ROOT/storage/storage.config"
WORKER_TMPL="$REPO_ROOT/worker/worker.config"

# ====== SALIDA ======
OUTDIR="${1:-$REPO_ROOT/configs_pruebas}"

# ====== HELPERS ======
die() { echo "ERROR: $*" >&2; exit 1; }

require_file() {
  [[ -f "$1" ]] || die "No existe el archivo: $1"
}

# Actualiza un .config "KEY=VALUE" usando template:
# - Reemplaza keys existentes
# - Agrega keys nuevas al final si no estaban
# - Preserva líneas vacías/comentarios
write_config_from_template() {
  local template="$1"
  local out="$2"
  shift 2
  local -a overrides=("$@")

  local tmp
  tmp="$(mktemp)"
  for kv in "${overrides[@]}"; do
    echo "$kv" >> "$tmp"
  done

  mkdir -p "$(dirname "$out")"

  awk '
    function parse_kv(line,   p,k,v) {
      p = index(line, "=")
      if (p == 0) return 0
      k = substr(line, 1, p-1)
      v = substr(line, p+1)
      gsub(/^[ \t]+|[ \t]+$/, "", k)
      return 1
    }
    NR==FNR {
      if (parse_kv($0)) {
        p=index($0,"=")
        k=substr($0,1,p-1); v=substr($0,p+1)
        gsub(/^[ \t]+|[ \t]+$/, "", k)
        ov[k]=v
        used[k]=0
      }
      next
    }
    {
      line=$0
      # comentarios o vacías
      if (line ~ /^[ \t]*#/ || line ~ /^[ \t]*$/) {
        print line
        next
      }
      if (parse_kv(line)) {
        p=index(line,"=")
        k=substr(line,1,p-1)
        gsub(/^[ \t]+|[ \t]+$/, "", k)
        if (k in ov) {
          print k "=" ov[k]
          used[k]=1
        } else {
          print line
        }
      } else {
        print line
      }
    }
    END {
      # Append keys que no estaban en el template
      for (k in ov) {
        if (used[k]==0) print k "=" ov[k]
      }
    }
  ' "$tmp" "$template" > "$out"

  rm -f "$tmp"
}

write_superblock() {
  local out="$1"
  mkdir -p "$(dirname "$out")"
  cat > "$out" <<EOF
FS_SIZE=65536
BLOCK_SIZE=16
EOF
}

# ====== VALIDACIONES ======
require_file "$MASTER_TMPL"
require_file "$QC_TMPL"
require_file "$STORAGE_TMPL"
require_file "$WORKER_TMPL"

# ====== INPUT DE IPS ======
read -rp "IP del Master (ej: 10.0.0.10): " IP_MASTER
read -rp "IP del Storage (ej: 10.0.0.11): " IP_STORAGE

if [[ -z "${IP_MASTER// }" ]]; then die "IP_MASTER vacía"; fi
if [[ -z "${IP_STORAGE// }" ]]; then die "IP_STORAGE vacía"; fi

echo
echo "Generando configs en: $OUTDIR"
echo "Usando templates:"
echo "  - $MASTER_TMPL"
echo "  - $QC_TMPL"
echo "  - $STORAGE_TMPL"
echo "  - $WORKER_TMPL"
echo

# ====== FUNCIONES DE GENERACIÓN ======
gen_common_qc() {
  local dir="$1"
  write_config_from_template "$QC_TMPL" "$dir/queryControl.config" \
    "IP_MASTER=$IP_MASTER" \
    "LOG_LEVEL=INFO"
}

gen_master() {
  local dir="$1"
  local algoritmo="$2"
  local aging="$3"
  write_config_from_template "$MASTER_TMPL" "$dir/master.config" \
    "ALGORITMO_PLANIFICACION=$algoritmo" \
    "TIEMPO_AGING=$aging" \
    "LOG_LEVEL=INFO"
}

gen_storage() {
  local dir="$1"
  local ret_op="$2"
  local ret_blk="$3"
  local fresh="$4"
  write_config_from_template "$STORAGE_TMPL" "$dir/storage.config" \
    "RETARDO_OPERACION=$ret_op" \
    "RETARDO_ACCESO_BLOQUE=$ret_blk" \
    "FRESH_START=$fresh" \
    "LOG_LEVEL=INFO"
  write_superblock "$dir/superblock.config"
}

gen_worker() {
  local dir="$1"
  local name="$2"          # worker1, worker2...
  local tam="$3"
  local ret="$4"
  local repl="$5"
  write_config_from_template "$WORKER_TMPL" "$dir/$name.config" \
    "IP_MASTER=$IP_MASTER" \
    "IP_STORAGE=$IP_STORAGE" \
    "TAM_MEMORIA=$tam" \
    "RETARDO_MEMORIA=$ret" \
    "ALGORITMO_REEMPLAZO=$repl" \
    "LOG_LEVEL=INFO"
}

# ====== CASOS (según PDF de pruebas) ======
# 1) Prueba Planificación - etapa FIFO (FRESH_START=TRUE)
PLAN_FIFO="$OUTDIR/01_planificacion_fifo"
mkdir -p "$PLAN_FIFO"
gen_common_qc "$PLAN_FIFO"
gen_master "$PLAN_FIFO" "FIFO" "500"
gen_storage "$PLAN_FIFO" "25" "25" "TRUE"
gen_worker "$PLAN_FIFO" "worker1" "1024" "50" "LRU"
gen_worker "$PLAN_FIFO" "worker2" "1024" "50" "CLOCK-M"

# 1b) Prueba Planificación - etapa PRIORIDADES (según actividad: cambiar a PRIORIDADES y FRESH_START=FALSE)
PLAN_AGING="$OUTDIR/02_planificacion_prioridades_aging"
mkdir -p "$PLAN_AGING"
gen_common_qc "$PLAN_AGING"
gen_master "$PLAN_AGING" "PRIORIDADES" "500"
gen_storage "$PLAN_AGING" "25" "25" "FALSE"
gen_worker "$PLAN_AGING" "worker1" "1024" "50" "LRU"
gen_worker "$PLAN_AGING" "worker2" "1024" "50" "CLOCK-M"

# 2) Prueba Memoria Worker - CLOCK-M
MEM_C="$OUTDIR/03_memoria_worker_clock-m"
mkdir -p "$MEM_C"
gen_common_qc "$MEM_C"
gen_master "$MEM_C" "FIFO" "0"
gen_storage "$MEM_C" "50" "50" "FALSE"
gen_worker "$MEM_C" "worker" "48" "25" "CLOCK-M"

# 2b) Prueba Memoria Worker - LRU (segunda corrida)
MEM_L="$OUTDIR/04_memoria_worker_lru"
mkdir -p "$MEM_L"
gen_common_qc "$MEM_L"
gen_master "$MEM_L" "FIFO" "0"
gen_storage "$MEM_L" "50" "50" "FALSE"
gen_worker "$MEM_L" "worker" "48" "25" "LRU"

# 3) Prueba Errores
ERR="$OUTDIR/05_errores"
mkdir -p "$ERR"
gen_common_qc "$ERR"
gen_master "$ERR" "FIFO" "0"
gen_storage "$ERR" "50" "50" "FALSE"
gen_worker "$ERR" "worker" "256" "25" "LRU"

# 4) Prueba Storage
ST="$OUTDIR/06_storage"
mkdir -p "$ST"
gen_common_qc "$ST"
gen_master "$ST" "PRIORIDADES" "0"
gen_storage "$ST" "50" "50" "FALSE"
gen_worker "$ST" "worker" "128" "25" "LRU"

# 5) Prueba Estabilidad General
EST="$OUTDIR/07_estabilidad_general"
mkdir -p "$EST"
gen_common_qc "$EST"
gen_master "$EST" "PRIORIDADES" "25"
gen_storage "$EST" "100" "10" "FALSE"
gen_worker "$EST" "worker1" "128" "10" "LRU"
gen_worker "$EST" "worker2" "256" "5"  "CLOCK-M"
gen_worker "$EST" "worker3" "64"  "15" "CLOCK-M"
gen_worker "$EST" "worker4" "96"  "15" "LRU"
gen_worker "$EST" "worker5" "160" "10" "LRU"
gen_worker "$EST" "worker6" "192" "15" "CLOCK-M"
write_superblock "$EST/superblock.config"

echo
echo "OK. Configs generadas."
echo "Carpetas creadas:"
ls -1 "$OUTDIR" | sed 's/^/  - /'
echo
echo "Nota: estos configs NO cambian tus archivos originales; sólo generan copias por prueba."

