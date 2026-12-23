#!/usr/bin/env bash
# Reuse a same-version isolated build from run_periodic_smoke.sh.
set -eo pipefail
usage() {
  echo "Usage: bash $0 HOUDINI_INSTALL SMOKE_SCRATCH_DIR [lifecycle runner arguments]"
}
if [[ ${1:-} == --help ]]; then
  usage
  exit 0
fi
if (( $# < 2 )); then
  usage >&2
  exit 2
fi
runner=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/periodic_d2q9_lifecycle.py
install=$(cd "$1" && pwd -P)
scratch=$(cd "$2" && pwd -P)
shift 2
if [[ ! -d "$scratch/plugins/dso" || ! -f "$runner" ]]; then
  echo "Expected built smoke plug-ins at $scratch/plugins/dso and the lifecycle runner." >&2
  exit 2
fi
cd "$install"
set +e
source ./houdini_setup
setup_status=$?
set -e
if (( setup_status != 0 )); then exit "$setup_status"; fi
: "${HFS:?houdini_setup did not set HFS}"
export HOUDINI_USER_PREF_DIR="$scratch/houdini__HVER__"
export HOUDINI_PATH="$scratch/plugins:&"
export HOUDINI_DSO_ERROR=2
export OMP_NUM_THREADS="${OMP_NUM_THREADS:-4}"
# Preserve the caller's working directory for relative cache/output arguments.
cd - >/dev/null
exec "$HFS/bin/hython" "$runner" "$@"
