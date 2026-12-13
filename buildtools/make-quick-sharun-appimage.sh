#!/bin/sh
# Build an AnyLinux (quick-sharun) AppImage for 3MS from an existing
# install prefix.
#
# This is the evaluation path for upstream LMMS issue #8105
# ("Building AppImage with quick-sharun"). The default release
# packaging remains CPack + LinuxDeploy (cmake/linux/LinuxDeploy.cmake);
# release.yml only uses this script when the workflow is dispatched
# with packaging=quick-sharun.
#
# Unlike LinuxDeploy AppImages, quick-sharun bundles its own libc /
# dynamic linker (via sharun), so the result runs on any distro,
# including musl-based and non-FHS systems, and does not need FUSE
# (uruntime header). Trade-offs vs. the LinuxDeploy path:
#   - host system libraries (Carla, JACK) cannot be mixed freely
#     with the bundled libc; see BUNDLE_CARLA and the
#     host-libjack hook below;
#   - the tooling is downloaded at package time (pinned URLs with
#     upstream sha256 integrity checks inside quick-sharun).
#
# Usage:
#   buildtools/make-quick-sharun-appimage.sh --prefix DIR [options]
#
# Options:
#   --prefix DIR   Install prefix to package (contains bin/3ms,
#                  lib/3ms, share/3ms). Required unless $PREFIX set.
#                  Produce one with:
#                    cmake --install <build> --prefix <prefix>
#   --outdir DIR   Where to write the .AppImage (default: ./dist)
#   --appdir DIR   AppDir scratch dir (default: ./AppDir)
#   --test         Smoke-test the produced AppImage afterwards
#                  (quick-sharun --test; needs a display or works
#                  best on a desktop session)
#
# Environment:
#   PREFIX, OUTPATH, OUTNAME, APPDIR   As above.
#   QUICK_SHARUN        Path to an existing quick-sharun.sh script.
#                       Default: ./quick-sharun if present, else
#                       downloaded from QUICK_SHARUN_URL.
#   QUICK_SHARUN_URL    Download URL (default: pinned commit of
#                       pkgforge-dev/Anylinux-AppImages).
#   BUNDLE_CARLA=1      Also bundle the system Carla host
#                       (/usr/lib/carla, /usr/share/carla, python).
#                       Default 0 matches the LinuxDeploy releases:
#                       Carla comes from the host system. Note
#                       libcarla_native-plugin.so may still be
#                       deployed as a plain dependency of
#                       libcarlabase.so; full Carla GUI support
#                       needs BUNDLE_CARLA=1.
#   QT_MAJOR            Suil Qt module major to bundle (default:
#                       auto-detect from the 3ms binary, else 6).
#   SUIL_MODULE_DIR     Directory holding the suil-0 modules.
#   STK_RAWWAVE_ROOT    Directory with STK *.raw files to bundle
#                       (default: auto-detect; skipped if absent).
#   ADD_HOOKS           quick-sharun hooks (default:
#                       host-libjack.hook, which prefers the host
#                       libjack over pipewire-jack; see the hook
#                       comments in quick-sharun for why).
#   DEPLOY_OPENGL=1     Bundle mesa instead of using host GL
#                       drivers. Default uses USE_HOST_DRIVERS=1:
#                       distro mesa (gallium+LLVM, +100 MiB) is
#                       rejected by quick-sharun, and Qt only needs
#                       the host driver for its GL surface.
#   USE_HOST_DRIVERS    Default 1 when DEPLOY_OPENGL is not 1.
#   DEPLOY_DATADIR      Default 0: quick-sharun's datadir
#                       autodetection matches words in the binary
#                       against /usr/share/* and can copy hundreds
#                       of MB of unrelated host data (observed:
#                       the Cursor editor's data dir, matched by
#                       the string "cursor"). We pass share/3ms
#                       explicitly, so autodetection is unneeded.
#   DEPLOY_LOCALE       Default 0: 3MS ships its own translations
#                       in share/3ms/locale and Qt translations are
#                       deployed with Qt.
#
# Prerequisites on the packaging host: patchelf, wget or curl, and
# network access (quick-sharun downloads sharun/appimagetool with
# pinned sha256 checks).
set -eu

