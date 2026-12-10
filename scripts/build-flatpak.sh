#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and install the SACD ISO plugin for the Flatpak version of fooyin.
# Detects the installed fooyin version and KDE runtime automatically.
#   ./scripts/build-flatpak.sh
set -euo pipefail

APP=org.fooyin.fooyin
REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${SACDISO_WORK:-$HOME/.cache/fooyin-sacdiso-build}"
DEST="${DEST:-$HOME/.var/app/$APP/.local/lib/fooyin/plugins}"

command -v flatpak >/dev/null || { echo "flatpak not found" >&2; exit 1; }
APP_INFO="$(LC_ALL=C flatpak info "$APP" 2>/dev/null)" || { echo "$APP is not installed" >&2; exit 1; }

VERSION="$(awk '/Version:/ {print $2; exit}' <<< "$APP_INFO")"
# The runtime the app runs on, e.g. org.kde.Platform/x86_64/6.11. (`flatpak info -r`
# prints the app's own ref, app/org.fooyin.fooyin/x86_64/stable, which is not it.)
RUNTIME="$(LC_ALL=C flatpak info --show-runtime "$APP")"
[[ -n "$VERSION" ]] || { echo "Could not detect the installed fooyin version from flatpak info" >&2; exit 1; }
[[ -n "$RUNTIME" ]] || { echo "Could not detect the Flatpak runtime for $APP" >&2; exit 1; }
IFS=/ read -r _ ARCH BRANCH <<< "$RUNTIME"
[[ -n "$ARCH" && -n "$BRANCH" ]] || { echo "Unexpected Flatpak runtime ref: $RUNTIME" >&2; exit 1; }
SDK="org.kde.Sdk/$ARCH/$BRANCH"
# Install the SDK where fooyin itself is installed (system or user), so flatpak
# does not stop to ask when both installations have a flathub remote.
APP_LIST="$(LC_ALL=C flatpak list --app --columns=application,installation)"
WHERE="$(awk -v a="$APP" '$1 == a {print $2; exit}' <<< "$APP_LIST")"
case "$WHERE" in system) WHERE=--system ;; *) WHERE=--user ;; esac
echo "fooyin $VERSION, runtime $RUNTIME -> $SDK ($WHERE)"

if ! LC_ALL=C flatpak info "$SDK" >/dev/null 2>&1; then
  flatpak install "$WHERE" -y --noninteractive flathub "$SDK" \
    || { echo "Could not install $SDK from flathub" >&2; exit 1; }
fi

mkdir -p "$WORK"
cd "$WORK"
if [[ ! -d fooyin ]] || [[ "$(git -C fooyin describe --tags 2>/dev/null || true)" != "v$VERSION" ]]; then
  rm -rf fooyin build-flatpak
  git clone --depth 1 --branch "v$VERSION" https://github.com/fooyin/fooyin.git fooyin
fi
if [[ -f build-flatpak/.sdk ]] && [[ "$(cat build-flatpak/.sdk)" != "$SDK" ]]; then
  rm -rf build-flatpak
fi

rm -rf fooyin/src/plugins/sacdiso
cp -r "$REPO_DIR/plugin" fooyin/src/plugins/sacdiso
if ! grep -q sacdiso fooyin/src/plugins/CMakeLists.txt; then
  sed -i 's/^\([[:space:]]*\)sndfile$/\1sndfile\n\1sacdiso/' fooyin/src/plugins/CMakeLists.txt
  sed -i 's/^fooyin_add_selected_plugin(sndfile)/&\nfooyin_add_selected_plugin(sacdiso)/' fooyin/src/plugins/CMakeLists.txt
  grep -q sacdiso fooyin/src/plugins/CMakeLists.txt \
    || { echo "Failed to register sacdiso in fooyin/src/plugins/CMakeLists.txt" >&2; exit 1; }
fi

# Build inside the matching org.kde.Sdk so Qt/FFmpeg/libstdc++ ABIs match the
# installed Flatpak runtime (including aarch64). org.kde.Sdk >= 6.10 (freedesktop
# 25.08) already ships both taglib and libarchive; on older SDKs (e.g. 6.9 / 24.08),
# build taglib into a scratch prefix so fooyin's configure succeeds.
flatpak run --command=bash --share=network --filesystem="$WORK" "$SDK" -c '
  set -euo pipefail
  work="$1"
  sdk_id="$2"
  cd "$work"

  deps_prefix="$work/sdk-deps-${sdk_id//\//-}"
  export PKG_CONFIG_PATH="$deps_prefix/lib/pkgconfig:$deps_prefix/lib64/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

  cmake_prefix_args=()
  if ! pkg-config --exists taglib; then
    echo "taglib not found in $sdk_id; building taglib 1.13.1 into $deps_prefix"
    rm -rf "$deps_prefix-src" "$deps_prefix-build"
    git clone --depth 1 --branch v1.13.1 https://github.com/taglib/taglib.git "$deps_prefix-src"
    cmake -G Ninja -S "$deps_prefix-src" -B "$deps_prefix-build" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$deps_prefix" \
      -DBUILD_SHARED_LIBS=ON \
      -DBUILD_TESTING=OFF
    cmake --build "$deps_prefix-build"
    cmake --install "$deps_prefix-build"
    rm -rf "$deps_prefix-src" "$deps_prefix-build"
  fi
  if [[ -d "$deps_prefix" ]]; then
    cmake_prefix_args+=(-DCMAKE_PREFIX_PATH="$deps_prefix")
  fi
  pkg-config --exists libarchive || { echo "Missing libarchive development files in $sdk_id" >&2; exit 1; }

  cmake -G Ninja -S fooyin -B build-flatpak \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
    -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF \
    -DCMAKE_INSTALL_RPATH=/app/lib/fooyin \
    "${cmake_prefix_args[@]}" \
    -DPLUGIN_SELECTION=sacdiso \
    -DBUILD_TRANSLATIONS=OFF \
    -DBUILD_TESTING=OFF
  printf "%s\n" "$sdk_id" > build-flatpak/.sdk
  cmake --build build-flatpak --target sacdiso
' _ "$WORK" "$SDK"

SO="$(find "$WORK/build-flatpak" -name fyplugin_sacdiso.so -print -quit)"
[[ -n "$SO" ]] || { echo "Build produced no plugin" >&2; exit 1; }
mkdir -p "$DEST"
cp "$SO" "$DEST/fyplugin_sacdiso.so"
echo "Installed $DEST/fyplugin_sacdiso.so"
echo "To access ISOs outside Music/Downloads (rw needed for XML tag/cover edits):  flatpak override --user --filesystem=/path/to/isos:rw $APP"
echo "Restart fooyin."
