#!/usr/bin/env bash
# ESPHome clang-tidy integration, inspired by
# https://github.com/esphome/esphome/blob/dev/script/clang-tidy
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"
cd "$REPO_ROOT"

# Optional CI shard (see "Optional shard" below), checked before the minutes-long compile-database build.
SHARD_INDEX=""
SHARD_COUNT=""
if [ -n "${CLANG_TIDY_SHARD:-}" ]; then
  if ! [[ "$CLANG_TIDY_SHARD" =~ ^([0-9]+)/([0-9]+)$ ]] || [ "${BASH_REMATCH[1]}" -lt 1 ] ||
     [ "${BASH_REMATCH[1]}" -gt "${BASH_REMATCH[2]}" ]; then
    echo "ERROR: CLANG_TIDY_SHARD must be <index>/<count> with 1 <= index <= count, got '$CLANG_TIDY_SHARD'"
    exit 1
  fi
  SHARD_INDEX=${BASH_REMATCH[1]}
  SHARD_COUNT=${BASH_REMATCH[2]}
fi

# Config file to build (default: stable test config)
CONFIG_FILE="${1:-config/tests/test-esp32-esp-idf.yaml}"
# Container path: host's config/... maps to /config/...
CONTAINER_CONFIG="/${CONFIG_FILE}"

# Extract device_name from YAML substitutions
DEVICE_NAME=$(grep 'device_name:' "$CONFIG_FILE" | head -1 | cut -d: -f2- | sed "s/['\"]//g" | xargs)
if [ -z "$DEVICE_NAME" ]; then
  echo "ERROR: Could not extract device_name from $CONFIG_FILE"
  exit 1
fi
echo "==> Using device_name: $DEVICE_NAME"

# Build directory. compile_commands.json comes from ESP-IDF's own CMake build (it sets
# CMAKE_EXPORT_COMPILE_COMMANDS on by default), not from a separate `pio -t compiledb` step —
# current pioarduino ESP-IDF builds no longer scaffold a platformio.ini project file for `pio`
# to operate on, so that used to be the approach but now fails with NotPlatformIOProjectError.
CONFIG_DIR=$(dirname "$CONFIG_FILE")
BUILD_DIR="${CONFIG_DIR}/.esphome/build/${DEVICE_NAME}"
COMPILE_DB="${BUILD_DIR}/build/compile_commands.json"
RAW_DB="build/clang-tidy/compile_commands.raw.json"
FILTERED_DB="build/clang-tidy/compile_commands.json"
COMPONENT_DIR="$REPO_ROOT/components/home_io_control"
GENERATED_COMPONENT_PREFIX="src/esphome/components/home_io_control/"

# Ubuntu's clang build lists an Xtensa backend but does not accept the ESP-IDF
# Xtensa target triple. A generic 32-bit target keeps pointer-width diagnostics
# in ESP-IDF headers consistent with ESP32 while clang-tidy analyzes our code.
TARGET_TRIPLE="${CLANG_TIDY_TARGET:-i386-pc-linux-gnu}"

mkdir -p "$(dirname "$FILTERED_DB")"

# Catch a stale/half-regenerated build cache before it turns into a confusing missing-vtable
# link error further down (see scripts/check-build-cache.py for the full story).
python3 "$SCRIPT_DIR/check-build-cache.py" --clean

