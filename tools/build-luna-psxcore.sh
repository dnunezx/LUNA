#!/bin/sh
# Original LUNA code: Danny Nunez (dnunezx) 2026
# Run in a PS2SDK container with the complete LUNA checkout at /workspace.
set -eu

: "${PS2SDK:?PS2SDK must point to the PS2SDK installation}"
workspace="${LUNA_WORKSPACE:-/workspace}"
frontend="${LUNA_FRONTEND:-$workspace/luna}"
core="$workspace/psxcore"
build_dir="${LUNA_BUILD_DIR:-$frontend/build-psxcore}"
emulator_build="${LUNA_EMULATOR_OPTION:-ON}"

python3 "$workspace/tools/fetch-dependencies.py" --root "$workspace" --components psxcore
if [ "$frontend" = "$workspace/luna" ]; then
  python3 "$workspace/tools/fetch-dependencies.py" --root "$workspace" --components mmceman
fi
development=OFF
if [ "${LUNA_PSXCORE_DEVELOPMENT:-OFF}" != OFF ] || [ -n "${LUNA_PSXCORE_RUNTIME_ELF:-}" ]; then
  echo "Development launch tools are local-only; use the local diagnostics rebuild instructions." >&2
  exit 1
fi
if grep -Eq 'collectionArtStats|decodePNGTextureRGBATimed|DPRINTF\(' "$frontend/src/ui/art_cache.c"; then
  echo "Local diagnostic sources are restored; production builds require the clean production sources." >&2
  exit 1
fi
runtime_elf=
igr_return_path="${LUNA_PSXCORE_RETURN_PATH:-mc0:/APP_LUNA/luna.elf}"

if [ ! -f "$core/Makefile" ]; then
  echo "Fetch the pinned PSXCore dependency before building." >&2
  exit 1
fi
mkdir -p "$build_dir"
# Only a completed build publishes provenance; failed updates retain no success stamp.
rm -f "$build_dir/psxcore-build.txt" "$build_dir/psxcore-build.sha256" \
  "$build_dir/psxcore-runtime-bootstrap.sha256"
core_git() { git -c safe.directory="$core" -C "$core" "$@"; }
core_revision="$(core_git rev-parse HEAD)"
core_status="$(core_git status --porcelain)"
if [ -n "$core_status" ]; then
  echo "PSXCore has source changes; build from a clean, pinned revision." >&2
  exit 1
fi
frontend_git() { git -c safe.directory="$workspace" -c safe.directory="$frontend" -C "$frontend" "$@"; }
frontend_revision="$(frontend_git rev-parse HEAD)"
frontend_status="$(frontend_git status --porcelain -- .)"
frontend_dirty=no
if [ -n "$frontend_status" ]; then
  frontend_dirty=yes
fi
if [ ! -e "$PS2SDK/ps2dev.cmake" ]; then
  ln -s ../share/ps2dev.cmake "$PS2SDK/ps2dev.cmake"
fi
if [ ! -f "$PS2SDK/ports/lib/libtiff.a" ] && [ -f "$frontend/build-emulator/libtiff.a" ]; then
  cp "$frontend/build-emulator/libtiff.a" "$PS2SDK/ports/lib/libtiff.a"
fi
sh "$workspace/tools/bootstrap-ps2-libtiff.sh"

# Consume PSXCore's standalone ELF without editing its runtime or SDK modules.
# Build the runtime from the matching checkout for production provenance.
runtime_source=matching-checkout
if [ -z "${NP_BDMA_MODULE_DIR:-}" ]; then
  NP_BDMA_MODULE_DIR="$build_dir/psxcore-drivers"
  sh "$workspace/tools/fetch-psxcore-drivers.sh" "$NP_BDMA_MODULE_DIR"
  export NP_BDMA_MODULE_DIR
fi
storage_dir="$(cd "$build_dir" && pwd)/psxcore-storage"
sh "$workspace/tools/build-psxcore-storage.sh" "$core" "$frontend" "$storage_dir"
make -C "$core" runtime NP_IGR_RETURN=1 NP_CD_SWAP=1 NP_MMCE_READONLY=1 \
  NP_EXTRA_STORAGE_DIR="$storage_dir" NP_MMCE_FILE=1 NP_MMCE_VMC_WRITE=1 \
  NP_MMCE_FILE_MODULE="$storage_dir/mmceman.irx" \
  NP_IGR_RETURN_PATH="$igr_return_path"
