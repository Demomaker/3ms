#!/bin/sh

# Plugin search paths. The LinuxAudio.Plugins extension (see
# add-extensions in the manifest) provides LV2/LADSPA/VST3 plugins
# installed as Flatpaks or into ~/.local/share/flatpak; the app's
# own bundled plugins live in /app/lib.
export LV2_PATH=$HOME/.lv2:/app/extensions/Plugins/lv2:/app/lib/lv2
export LADSPA_PATH=/app/extensions/Plugins/ladspa:/app/lib/ladspa
export VST3_PATH=/app/extensions/Plugins/vst3

exec 3ms.bin "$@"