# Build inside Docker if compile_commands.json is missing or older than the config or the component's code
# generation (components/home_io_control/*.py): either can change the build flags (the frame-log pass depends
# on its -D switch, codegen sets others), and a database from before the change would analyze the old flags
# without a word. The touch marks a rebuild that left the database unchanged as current.
database_is_stale() {
  [ ! -f "$COMPILE_DB" ] && return 0
  [ "$CONFIG_FILE" -nt "$COMPILE_DB" ] && return 0
  local codegen
  for codegen in "$COMPONENT_DIR"/*.py; do
    [ "$codegen" -nt "$COMPILE_DB" ] && return 0
  done
  return 1
}
if database_is_stale; then
  echo "==> Building $CONTAINER_CONFIG inside Docker..."
  docker compose run --rm esphome compile "$CONTAINER_CONFIG"
  # The database is root-owned (written through the container's bind mount), so touch it from there too.
  docker compose run --rm --entrypoint touch esphome "/${COMPILE_DB#./}"
fi

# ESPHome's generated api/proto.h makes ProtoMessage's destructor public only under
# `#ifndef USE_HOST`, specifically so value-initializing std::array<DeviceInfo, N> members
# (e.g. api_pb2.h's DeviceInfoResponse::devices, added by this project's `esphome: devices:`
# usage) doesn't hit a "protected destructor" error under clang -- but that guard only covers
# ESPHome's own host-target test builds, not this script's clang-substituted-for-gcc analysis of
# an ESP32-target build. Extend the guard to also honor CLANG_TIDY, matching the macro name
# ESPHome's own components/spi/spi.h already uses for the same kind of clang-only concession, and
# define it below (only for this analysis pass -- never for the real GCC/ESP-IDF firmware build).
PROTO_H="$BUILD_DIR/src/esphome/components/api/proto.h"
if [ -f "$PROTO_H" ]; then
  # Written root-owned by the esphome container's bind mount -- a host-side `sed -i` can't write
  # there (it errors on the temp file it needs to create alongside it), so patch it from inside
  # the same container instead.
  CONTAINER_PROTO_H="/${PROTO_H#./}"
  docker compose run --rm --entrypoint sh esphome -c \
    "sed -i 's/^#ifndef USE_HOST\$/#if !defined(USE_HOST) \&\& !defined(CLANG_TIDY)/' '$CONTAINER_PROTO_H'"
fi

# Derive the toolchain root from whichever compiler this build actually used, rather than
# hardcoding a path: pioarduino has relocated the xtensa-esp-elf toolchain's install location
# more than once (config/.pio/packages/ -> config/.pio/tools/ -> config/.esphome/idf/tools/
# xtensa-esp-elf/<version>/), and a stale hardcoded path here used to silently degrade to
# clang-tidy running with no toolchain headers at all (missing -isystem dirs just get skipped
# below) instead of failing loudly.
# The compiler is named after the chip (xtensa-esp32-elf-g++, xtensa-esp32s3-elf-g++); both ship in one toolchain.
COMPILER_PATH=$(grep -m1 -oE '/[^"[:space:]]*xtensa-esp32[a-z0-9]*-elf-g\+\+' "$COMPILE_DB" || true)
if [ -z "$COMPILER_PATH" ]; then
  echo "ERROR: Could not find an xtensa-esp32*-elf-g++ compiler in $COMPILE_DB"
  exit 1
fi
TOOLCHAIN_PKG_ROOT="$REPO_ROOT${COMPILER_PATH%/bin/*}"
CHIP_DIR=$(basename "$COMPILER_PATH" | sed -e 's/^xtensa-//' -e 's/-elf-g++$//')
XTENSA_TOOLCHAIN="$TOOLCHAIN_PKG_ROOT/xtensa-esp-elf"
PICOLIBC_TOOLCHAIN="$TOOLCHAIN_PKG_ROOT/picolibc/xtensa-esp-elf"
if [ ! -d "$XTENSA_TOOLCHAIN" ]; then
  echo "ERROR: Resolved toolchain root does not exist: $TOOLCHAIN_PKG_ROOT"
  echo "       (derived from compiler path $COMPILER_PATH in $COMPILE_DB)"
  exit 1
fi

# ESP-IDF's ninja build passes some C++ flags via a compiler response file (@"path") instead of
# inline on the command line. Inline its content below — both because clang (run on the host)
# can't resolve a container-only path, and so the GCC-specific-flag filtering that follows can
# see and strip flags like -mlongcalls that live inside it instead of on the command line.
# Match specifically on "cxxflags": the database also has a separate "cflags" response file used
# by plain-C translation units elsewhere in the tree, which isn't the one our .cpp files use.
RESPONSE_FILE_CONTAINER_PATH=$(grep -m1 -oE '@\\"[^\\]*cxxflags\\"' "$COMPILE_DB" | sed -e 's/^@\\"//' -e 's/\\"$//' || true)
RESPONSE_FILE_INLINE_EXPR="s/PLACEHOLDER_NEVER_MATCHES//"
USES_PICOLIBC_SPECS=0
if [ -n "$RESPONSE_FILE_CONTAINER_PATH" ]; then
  RESPONSE_FILE_HOST_PATH="$REPO_ROOT$RESPONSE_FILE_CONTAINER_PATH"
  if [ -f "$RESPONSE_FILE_HOST_PATH" ]; then
    # The flags are pasted into a JSON string, so a double quote in the file must reach it escaped. Newer ESP-IDF
    # writes `"-specs=.../picolibc.specs"` there, quoted: a GCC driver option (its C library's spec file) that clang
    # does not take, so it is dropped first, and any other quote is escaped as `\"`.
    RESPONSE_FILE_FLAGS=$(tr '\n' ' ' < "$RESPONSE_FILE_HOST_PATH" | sed -E -e 's/"?-specs=[^" ]*"?//g' -e 's/"/\\\\\\"/g')
    grep -q -- '-specs=[^" ]*picolibc\.specs' "$RESPONSE_FILE_HOST_PATH" && USES_PICOLIBC_SPECS=1
    RESPONSE_FILE_INLINE_EXPR="s|@\\\\\"${RESPONSE_FILE_CONTAINER_PATH}\\\\\"|${RESPONSE_FILE_FLAGS}|g"
  fi
fi

# Filter GCC-specific flags clang can't handle
echo "==> Filtering compile_commands.json -> $RAW_DB"
sed -e "$RESPONSE_FILE_INLINE_EXPR" \
    -e 's/ -mlongcalls//g' \
    -e 's/ -fno-tree-switch-conversion//g' \
    -e 's/ -fstrict-volatile-bitfields//g' \
    -e 's/ -freorder-blocks//g' \
    -e 's/ -fno-jump-tables//g' \
    -e 's/ -mno-target-align//g' \
    -e 's/ -Winvalid-pch//g' \
    -e 's/ -include [^ ]*cmake_pch\.hxx[^ ]*//g' \
  "$COMPILE_DB" > "$RAW_DB"

# CMake's precompiled header: newer ESPHome images build the ESP-IDF project with a GCC PCH and add
# `-Winvalid-pch -include .../cmake_pch.hxx` to every compile command. Clang rejects the GCC `.gch`
# next to it (clang-diagnostic-ignored-gch), then reads the header as text and fails on its
# `/config/...` include, a container path the rewrite below never sees because it sits inside the
# file. The prefix header only speeds the build up, so both flags are dropped above. The database
# also holds the command that builds the PCH itself; the reduction to project sources below drops
# it, and the check after that reduction catches a new spelling of the flag.

# Translate Docker paths to host paths
HOST_CONFIG_DIR="$REPO_ROOT/config"
echo "==> Adjusting paths: /config/ -> $HOST_CONFIG_DIR/"
sed \
    -e "s|\"directory\": \"/config/|\"directory\": \"${HOST_CONFIG_DIR}/|" \
    -e "s|-I/config/|-I${HOST_CONFIG_DIR}/|g" \
    -e "s| /config/| ${HOST_CONFIG_DIR}/|g" \
    -e "s|^/config/|${HOST_CONFIG_DIR}/|" \
  "$RAW_DB" > "$RAW_DB.tmp" && mv "$RAW_DB.tmp" "$RAW_DB"

# Replace cross-compiler with clang++ (full absolute path or bare name, depending on how the
# build generated this compile database)
echo "==> Replacing cross-compiler with clang++..."
sed -E 's|"command": "[^"]*xtensa-esp32[a-z0-9]*-elf-g\+\+|"command": "clang++|' "$RAW_DB" > "$RAW_DB.tmp" && mv "$RAW_DB.tmp" "$RAW_DB"

# Keep only this component's translation units and map them back to repository sources.
echo "==> Reducing compile_commands.json to project sources..."
{
  printf '[\n'
  awk \
    -v prefix="$GENERATED_COMPONENT_PREFIX" \
    -v component_dir="$COMPONENT_DIR" '
      function flush_record(    relative_path, mapped_path) {
        if (!in_object)
          return
        if (file_path ~ prefix) {
          relative_path = file_path
          sub("^.*" prefix, "", relative_path)
          mapped_path = component_dir "/" relative_path
          gsub(/"file": "[^"]*"/, "\"file\": \"" mapped_path "\"", record)
          sub(/,[[:space:]]*$/, "", record)
          if (count > 0)
            printf(",\n")
          printf("%s", record)
          count++
        }
        record = ""
        file_path = ""
        in_object = 0
      }

      BEGIN {
        count = 0
        in_object = 0
      }

      /^[[:space:]]*\{$/ {
        flush_record()
        in_object = 1
        record = $0 ORS
        next
      }

      {
        if (!in_object)
          next
        record = record $0 ORS
        if (match($0, /"file": "[^"]*"/)) {
          file_path = substr($0, RSTART + 9, RLENGTH - 10)
        }
        if ($0 ~ /^[[:space:]]*}[,]?$/)
          flush_record()
      }

      END {
        flush_record()
      }
    ' "$RAW_DB"
  printf ']\n'
} > "$FILTERED_DB"