QUICK_SHARUN_URL=${QUICK_SHARUN_URL:-https://raw.githubusercontent.com/pkgforge-dev/Anylinux-AppImages/e6fe781bbd8baf37a4125fc4773232d4aaa47883/useful-tools/quick-sharun.sh}
BUNDLE_CARLA=${BUNDLE_CARLA:-0}
TEST_APPIMAGE=0

usage() {
	echo "Usage: $0 --prefix DIR [--outdir DIR] [--appdir DIR] [--test]" >&2
	exit 2
}

while [ $# -gt 0 ]; do
	case "$1" in
		--prefix)   [ $# -ge 2 ] || usage; PREFIX=$2; shift 2 ;;
		--outdir)   [ $# -ge 2 ] || usage; OUTPATH=$2; shift 2 ;;
		--appdir)   [ $# -ge 2 ] || usage; APPDIR=$2; shift 2 ;;
		--test)     TEST_APPIMAGE=1; shift ;;
		-h|--help)  usage ;;
		*) echo "error: unknown argument: $1" >&2; usage ;;
	esac
done

PREFIX=${PREFIX:?error: --prefix DIR is required (or set PREFIX)}
OUTPATH=${OUTPATH:-./dist}
APPDIR=${APPDIR:-$PWD/AppDir}
ARCH=$(uname -m)

BIN="$PREFIX/bin/3ms"
DESKTOP_FILE="$PREFIX/share/applications/io.github.demomaker.threems.desktop"
ICON_FILE="$PREFIX/share/icons/hicolor/scalable/apps/3ms.svg"

[ -x "$BIN" ] || { echo "error: $BIN not found or not executable" >&2; exit 1; }
[ -d "$PREFIX/lib/3ms" ] || { echo "error: $PREFIX/lib/3ms not found (plugin dir)" >&2; exit 1; }
[ -d "$PREFIX/share/3ms" ] || { echo "error: $PREFIX/share/3ms not found (data dir)" >&2; exit 1; }
if [ ! -f "$DESKTOP_FILE" ]; then
	DESKTOP_FILE=$(find "$PREFIX/share/applications" -maxdepth 1 -name '*.desktop' | head -n 1)
fi
[ -n "$DESKTOP_FILE" ] && [ -f "$DESKTOP_FILE" ] || { echo "error: no .desktop file under $PREFIX/share/applications" >&2; exit 1; }
if [ ! -f "$ICON_FILE" ]; then
	ICON_FILE=$(find "$PREFIX/share/icons/hicolor" -name '3ms.png' | sort | tail -n 1)
fi
[ -n "$ICON_FILE" ] && [ -f "$ICON_FILE" ] || { echo "error: no 3ms icon under $PREFIX/share/icons" >&2; exit 1; }

# --- Detect Qt major (for suil module selection) -------------------
QT_MAJOR=${QT_MAJOR:-}
if [ -z "$QT_MAJOR" ]; then
	QT_MAJOR=$(ldd "$BIN" 2>/dev/null | grep -o 'libQt[0-9]Widgets' | head -n 1 | grep -o '[0-9]' || true)
fi
QT_MAJOR=${QT_MAJOR:-6}
echo ">> Qt major: $QT_MAJOR"

# --- Version / output name -----------------------------------------
VERSION=${VERSION:-}
if [ -z "$VERSION" ]; then
	VERSION=$(timeout 10 "$BIN" --version 2>/dev/null | awk 'NR==1{print $2}' || true)
fi
VERSION=${VERSION:-unknown}
OUTNAME=${OUTNAME:-3ms-${VERSION}-linux-${ARCH}.AppImage}

mkdir -p "$OUTPATH"

# --- Obtain quick-sharun --------------------------------------------
TMPWORK=$(mktemp -d "${TMPDIR:-/tmp}/3ms-quick-sharun.XXXXXX")
cleanup() { rm -rf "$TMPWORK"; }
trap cleanup EXIT INT TERM

