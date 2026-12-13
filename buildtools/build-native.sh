#!/usr/bin/env bash
# Build 3MS natively on Debian/Ubuntu without sudo.
#
# Development packages are fetched with `apt-get download` (no install)
# and extracted into build-host/deps; if no system FLTK headers exist,
# the pinned FLTK release is built into the same prefix. The product
# build goes to build-host/build, deliberately separate from ./build
# (which may contain a container configure with foreign absolute paths
# in CMakeCache.txt that break dev-mode data/config lookup on the host).
#
# Deviations from the CI release builds: VST is OFF (needs Wine) and
# USE_WERROR is OFF (local toolchain drift should not block a build).
#
# Usage: buildtools/build-native.sh [--no-smoke] [extra cmake args...]
# Extra args are passed through to the cmake configure step.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT/build-host"
PREFIX="$BUILD_DIR/deps"
FLTK_SRC="$BUILD_DIR/fltk-src"
FLTK_REF="27d991f046bdebb12bfd58f7c05a19f135979c29"
JOBS="${JOBS:-$(nproc)}"

SMOKE=1
CMAKE_ARGS=()
for arg in "$@"; do
	if [ "$arg" = "--no-smoke" ]; then
		SMOKE=0
	else
		CMAKE_ARGS+=("$arg")
	fi
done