if grep -q 'cmake_pch' "$FILTERED_DB"; then
  echo "ERROR: a project compile command still references cmake_pch after filtering:"
  grep -o -m1 -E '.{60}cmake_pch.{20}' "$FILTERED_DB" || true
  exit 1
fi

RETAINED_COUNT=$(grep -c '"file": "' "$FILTERED_DB" || true)
echo "Retained ${RETAINED_COUNT} project translation units"

# Point each compile command at the repository source file instead of the generated
# ESPHome copy. Updating only the "file" field is not enough for clang-tidy — it reads the
# actual analyzed file from the "-c" argument inside "command".
#
# Match the whole space/quote-delimited token ending in the generated-copy suffix, not just a
# literal leading space before it: since compile_commands.json switched to CMake-native absolute
# paths, the "-c" argument looks like ".../config/tests/.esphome/build/<env>/src/esphome/..."
# rather than "/config/src/esphome/...", so the generated-path segment is no longer preceded by
# a bare space (it's preceded by the rest of that absolute path). A leading-space anchor here
# used to silently fail to match, leaving clang-tidy analyzing a stale generated copy instead of
# the live edit whenever compile_commands.json wasn't regenerated by a fresh Docker build first.
for src_file in "$COMPONENT_DIR"/*.cpp; do
  base_name=$(basename "$src_file")
  sed "s|[^\"[:space:]]*${GENERATED_COMPONENT_PREFIX}${base_name}|${src_file}|g" "$FILTERED_DB" > "$FILTERED_DB.tmp" && mv "$FILTERED_DB.tmp" "$FILTERED_DB"
done

if [ ! -s "$FILTERED_DB" ]; then
  echo "ERROR: Filtered compile database is empty"
  exit 1
fi

# Build clang-tidy extra args
EXTRA_ARGS=(
  --target="$TARGET_TRIPLE"
  -nostdinc
  -nostdinc++
  -D__XTENSA__
  -D_LIBC
  -DCLANG_TIDY
)

# Add toolchain system include directories
echo "==> Adding toolchain includes..."
# A build with picolibc's spec file (newer ESP-IDF) gets its C library headers from there: the spec file puts
# `<sysroot>/../picolibc/include` and picolibc's C++ configuration directory before every other system directory,
# and clang, which does not read GCC spec files, is given the same two directories in the same place. Without the
# flag the build uses the headers below alone, as before.
if [ "$USES_PICOLIBC_SPECS" = 1 ]; then
  [ -d "$TOOLCHAIN_PKG_ROOT/picolibc/include" ] && EXTRA_ARGS+=( -isystem "$TOOLCHAIN_PKG_ROOT/picolibc/include" )
  PICOLIBC_CXX_VER=$(ls "$PICOLIBC_TOOLCHAIN/include/c++" 2>/dev/null | head -n1 || true)
  if [ -n "$PICOLIBC_CXX_VER" ]; then
    for tdir in "xtensa-esp-elf/$CHIP_DIR" xtensa-esp-elf; do
      inc_dir="$PICOLIBC_TOOLCHAIN/include/c++/$PICOLIBC_CXX_VER/$tdir"
      [ -d "$inc_dir" ] && EXTRA_ARGS+=( -isystem "$inc_dir" )
    done
  fi
fi
for inc_dir in \
  "$XTENSA_TOOLCHAIN/sys-include" \
  "$XTENSA_TOOLCHAIN/include" \
  "$PICOLIBC_TOOLCHAIN/sys-include" \
  "$PICOLIBC_TOOLCHAIN/include"
do
  [ -d "$inc_dir" ] && EXTRA_ARGS+=( -isystem "$inc_dir" )
done

# Add C++ standard library includes
CXX_VER=$(ls "$XTENSA_TOOLCHAIN/include/c++" 2>/dev/null | head -n1 || true)
if [ -n "$CXX_VER" ]; then
  CXX_PATH="$XTENSA_TOOLCHAIN/include/c++/$CXX_VER"
  [ -d "$CXX_PATH" ] && EXTRA_ARGS+=( -isystem "$CXX_PATH" )
  for tdir in xtensa-esp-elf "$CHIP_DIR"; do
    [ -d "$CXX_PATH/$tdir" ] && EXTRA_ARGS+=( -isystem "$CXX_PATH/$tdir" )
  done
fi

# Add GCC private headers (e.g., stddef.h)
STDDEF_FILE=$(find "$TOOLCHAIN_PKG_ROOT" -name stddef.h -type f 2>/dev/null | head -n1 || true)
if [ -n "$STDDEF_FILE" ]; then
  STDDEF_DIR=$(dirname "$STDDEF_FILE")
  [ -d "$STDDEF_DIR" ] && EXTRA_ARGS+=( -isystem "$STDDEF_DIR" )
fi

# Convert to -extra-arg format for clang-tidy
CLANG_TIDY_EXTRA=()
for a in "${EXTRA_ARGS[@]}"; do
  CLANG_TIDY_EXTRA+=( -extra-arg="$a" )
done

# Collect translation units.
FILES_ARRAY=()
while IFS= read -r f; do
  FILES_ARRAY+=("$f")
done < <(find "$COMPONENT_DIR" -type f -name '*.cpp' | sort)
if [ ${#FILES_ARRAY[@]} -eq 0 ]; then
  echo "No source files found in components/home_io_control"
  exit 1
fi

# Optional restriction: CLANG_TIDY_ONLY_FILES_WITH=<extended regex> keeps the translation units that name
# a match themselves or include a component header that does. A second pass over a build with a compile-time
# switch on (e.g. the frame log) then analyzes only the code that switch can change, found from the sources
# rather than from a list kept by hand. Unset (the default) keeps every translation unit.
if [ -n "${CLANG_TIDY_ONLY_FILES_WITH:-}" ]; then
  SWITCH_HEADERS=()
  while IFS= read -r h; do
    SWITCH_HEADERS+=("$(basename "$h")")
  done < <(grep -lE "$CLANG_TIDY_ONLY_FILES_WITH" "$COMPONENT_DIR"/*.h 2>/dev/null || true)
  INCLUDE_REGEX=""
  if [ ${#SWITCH_HEADERS[@]} -gt 0 ]; then
    INCLUDE_REGEX="#include \"($(printf '%s\n' "${SWITCH_HEADERS[@]}" | sed -e 's/[][\\.*^$+?(){}|]/\\&/g' | paste -sd'|'))\""
  fi
  SWITCH_FILES=()
  for f in "${FILES_ARRAY[@]}"; do
    if grep -qE "$CLANG_TIDY_ONLY_FILES_WITH" "$f" || { [ -n "$INCLUDE_REGEX" ] && grep -qE "$INCLUDE_REGEX" "$f"; }; then
      SWITCH_FILES+=("$f")
    fi
  done
  FILES_ARRAY=("${SWITCH_FILES[@]}")
  echo "==> Restricted to ${#FILES_ARRAY[@]} translation units matching /$CLANG_TIDY_ONLY_FILES_WITH/ or including a header that does"
  if [ ${#FILES_ARRAY[@]} -eq 0 ]; then
    echo "ERROR: no translation unit matches CLANG_TIDY_ONLY_FILES_WITH"
    exit 1
  fi
fi

# Optional shard: CLANG_TIDY_SHARD=<index>/<count> (index 1-based) keeps every count-th translation unit
# of the sorted list, starting at index, so <count> parallel CI jobs together analyze every file exactly
# once. A header is checked by whichever shard holds a translation unit that includes it. Unset (the
# local default) analyzes everything.
if [ -n "$SHARD_COUNT" ]; then
  SHARD_FILES=()
  for i in "${!FILES_ARRAY[@]}"; do
    if [ $(( i % SHARD_COUNT + 1 )) -eq "$SHARD_INDEX" ]; then
      SHARD_FILES+=("${FILES_ARRAY[$i]}")
    fi
  done
  FILES_ARRAY=("${SHARD_FILES[@]}")
  echo "==> Shard $SHARD_INDEX of $SHARD_COUNT: ${#FILES_ARRAY[@]} translation units"
  if [ ${#FILES_ARRAY[@]} -eq 0 ]; then
    echo "Nothing to analyze in this shard (more shards than translation units)."
    exit 0
  fi
fi

# run-clang-tidy takes regexes over the database's files: one anchored alternative per selected file,
# with every regex metacharacter in the path escaped so a checkout path cannot widen or break the match.
FILE_REGEX="^($(printf '%s\n' "${FILES_ARRAY[@]}" | sed -e 's/[][\\.*^$+?(){}|]/\\&/g' | paste -sd'|'))$"

HEADER_FILTER='(^|.*/)components/home_io_control/.*'
# The generated header of a Bridle release (scripts/bridle-update.sh) is not linted here.
EXCLUDE_HEADER_FILTER='(^|.*/)radio_bridle_protocol\.h$'
JOBS="${CLANG_TIDY_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || nproc 2>/dev/null || echo 4)}"

