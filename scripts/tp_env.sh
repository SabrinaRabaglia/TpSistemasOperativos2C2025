# Sourcear este archivo:  source scripts/tp_env.sh
# Te crea funciones: prueba1 .. prueba7

_tp_repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
_tp_runner="$_tp_repo_root/scripts/tp.sh"

prueba1() { "$_tp_runner" prueba1 "$@"; }
prueba2() { "$_tp_runner" prueba2 "$@"; }
prueba3() { "$_tp_runner" prueba3 "$@"; }
prueba4() { "$_tp_runner" prueba4 "$@"; }
prueba5() { "$_tp_runner" prueba5 "$@"; }
prueba6() { "$_tp_runner" prueba6 "$@"; }
prueba7() { "$_tp_runner" prueba7 "$@"; }