# --- 1. Development packages (download + extract, no sudo) ---
# Resolves the full dependency closure with `apt-cache depends
# --recurse` and downloads each package with `apt-get download`
# (apt-get install --download-only still needs the dpkg frontend
# lock, which unprivileged users cannot take). Failed downloads
# (virtual packages) are skipped with a warning.
mkdir -p "$PREFIX"
if [ ! -f "$PREFIX/.stamp" ]; then
	echo ">> Downloading development packages into $PREFIX"
	mkdir -p "$PREFIX/dl"
	cd "$PREFIX/dl"

	# Qt6 Svg development package name differs between releases
	SVG_PKG="qt6-svg-dev"
	if apt-cache policy qt6-svg-dev 2>/dev/null | grep -q "Candidate: (none)"; then
		SVG_PKG="libqt6svg6-dev"
	fi

	PACKAGES="qt6-base-dev qt6-base-dev-tools qmake6 qt6-l10n-tools
		qt6-tools-dev-tools $SVG_PKG
		carla carla-dev carla-data python3-pyqt5 python3-pyqt5.sip python3-pyqt5.qtsvg
		libsndfile1-dev libfftw3-dev libsamplerate0-dev
		libgl-dev libpipewire-0.3-dev libspa-0.2-dev libpulse-dev
		libfluidsynth-dev libstk-dev portaudio19-dev libsdl2-dev
		liblilv-dev libsuil-dev lv2-dev libgig-dev libmp3lame-dev
		libogg-dev libvorbis-dev libasound2-dev libegl-dev
		libwayland-bin wayland-protocols
		libcairo2-dev libpango1.0-dev
		libx11-dev libxext-dev libx11-xcb-dev libxcb-keysyms1-dev
		libxft-dev libxinerama-dev liblist-moreutils-perl
		liblist-moreutils-xs-perl libxml-perl"

	# shellcheck disable=SC2086
	RESOLVED="$(apt-cache depends --recurse --no-recommends \
		--no-suggests --no-conflicts --no-breaks --no-replaces \
		--no-enhances $PACKAGES 2>/dev/null \
		| grep -E '^[A-Za-z0-9][A-Za-z0-9+.-]*$' | sort -u)"
	for pkg in $RESOLVED; do
		apt-get download "$pkg" >/dev/null 2>&1 || \
			echo "warning: skipped $pkg" >&2
	done

	for deb in ./*.deb; do
		[ -e "$deb" ] || continue
		dpkg-deb -x "$deb" "$PREFIX"
	done

	# Extracted CMake configs reference versioned runtime libraries
	# (e.g. libQt6Core.so.6.10.2) inside the prefix; the -dev packages
	# ship only the .so symlinks. Point those names at the host's
	# matching runtime libraries (same versions on a normal desktop).
	for lib in /usr/lib/x86_64-linux-gnu/*.so.*; do
		base="$(basename "$lib")"
		dest="$PREFIX/usr/lib/x86_64-linux-gnu/$base"
		if [ ! -e "$dest" ]; then
			ln -s "$lib" "$dest"
		fi
	done

	# pkg-config files hardcode prefix=/usr; point them at the prefix
	find "$PREFIX" -name '*.pc' -print0 |
		xargs -0 sed -i \
			-e "s|^prefix=/usr\$|prefix=$PREFIX/usr|" \
			-e "s|/usr/lib|$PREFIX/usr/lib|g" \
			-e "s|/usr/include|$PREFIX/usr/include|g" \
			-e "s|/usr/share|$PREFIX/usr/share|g"

	touch "$PREFIX/.stamp"
fi

# Multiarch include dir (e.g. SDL2/_real_SDL_config.h) is a default
# search path for system compilers but not for an extracted prefix.
export C_INCLUDE_PATH="$PREFIX/usr/include/x86_64-linux-gnu${C_INCLUDE_PATH:+:$C_INCLUDE_PATH}"
export CPLUS_INCLUDE_PATH="$PREFIX/usr/include/x86_64-linux-gnu${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
export PKG_CONFIG_PATH="$PREFIX/usr/lib/x86_64-linux-gnu/pkgconfig:$PREFIX/usr/lib/pkgconfig:$PREFIX/usr/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export PATH="$PREFIX/usr/lib/qt6/bin:$PREFIX/usr/bin:$PATH"
# Extracted Perl modules (e.g. List::MoreUtils for the SWH plugin build);
# XS modules live under a versioned arch directory, hence the glob.
PERL_ARCH_DIR="$(echo "$PREFIX"/usr/lib/x86_64-linux-gnu/perl5/*)"
export PERL5LIB="$PREFIX/usr/share/perl5:$PERL_ARCH_DIR:$PREFIX/usr/lib/x86_64-linux-gnu/perl5${PERL5LIB:+:$PERL5LIB}"

# --- 2. FLTK (only if the system has no FLTK headers) ---
if [ ! -f /usr/include/FL/Fl.H ] && [ ! -f "$PREFIX/usr/include/FL/Fl.H" ]; then
	echo ">> Building pinned FLTK into $PREFIX/usr"
	if [ ! -f "$FLTK_SRC/CMakeLists.txt" ]; then
		mkdir -p "$FLTK_SRC"
		git -C "$FLTK_SRC" init -q .
		git -C "$FLTK_SRC" remote add origin https://github.com/fltk/fltk
		git -C "$FLTK_SRC" fetch -q --depth 1 origin "$FLTK_REF"
		git -C "$FLTK_SRC" checkout -q FETCH_HEAD
	fi
	cmake -S "$FLTK_SRC" -B "$FLTK_SRC/build" \
		-DCMAKE_INSTALL_PREFIX="$PREFIX/usr" \
		-DFLTK_BUILD_SHARED_LIBS=ON \
		-DFLTK_BACKEND_WAYLAND=ON \
		-DFLTK_USE_LIBDECOR_GTK=OFF \
		-DFLTK_BUILD_TEST=OFF \
		-DFLTK_BUILD_GL=OFF
	cmake --build "$FLTK_SRC/build" --parallel "$JOBS"
	cmake --install "$FLTK_SRC/build"
fi

# --- 3. Submodules, configure, build ---
if [ -f "$ROOT/src/3rdparty/ringbuffer/CMakeLists.txt" ]; then
	echo ">> Submodules already populated, skipping update"
else
	git -C "$ROOT" submodule update --init --recursive --depth 1
fi

echo ">> Configuring (WANT_VST=OFF, USE_WERROR=OFF for local build)"
cmake -S "$ROOT" -B "$BUILD_DIR/build" \
	-DCMAKE_BUILD_TYPE=Release \
	-DTARGET_UARCH=official \
	-DCMAKE_PREFIX_PATH="$PREFIX/usr" \
	-DWANT_VST=OFF \
	-DUSE_WERROR=OFF \
	"${CMAKE_ARGS[@]}"

echo ">> Building with $JOBS jobs"
cmake --build "$BUILD_DIR/build" --parallel "$JOBS"

echo ">> Built: $BUILD_DIR/build/3ms"

# --- 4. Smoke tests ---
if [ "$SMOKE" = 1 ]; then
	echo ">> Smoke tests"
	"$BUILD_DIR/build/3ms" --version | head -2
	"$BUILD_DIR/build/3ms" --diagnostics "$BUILD_DIR/diag.txt"
	cd "$BUILD_DIR/build/tests"
	QT_QPA_PLATFORM=offscreen ctest --output-on-failure -j2
	cd "$ROOT"
	QT_QPA_PLATFORM=offscreen python3 tests/scripted/render-smoke \
		--bin "$BUILD_DIR/build/3ms" \
		--project data/projects/shorties/Root84-TrancyLoop.mmpz \
		--outdir "$BUILD_DIR/render-out"
	echo ">> Smoke tests passed. Run it with:"
	echo "   LMMS_DATA_DIR=$ROOT/data $BUILD_DIR/build/3ms"
fi
