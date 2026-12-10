#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and install the SACD ISO plugin for a natively installed fooyin
# (distro package with fooyin-devel/FooyinConfig.cmake, .deb from the fooyin
# releases page, or a self-built fooyin).
#   ./scripts/build-native.sh              # standalone if Fooyin 0.16.0+ CMake config is found, else in-tree
#   FOOYIN_VERSION=0.16.0 ./scripts/build-native.sh
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${SACDISO_WORK:-$HOME/.cache/fooyin-sacdiso-build}"
DEST="${DEST:-$HOME/.local/lib/fooyin/plugins}"

require_tools() {
  local tool
  for tool in "$@"; do
    command -v "$tool" >/dev/null || { echo "Missing build tool: $tool (see README for the package list)" >&2; exit 1; }
  done
}

# Probe via CMake itself so Fooyin_DIR, CMAKE_PREFIX_PATH, multiarch libdirs,
# and FooyinConfigVersion.cmake (>= 0.16.0) all match real find_package(Fooyin).
has_fooyin_cmake_config() {
  command -v cmake >/dev/null 2>&1 || return 1
  local probe_dir rc=0
  probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/sacdiso-probe-XXXXXX")"
  cat > "$probe_dir/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.19)
project(sacdiso_probe LANGUAGES CXX)
find_package(Fooyin CONFIG QUIET)
if(NOT Fooyin_DIR OR NOT DEFINED Fooyin_VERSION OR Fooyin_VERSION VERSION_LESS 0.16.0)
  message(FATAL_ERROR "Fooyin >= 0.16.0 CMake package not found")
endif()
EOF
  cmake -S "$probe_dir" -B "$probe_dir/build" >/dev/null 2>&1 || rc=$?
  rm -rf "$probe_dir"
  return "$rc"
}

detect_fooyin_libdir() {
  local fooyin_bin ldd_out lib_path
  fooyin_bin="$(command -v fooyin 2>/dev/null || true)"
  [[ -n "$fooyin_bin" ]] || return 0
  ldd_out="$(ldd "$fooyin_bin" 2>/dev/null || true)"
  lib_path="$(awk '/libfooyin_core\.so/ && $3 ~ /^\// {print $3; exit}' <<< "$ldd_out")"
  if [[ -n "$lib_path" ]]; then
    dirname "$(readlink -f "$lib_path")"
  fi
}

install_plugin() {
  local search_dir="$1"
  local so
  so="$(find "$search_dir" -name fyplugin_sacdiso.so -print -quit)"
  [[ -n "$so" ]] || { echo "Build produced no plugin" >&2; exit 1; }
  mkdir -p "$DEST"
  cp "$so" "$DEST/fyplugin_sacdiso.so"
  echo "Installed $DEST/fyplugin_sacdiso.so"
  echo "Restart fooyin."
}

FOOYIN_LIBDIR="$(detect_fooyin_libdir)"
RPATH_ARGS=(
  -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
  -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF
)
if [[ -n "$FOOYIN_LIBDIR" ]]; then
  RPATH_ARGS+=(-DCMAKE_INSTALL_RPATH="$FOOYIN_LIBDIR")
fi

# Prefer standalone build against installed Fooyin 0.16.0+ CMake config when available
# and the caller did not request a specific release tag via FOOYIN_VERSION.
if [[ -z "${FOOYIN_VERSION:-}" ]] && has_fooyin_cmake_config; then
  require_tools cmake ninja g++ pkg-config

  echo "Building standalone against installed Fooyin CMake package"
  mkdir -p "$WORK"
  cmake -G Ninja -S "$REPO_DIR" -B "$WORK/build-standalone" \
    -DCMAKE_BUILD_TYPE=Release \
    "${RPATH_ARGS[@]}" \
    -DBUILD_TESTING=OFF
  cmake --build "$WORK/build-standalone" --target sacdiso

  STAGE="$(mktemp -d "${WORK}/stage-XXXXXX")"
  trap 'rm -rf "$STAGE"' EXIT
  cmake --install "$WORK/build-standalone" --prefix "$STAGE"
  install_plugin "$STAGE"
  exit 0
