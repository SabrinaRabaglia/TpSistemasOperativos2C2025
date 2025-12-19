#!/usr/bin/env bash
set -euo pipefail

# --- detectar repo root (funciona lo ejecutes desde donde lo ejecutes) ---
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

CONFIGS_ROOT="$REPO_ROOT/configs_pruebas"

die() { echo "ERROR: $*" >&2; exit 1; }

# Mapeo: pruebaN -> carpeta configs_pruebas/XX_...
case "${1:-}" in
  prueba1) TEST_DIR="$CONFIGS_ROOT/01_planificacion_fifo" ;;
  prueba2) TEST_DIR="$CONFIGS_ROOT/02_planificacion_prioridades_aging" ;;
  prueba3) TEST_DIR="$CONFIGS_ROOT/03_memoria_worker_clock-m" ;;
  prueba4) TEST_DIR="$CONFIGS_ROOT/04_memoria_worker_lru" ;;
  prueba5) TEST_DIR="$CONFIGS_ROOT/05_errores" ;;
  prueba6) TEST_DIR="$CONFIGS_ROOT/06_storage" ;;
  prueba7) TEST_DIR="$CONFIGS_ROOT/07_estabilidad_general" ;;
  *)
    die "Uso: $0 prueba1|prueba2|... <master|storage|workerN|qc> [args...]"
    ;;
esac

shift # consumimos pruebaN

[[ -d "$TEST_DIR" ]] || die "No existe el directorio de configs: $TEST_DIR (¿corriste generar_configs_pruebas.sh?)"

MOD="${1:-}"
shift || true

run_master() {
  local bin="$REPO_ROOT/master/bin/master"
  local cfg="$TEST_DIR/master.config"
  [[ -x "$bin" ]] || die "No existe/ejecutable: $bin (¿compilaste master?)"
  [[ -f "$cfg" ]] || die "No existe config: $cfg"
  cd "$REPO_ROOT/master"
  exec ./bin/master "$cfg"
}

run_storage() {
  local bin="$REPO_ROOT/storage/bin/storage"
  local cfg="$TEST_DIR/storage.config"
  [[ -x "$bin" ]] || die "No existe/ejecutable: $bin (¿compilaste storage?)"
  [[ -f "$cfg" ]] || die "No existe config: $cfg"
  cd "$REPO_ROOT/storage"
  exec ./bin/storage "$cfg"
}

run_worker() {
  local worker_name="$1"  # worker1, worker2...
  local id="${worker_name#worker}" # 1,2,...
  [[ "$id" =~ ^[0-9]+$ ]] || die "Worker inválido: $worker_name (usar worker1, worker2, ...)"

  local bin="$REPO_ROOT/worker/bin/worker"
  [[ -x "$bin" ]] || die "No existe/ejecutable: $bin (¿compilaste worker?)"

  # Config esperada: workerN.config.
  # Si tu prueba generó solo "worker.config", lo usamos como fallback (ID 1).
  local cfg1="$TEST_DIR/${worker_name}.config"
  local cfg_fallback="$TEST_DIR/worker.config"

  local cfg=""
  if [[ -f "$cfg1" ]]; then
    cfg="$cfg1"
  elif [[ -f "$cfg_fallback" && "$id" == "1" ]]; then
    cfg="$cfg_fallback"
  else
    die "No existe config para $worker_name en $TEST_DIR (busqué $cfg1 y fallback $cfg_fallback)"
  fi

  cd "$REPO_ROOT/worker"
  exec ./bin/worker "$cfg" "$id"
}

run_qc() {
  local bin="$REPO_ROOT/query_control/bin/query_control"
  local cfg="$TEST_DIR/queryControl.config"
  [[ -x "$bin" ]] || die "No existe/ejecutable: $bin (¿compilaste query_control?)"
  [[ -f "$cfg" ]] || die "No existe config: $cfg"

  # Uso real:
  # ./bin/query_control queryControl.config <ruta_query> <id_query>
  local query_path="${1:-}"
  local qid="${2:-}"
  [[ -n "$query_path" ]] || die "Falta ruta de query. Ej: prueba1 qc src/queries/AGING_4 1"
  [[ -n "$qid" ]] || die "Falta id de query. Ej: prueba1 qc src/queries/AGING_4 1"

  cd "$REPO_ROOT/query_control"
  exec ./bin/query_control "$cfg" "$query_path" "$qid"
}

case "$MOD" in
  master)   run_master ;;
  storage)  run_storage ;;
  qc|query_control) run_qc "$@" ;;
  worker*)  run_worker "$MOD" ;;
  *)
    die "Módulo inválido: '$MOD'. Usá: master | storage | worker1..worker6 | qc"
    ;;
esac