filter_tidy_output() {
  local line=""
  local file_path=""

  while IFS= read -r line; do
    if [[ "$line" =~ ^[0-9]+[[:space:]]warnings?[[:space:]]generated\.$ ]]; then
      continue
    fi
    if [[ "$line" =~ ^[0-9]+[[:space:]]warnings?[[:space:]]and[[:space:]][0-9]+[[:space:]]errors?[[:space:]]generated\.$ ]]; then
      continue
    fi
    if [[ "$line" =~ ^Suppressed[[:space:]][0-9]+[[:space:]]warnings?[[:space:]]\([0-9]+[[:space:]]in[[:space:]]non-user[[:space:]]code\)\.$ ]]; then
      continue
    fi
    if [[ "$line" == *clang-tidy* ]] && [[ "$line" =~ (/[^[:space:]]+\.(c|cc|cpp|cxx|h|hpp))$ ]]; then
      file_path="${BASH_REMATCH[1]}"
      file_path="${file_path#"$REPO_ROOT"/}"
      printf '==> Analyzing %s\n' "$file_path"
      continue
    fi
    if [[ -n "$line" ]]; then
      printf '%s\n' "$line"
    fi
  done
}

# Binaries are overridable so CI can pin the same LLVM major as a local Ubuntu 26.04 machine.
CLANG_TIDY="${CLANG_TIDY:-clang-tidy}"
RUN_CLANG_TIDY="${RUN_CLANG_TIDY:-run-clang-tidy}"

echo "==> Running clang-tidy on ${#FILES_ARRAY[@]} translation units (device: $DEVICE_NAME, jobs: $JOBS)..."
if command -v "$RUN_CLANG_TIDY" >/dev/null 2>&1; then
  set +e
  "$RUN_CLANG_TIDY" \
    -clang-tidy-binary "$(command -v "$CLANG_TIDY")" \
    -p "$(dirname "$FILTERED_DB")" \
    -j "$JOBS" \
    -header-filter "$HEADER_FILTER" \
    -exclude-header-filter "$EXCLUDE_HEADER_FILTER" \
    -use-color \
    -quiet \
    "${CLANG_TIDY_EXTRA[@]}" \
    "$FILE_REGEX" 2>&1 | filter_tidy_output
  status=${PIPESTATUS[0]}
  set -e
  if [ "$status" -ne 0 ]; then
    exit "$status"
  fi
else
  "$CLANG_TIDY" \
    -p "$(dirname "$FILTERED_DB")" \
    --header-filter "$HEADER_FILTER" \
    --exclude-header-filter "$EXCLUDE_HEADER_FILTER" \
    --use-color \
    "${CLANG_TIDY_EXTRA[@]}" \
    "${FILES_ARRAY[@]}"
fi

echo "Done."