fi

# In-tree fallback for systems without fooyin-devel / FooyinConfig.cmake.
if [[ -z "${FOOYIN_VERSION:-}" ]]; then
  if command -v dpkg-query >/dev/null 2>&1 && dpkg-query -W fooyin >/dev/null 2>&1; then
    FOOYIN_VERSION="$(dpkg-query -W -f='${Version}' fooyin | sed 's/^[0-9]*://; s/^\([0-9][0-9.]*\).*/\1/')"
  elif command -v rpm >/dev/null 2>&1 && rpm -q fooyin >/dev/null 2>&1; then
    FOOYIN_VERSION="$(rpm -q --qf '%{VERSION}' fooyin | sed 's/^[0-9]*://; s/^\([0-9][0-9.]*\).*/\1/')"
  elif command -v pacman >/dev/null 2>&1 && pacman -Q fooyin >/dev/null 2>&1; then
    FOOYIN_VERSION="$(pacman -Q fooyin | sed 's/^fooyin //; s/^[0-9]*://; s/^\([0-9][0-9.]*\).*/\1/')"
  elif command -v pacman >/dev/null 2>&1 && pacman -Q fooyin-git >/dev/null 2>&1; then
    echo "Detected fooyin-git; its plugin ABI may not match a release tag." >&2
    echo "Build against the matching fooyin source tree, or set FOOYIN_VERSION=x.y.z explicitly." >&2
    exit 1
  elif command -v fooyin >/dev/null 2>&1; then
    FOOYIN_VER_OUT="$(fooyin --version 2>/dev/null || true)"
    FOOYIN_VERSION="$(grep -m1 -Eo '[0-9]+\.[0-9]+\.[0-9]+' <<< "$FOOYIN_VER_OUT" || true)"
  fi
fi
[[ -n "${FOOYIN_VERSION:-}" ]] || { echo "Could not detect the fooyin version; set FOOYIN_VERSION=x.y.z" >&2; exit 1; }
echo "Building in-tree for fooyin $FOOYIN_VERSION"

require_tools git cmake ninja g++ pkg-config

mkdir -p "$WORK"
cd "$WORK"
if [[ ! -d fooyin ]] || [[ "$(git -C fooyin describe --tags 2>/dev/null || true)" != "v$FOOYIN_VERSION" ]]; then
  rm -rf fooyin build-intree
  git clone --depth 1 --branch "v$FOOYIN_VERSION" https://github.com/fooyin/fooyin.git fooyin
fi

rm -rf fooyin/src/plugins/sacdiso
cp -r "$REPO_DIR/plugin" fooyin/src/plugins/sacdiso
if ! grep -q sacdiso fooyin/src/plugins/CMakeLists.txt; then
  sed -i 's/^\([[:space:]]*\)sndfile$/\1sndfile\n\1sacdiso/' fooyin/src/plugins/CMakeLists.txt
  sed -i 's/^fooyin_add_selected_plugin(sndfile)/&\nfooyin_add_selected_plugin(sacdiso)/' fooyin/src/plugins/CMakeLists.txt
  grep -q sacdiso fooyin/src/plugins/CMakeLists.txt \
    || { echo "Failed to register sacdiso in fooyin/src/plugins/CMakeLists.txt" >&2; exit 1; }
fi

cmake -G Ninja -S fooyin -B build-intree \
  -DCMAKE_BUILD_TYPE=Release \
  "${RPATH_ARGS[@]}" \
  -DPLUGIN_SELECTION=sacdiso \
  -DBUILD_TRANSLATIONS=OFF \
  -DBUILD_TESTING=OFF
cmake --build build-intree --target sacdiso
install_plugin build-intree
