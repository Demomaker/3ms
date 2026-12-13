# 3MS Flatpak

Flatpak packaging for 3MS (app id `io.github.demomaker.threems`),
adapted from the upstream Flathub `io.lmms.LMMS` manifest
(https://github.com/LMMS/lmms/issues/4109).

## Build

Prerequisites: `flatpak` and `flatpak-builder` (system packages),
plus network access (runtime/SDK and module sources are downloaded
on first build).

```sh
git submodule update --init flatpak/shared-modules

# install runtime + SDK (user installation works fine)
flatpak remote-add --user --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak install --user -y flathub org.kde.Platform//6.11 org.kde.Sdk//6.11

# build and install locally
flatpak-builder --user --install --force-clean build flatpak/io.github.demomaker.threems.yaml

# run it
flatpak run io.github.demomaker.threems
```

The manifest's app source is a pinned `git` commit of
`Demomaker/3ms` — bump `commit:` under the `3ms` module for each
release (the commit must be pushed before building from it).

## Notes / limitations (v1)

- Runtime `org.kde.Platform//6.11` provides Qt 6.11, PipeWire
  client libraries/headers, GTK 3, Mesa, PulseAudio and ALSA.
  The app's native PipeWire backend works through the
  `xdg-run/pipewire-0` + `pulseaudio` sockets; JACK goes through
  the host's PipeWire JACK (`--socket=pulseaudio`).
- `--filesystem=home` is required so projects, samples and the
  workspace in `$HOME` are reachable (matches upstream's choice).
- Third-party LV2/LADSPA/VST3 plugins installed as Flatpaks are
  picked up through the `org.freedesktop.LinuxAudio.Plugins`
  extension (`/app/extensions/Plugins/...`, wired up by
  `3ms-wrap.sh`). Host (non-Flatpak) plugins are not visible in
  the sandbox.
- Carla (`WANT_CARLA=OFF`) and Wine-based VST2 bridges
  (`WANT_VST=OFF`) are disabled in v1 — neither sandboxes cleanly
  yet. LV2 (native, via suil Qt6/GTK3 modules) and LADSPA are
  fully supported.
- Bundled SWH LADSPA plugins need Perl `List::MoreUtils` at build
  time; the manifest builds it (plus `List-MoreUtils-XS` and
  `Exporter-Tiny`) from CPAN into a fixed path and removes it
  from `/app` after the app build.
- The app id segment must not start with a digit, hence
  `threems` instead of `3ms` in the reverse-DNS id (desktop file,
  metainfo and icon installs use the same id everywhere).

## Verification (local, Dec 2026)

Built and installed locally (KDE Platform 6.11): `--version`
(Qt 6.11.3), headless demo render inside the sandbox, and a GUI
launch on a Wayland desktop with PipeWire streaming and capture
working. Environment quirks hit during verification (missing
system `appstreamcli-compose`, AppStream 1.1.2 `--prefix=/`
handling in `appstreamcli compose`) are specific to the local
host's flatpak-builder/AppStream version pairing and are not
expected on Flathub build infrastructure.
