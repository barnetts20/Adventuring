#!/usr/bin/env bash
# Builds the headless sim + CombatSim harness + tests against the UE Core shim.
#   build.sh <project dir> [out binary]
set -euo pipefail
SHIM="$(cd "$(dirname "$0")" && pwd)"
PROJ="${1:?project dir}"
OUT="${2:-$SHIM/build/simshim}"
OBJ="${OBJ_DIR:-$SHIM/build/obj}"
mkdir -p "$OBJ"
CXX="${CXX:-clang++}"
SRC="$PROJ/Source"
FLAGS=(${EXTRA_FLAGS:-} -std=c++20 -O2 -g0 -w -fno-strict-aliasing -I"$SHIM/include" -I"$SRC/AdventuringSim/Public" -I"$SRC/AdventuringSim/Private" -I"$SRC/AdventuringHarness/Private")
FILES=()
for f in "$SRC"/AdventuringSim/Private/*.cpp "$SRC"/AdventuringHarness/Private/CombatSimCommandlet.cpp "$SRC"/AdventuringHarness/Private/Tests/*.cpp "$SHIM"/src/*.cpp; do
  case "$(basename "$f")" in AdventuringSimModule.cpp|AdventuringHarnessModule.cpp) continue;; esac
  FILES+=("$f")
done
OBJS=()
pids=()
for f in "${FILES[@]}"; do
  o="$OBJ/$(echo "$f" | md5sum | cut -c1-8)_$(basename "$f" .cpp).o"
  OBJS+=("$o")
  if [[ ! -f "$o" || "$f" -nt "$o" || -n "$(find "$SRC" "$SHIM/include" -name '*.h' -newer "$o" -print -quit)" ]]; then
    "$CXX" "${FLAGS[@]}" -c "$f" -o "$o" &
    pids+=($!)
    if (( ${#pids[@]} >= 4 )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
  fi
done
fail=0
for p in "${pids[@]}"; do wait "$p" || fail=1; done
(( fail == 0 )) || { echo "compile failed"; exit 1; }
"$CXX" "${OBJS[@]}" -o "$OUT"
echo "built $OUT"
