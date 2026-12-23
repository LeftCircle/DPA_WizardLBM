#!/usr/bin/env bash
# Run from any directory. Uses the current committed checkout, not dirty files.
set -eo pipefail
usage() {
  echo "Usage: bash $0 HOUDINI_INSTALL [--demo OUTPUT.hip [demo options]]"
}
if [[ ${1:-} == --help ]]; then
  usage
  exit 0
fi
if (( $# < 1 )); then
  usage >&2
  exit 2
fi
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
install=$(cd "$1" && pwd -P)
shift
demo=0
if (( $# )); then
  if [[ "$1" != --demo || $# -lt 2 ]]; then
    usage >&2
    exit 2
  fi
  demo=1
  shift
fi
scratch=$(mktemp -d "${TMPDIR:-/tmp}/wizardlbm.XXXXXX")
printf 'Scratch directory: %s\n' "$scratch"
mkdir -p "$scratch/source" "$scratch/plugins/dso"
git -C "$repo" archive HEAD | tar -xf - -C "$scratch/source"

# Some versions of houdini_setup assume errexit is off during setup.
saved_pwd=$PWD
cd "$install"
set +e
source ./houdini_setup
setup_status=$?
set -e
cd "$saved_pwd"
if (( setup_status != 0 )); then
  printf 'houdini_setup failed (%s)\n' "$setup_status" >&2
  exit "$setup_status"
fi
: "${HFS:?houdini_setup did not set HFS}"
test -f "$HFS/toolkit/cmake/HoudiniConfig.cmake"
export HOUDINI_USER_PREF_DIR="$scratch/houdini__HVER__"
export HOUDINI_PATH="$scratch/plugins:&"
export HOUDINI_DSO_ERROR=2
export OMP_NUM_THREADS="${OMP_NUM_THREADS:-4}"

# Redirect just the disposable copy: an out-of-tree build alone is not isolation.
cmake_file="$scratch/source/CMakeLists.txt"
for target in SOP_LBM SIM_LBM; do
  grep -Fq "houdini_configure_target($target)" "$cmake_file" ||
    { echo "Expected HDK target hook not found: $target" >&2; exit 1; }
  sed -i 's/houdini_configure_target('"$target"')/houdini_configure_target('"$target"' INSTDIR "${DPALBM_TEST_DSO_DIR}")/' "$cmake_file"
done
cmake -S "$scratch/source" -B "$scratch/build" \
  -DDPALBM_BUILD_VIEWER=OFF -DDPALBM_BUILD_HDK=ON -DBUILD_TESTING=OFF \
  -DHoudini_DIR="$HFS/toolkit/cmake" -DDPALBM_TEST_DSO_DIR="$scratch/plugins/dso"
cmake --build "$scratch/build" --target SOP_LBM SIM_LBM --parallel "${JOBS:-4}"
if (( demo )); then
  "$HFS/bin/hython" "$scratch/source/examples/houdini/periodic_velocity_surface.py" \
    "$@" --scene-path-file "$scratch/demo_path.txt"
  IFS= read -r scene < "$scratch/demo_path.txt"
  launcher="$scratch/launch_velocity_demo.sh"
  {
    printf '#!/usr/bin/env bash\n'
    printf 'cd %q && source ./houdini_setup || exit 1\n' "$install"
    printf 'export HOUDINI_USER_PREF_DIR=%q\n' "$HOUDINI_USER_PREF_DIR"
    printf 'export HOUDINI_PATH=%q\n' "$HOUDINI_PATH"
    printf 'export OMP_NUM_THREADS=%q\n' "$OMP_NUM_THREADS"
    printf 'exec %q %q\n' "$HFS/bin/houdini" "$scene"
  } > "$launcher"
  printf 'Open the demo with its isolated plug-ins: bash %q\n' "$launcher"
  exit 0
fi
runner="$scratch/source/examples/houdini/periodic_d2q9_smoke.py"
"$HFS/bin/hython" "$runner" "$scratch/periodic_equilibrium.hip" --equilibrium
"$HFS/bin/hython" "$runner" "$scratch/periodic_seeded.hip"
printf '\nPASS: equilibrium and seeded Houdini smoke scenes in %s\n' "$scratch"
cat <<EOF
To inspect using the same plug-ins:
HOUDINI_USER_PREF_DIR="$HOUDINI_USER_PREF_DIR" HOUDINI_PATH="$HOUDINI_PATH" "$HFS/bin/houdini"
EOF