if [ -n "${QUICK_SHARUN:-}" ]; then
	[ -f "$QUICK_SHARUN" ] || { echo "error: QUICK_SHARUN=$QUICK_SHARUN not found" >&2; exit 1; }
elif [ -x ./quick-sharun ]; then
	QUICK_SHARUN=./quick-sharun
else
	QUICK_SHARUN="$TMPWORK/quick-sharun.sh"
	echo ">> Downloading quick-sharun from $QUICK_SHARUN_URL"
	if command -v wget >/dev/null 2>&1; then
		wget -O "$QUICK_SHARUN" "$QUICK_SHARUN_URL"
	elif command -v curl >/dev/null 2>&1; then
		curl -fsSL -o "$QUICK_SHARUN" "$QUICK_SHARUN_URL"
	else
		echo "error: need wget or curl to download quick-sharun" >&2; exit 1
	fi
fi
chmod +x "$QUICK_SHARUN"

# --- Collect extra paths to deploy ----------------------------------
# One path per line, word-split onto the quick-sharun command line.
EXTRA_FILE="$TMPWORK/extra"
: > "$EXTRA_FILE"

# Suil modules (Qt major must match the bundled Qt; GTK/X11 variants
# are bundled too, as in the LinuxDeploy path).
SUIL_DIR=${SUIL_MODULE_DIR:-}
if [ -z "$SUIL_DIR" ]; then
	for cand in \
		"$PREFIX/usr/lib/x86_64-linux-gnu/suil-0" \
		"$PREFIX/usr/lib/suil-0" \
		/usr/local/lib/x86_64-linux-gnu/suil-0 \
		/usr/local/lib/suil-0 \
		/usr/lib/x86_64-linux-gnu/suil-0 \
		/usr/lib/suil-0 \
		/usr/lib64/suil-0; do
		if [ -d "$cand" ] && ls "$cand"/*qt${QT_MAJOR}.so* >/dev/null 2>&1; then
			SUIL_DIR=$cand; break
		fi
	done
fi
if [ -n "$SUIL_DIR" ] && [ -d "$SUIL_DIR" ]; then
	echo ">> Suil modules: $SUIL_DIR"
	find "$SUIL_DIR" -maxdepth 1 -type f \( \
		-name '*x11.so*' -o \
		-name "*qt${QT_MAJOR}.so*" -o \
		-name '*gtk2.so*' -o \
		-name '*gtk3.so*' \) >> "$EXTRA_FILE" || true
	# libsuil itself lives in the parent lib dir
	for f in "$(dirname "$SUIL_DIR")"/libsuil*.so*; do
		[ -e "$f" ] && echo "$f" >> "$EXTRA_FILE"
	done
else
	echo "warning: no suil Qt${QT_MAJOR} modules found; LV2 UIs via suil will be unavailable in the AppImage" >&2
fi

# STK rawwaves (Xpressive instrument); packaged like LinuxDeploy does.
STK_DIR=${STK_RAWWAVE_ROOT:-}
if [ -z "$STK_DIR" ]; then
	for cand in \
		"$PREFIX/share/stk/rawwaves" \
		"$PREFIX/usr/share/stk/rawwaves" \
		/usr/share/stk/rawwaves \
		/usr/local/share/stk/rawwaves; do
		if [ -d "$cand" ] && ls "$cand"/*.raw >/dev/null 2>&1; then
			STK_DIR=$cand; break
		fi
	done
fi
if [ -n "$STK_DIR" ] && [ -d "$STK_DIR" ]; then
	echo ">> STK rawwaves: $STK_DIR"
	echo "$STK_DIR" >> "$EXTRA_FILE"
fi

# ALSA plugin modules for the JACK/Pulse paths (dlopened by libasound).
for d in \
	/usr/local/lib/x86_64-linux-gnu/alsa-lib \
	/usr/local/lib/alsa-lib \
	/usr/lib/x86_64-linux-gnu/alsa-lib \
	/usr/lib/alsa-lib \
	/usr/lib64/alsa-lib; do
	[ -d "$d" ] || continue
	for f in "$d"/*jack* "$d"/*pulse*; do
		[ -e "$f" ] && echo "$f" >> "$EXTRA_FILE"
	done
	break
done

# Carla (opt-in, see header).
if [ "$BUNDLE_CARLA" = 1 ]; then
	echo ">> Bundling system Carla"
	export DEPLOY_PYTHON=1
	for base in /usr/local /usr; do
		for f in "$base"/bin/carla*; do
			[ -e "$f" ] && echo "$f" >> "$EXTRA_FILE"
		done
		for d in \
			"$base/lib/carla" \
			"$base/lib/x86_64-linux-gnu/carla" \
			"$base/lib64/carla" \
			"$base/share/carla"; do
			[ -d "$d" ] && echo "$d" >> "$EXTRA_FILE"
		done
	done
fi

# --- Configure quick-sharun -----------------------------------------
export APPDIR
export DESKTOP=$DESKTOP_FILE
export ICON=$ICON_FILE
export OUTPATH
export OUTNAME
export DEPLOY_QT=1
export DEPLOY_PIPEWIRE=1
export DEPLOY_DATADIR=${DEPLOY_DATADIR:-0}
export DEPLOY_LOCALE=${DEPLOY_LOCALE:-0}
if [ "${DEPLOY_OPENGL:-0}" = 1 ]; then
	export DEPLOY_OPENGL=1
else
	export USE_HOST_DRIVERS=${USE_HOST_DRIVERS:-1}
fi
export ADD_HOOKS=${ADD_HOOKS:-host-libjack.hook}

echo ">> Deploying $BIN to $OUTPATH/$OUTNAME"
# shellcheck disable=SC2046
"$QUICK_SHARUN" \
	"$BIN" \
	"$PREFIX/lib/3ms" \
	"$PREFIX/share/3ms" \
	$(cat "$EXTRA_FILE")

# quick-sharun deploys the ELF files inside a passed lib directory
# twice: once mapped to lib/3ms (correct, used at runtime) and once
# under lib/<full source path>/ when the install prefix is not
# under the system LIB_DIR (e.g. a staged prefix in /tmp or CI).
# The copies we keep are the lib/3ms ones from the directory copy;
# drop the duplicated tree.
case "$PREFIX" in
	/usr|/usr/local) : ;;  # system installs map cleanly, no dup tree
	*)
		DUP_DIR="$APPDIR/lib$PREFIX"
		if [ -d "$DUP_DIR/lib/3ms" ]; then
			echo ">> Removing duplicated deployment tree: $DUP_DIR"
			rm -rf "$DUP_DIR"
		fi
		;;
esac

if [ "$BUNDLE_CARLA" = 1 ]; then
	# Carla scripts hardcode their install prefix; point them at the AppDir.
	for f in "$APPDIR"/lib/carla/carla-*-modgui "$APPDIR"/bin/carla*; do
		[ -e "$f" ] || continue
		sed -i \
			-e 's|INSTALL_PREFIX="/usr"|INSTALL_PREFIX="$APPDIR"|g' \
			-e 's|INSTALL_PREFIX="/usr/local"|INSTALL_PREFIX="$APPDIR"|g' \
			-e 's|which python3|command -v python3|g' \
			"$f" || true
	done
fi

echo ">> Creating AppImage"
"$QUICK_SHARUN" --make-appimage

APPIMAGE_PATH="$OUTPATH/$OUTNAME"
[ -f "$APPIMAGE_PATH" ] || APPIMAGE_PATH=$(find "$OUTPATH" -maxdepth 1 -name '*.AppImage' | head -n 1)
[ -n "$APPIMAGE_PATH" ] && [ -f "$APPIMAGE_PATH" ] || { echo "error: AppImage was not created in $OUTPATH" >&2; exit 1; }

if [ "$TEST_APPIMAGE" = 1 ]; then
	echo ">> Testing $APPIMAGE_PATH"
	"$QUICK_SHARUN" --test "$APPIMAGE_PATH" --allowroot
fi

echo ">> AppImage ready: $APPIMAGE_PATH ($(du -h "$APPIMAGE_PATH" | cut -f1))"