runtime_elf="$core/build/runtime/psxcore.elf"
if [ ! -f "$runtime_elf" ]; then
  runtime_elf="$core/build/runtime/psxcore-runtime-bootstrap.elf"
fi
if [ ! -f "$runtime_elf" ]; then
  echo "Standalone PSXCore ELF is missing: $runtime_elf" >&2
  exit 1
fi
cmake -S "$frontend" -B "$build_dir" \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_PRINTF=OFF \
  -DLUNA_EMULATOR_BUILD="$emulator_build" \
  -DLUNA_ENABLE_PSXCORE=ON \
  -DLUNA_PSXCORE_DEVELOPMENT="$development" \
  -DLUNA_PSXCORE_RETURN_PATH="$igr_return_path" \
  -DLUNA_PSXCORE_SOURCE_DIR="$core"
cmake --build "$build_dir" --parallel 2
# Build a host-side integration utility from LUNA's actual production validator.
cc -std=c11 -Wall -Wextra -Werror -I"$frontend/include" -I"$core/include" \
  "$frontend/src/psxcore_transfer.c" "$workspace/tools/validate-psxcore-bootstrap.c" \
  -o "$build_dir/validate-psxcore-bootstrap"
# Both configurations use CMake Release. Only the hardware package drops symbols.
runtime_symbols=retained
if [ "$emulator_build" = OFF ]; then
  runtime_symbols=stripped
fi
python3 "$workspace/tools/stage-psxcore-bootstrap.py" "$runtime_elf" "$build_dir" \
  "$runtime_symbols" "$igr_return_path"
sha256sum "$build_dir/psxcore-runtime-bootstrap.elf" > "$build_dir/psxcore-runtime-bootstrap.sha256"
final_revision="$(core_git rev-parse HEAD)"
final_status="$(core_git status --porcelain)"
if [ "$final_revision" != "$core_revision" ] || [ -n "$final_status" ]; then
  echo "PSXCore changed during the build; rebuild before using these outputs." >&2
  exit 1
fi
compiler_version="$("$PS2DEV/ee/bin/mips64r5900el-ps2-elf-gcc" -dumpfullversion)"
(
  cd "$build_dir"
  sha256sum luna.elf luna_unc.elf psxcore/libpsxcore.a psxcore-runtime-bootstrap.elf > psxcore-build.sha256
  {
    printf 'psxcore_revision=%s\n' "$core_revision"
    printf 'runtime_source=%s\n' "$runtime_source"
    printf 'runtime_symbols=%s\n' "$runtime_symbols"
    if [ "$runtime_source" = matching-checkout ]; then
      printf 'igr_return=ON\ndisc_swapping=ON\nps1_physical_cards=ON\nigr_return_path=%s\n' "$igr_return_path"
    fi
    printf 'frontend_revision=%s\nfrontend_dirty=%s\n' "$frontend_revision" "$frontend_dirty"
    printf 'emulator_build=%s\ndevelopment=%s\n' "$emulator_build" "$development"
    sdk_revision="$(git -c safe.directory="$PS2SDK" -C "$PS2SDK" rev-parse HEAD 2>/dev/null || printf unavailable)"
    printf 'ps2sdk_revision=%s\n' "$sdk_revision"
    printf 'build_image=%s\nbuild_image_id=%s\n' "${LUNA_BUILD_IMAGE:-unspecified}" "${LUNA_BUILD_IMAGE_ID:-unspecified}"
    printf 'ee_compiler_version=%s\n' "$compiler_version"
    printf 'built_utc=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    printf 'verification=build-and-bootstrap-layout-gameplay-pending\n'
  } > psxcore-build.txt.tmp
  mv psxcore-build.txt.tmp psxcore-build.txt
)
echo "Built LUNA and PSXCore $core_revision ($runtime_source); see $build_dir/psxcore-build.txt"
