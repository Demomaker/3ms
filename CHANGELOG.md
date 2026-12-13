# Changelog

All notable changes to 3MS are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Versions prior to this changelog were documented in the GitHub release notes
(<https://github.com/Demomaker/3ms/releases>).

## [Unreleased]

### Changed

- Rebranded from LMMS to 3MS: binary, package names, desktop entry,
  icons, man page, window titles, About dialog, project-file `creator`
  attribute, config file (`.3msrc.xml`), workspace and install/plugin
  data directories (`share/3ms`, `lib/3ms`), export metadata tags, and
  default JACK/PulseAudio client names. LMMS-era config (`~/.lmmsrc.xml`),
  workspace, and data/plugin directories are still read as fallbacks,
  and the internal `lmms::` namespace, `LMMS_*` environment variables,
  and `application/x-lmms-project` MIME type are unchanged.
- Qt6 is now the default build (`WANT_QT6` defaults to ON); Qt5 is
  deprecated and remains supported only for the MinGW cross build, whose
  Qt packages (tobydox PPA) have no Qt6 MinGW equivalents yet — that CI
  job pins `-DWANT_QT6=OFF` explicitly. Linux CI dependencies moved from
  Qt5 to Qt6 packages.

### Added

- `SECURITY.md` with a private vulnerability reporting process and supported
  versions policy.
- `CONTRIBUTING.md` with build, test, and contribution guidelines.
- Dependabot configuration for GitHub Actions and git submodules, and a
  CodeQL code-scanning workflow.
- Nightly sanitizer (ASan/UBSan/TSan) and coverage CI workflows
  (`.github/workflows/sanitizers.yml`).
- CycloneDX SBOM generation from `.gitmodules` and `vcpkg.json`
  (`buildtools/generate-sbom.py`), built and uploaded by the supply-chain
  workflow.
- Nightly headless render smoke test (`tests/scripted/render-smoke`) that
  renders a bundled demo project with `3ms --render` and verifies the
  output WAV is not silent.
- Alternative AnyLinux (quick-sharun) AppImage packaging
  (`buildtools/make-quick-sharun-appimage.sh`), selectable in the
  release workflow via the `packaging` dispatch input. Bundles its
  own libc/dynamic linker (no FUSE needed, runs on any distro);
  verified `--version` and headless demo renders from the produced
  AppImage. The default LinuxDeploy packaging is unchanged.
- Flatpak packaging (`flatpak/io.github.demomaker.threems.yaml`,
  upstream #4109): KDE Platform 6.11 runtime, LinuxAudio plugins
  extension for third-party LV2/LADSPA/VST3 Flatpaks, PipeWire
  audio through the sandbox sockets. Carla/Wine-VST are disabled
  in v1 (see `flatpak/README.md`). The reverse-DNS id changed
  from `io.github.demomaker.3ms` to `io.github.demomaker.threems`
  (Flatpak ids may not have numeric-leading segments), and the
  icon tree gained an `index.theme`.
- Track groups/folders in the Song-Editor (upstream #735): add a
  group track from the track-actions toolbar or the "+ Add track"
  menu, then use the track-head menu ("Add to group above",
  "Remove from group", "Ungroup all tracks") or click the folder
  label to collapse/expand. Children are drawn indented under
  their group header; group mute silences children and group solo
  unmutes them. Membership and the collapsed state are saved in
  the project file (`groupparent`/`groupcollapsed` attributes).
- Persistent log file (`3ms.log` in the working directory, rotated at
  5 MiB) on all platforms; Qt messages are mirrored to stderr and the log.
- `--diagnostics <file>` command-line option that writes version, platform,
  path, and selected setting information for bug reports, then exits.
- Rotating, timestamped project backups (`<name>.bak-YYYYMMDD-HHmmss-zzz`),
  keeping the newest 5 by default (configurable via `app/backupcount`,
  clamped to 1–20; the existing “disable backups” setting still applies,
  and the autosave recovery file keeps a single `.bak`).
- libFuzzer targets for project-file loading (`FuzzDataFile`) and version
  parsing (`FuzzProjectVersion`) under `tests/fuzz/`, built with
  `-DWANT_FUZZING=ON` (requires Clang) and run nightly in CI.
- Persistent plugin blocklist (`blocked-plugins.txt` in the working
  directory): remote/VST plugins that crash are recorded automatically
  and refused on subsequent loads; LV2 plugins can be blocklisted by URI.
  Setting `LMMS_ENABLE_BLOCKED_PLUGINS=1` overrides the blocklist.
- Declick micro fades for VST (Vestige) and LV2 instruments: a 64-sample
  raised-cosine ramp is applied to the mixed output at each note-on's
  sample offset, smoothing voice-start discontinuities (clicks) from
  plugins whose oscillators start at arbitrary phase. Multi-streamed
  native instruments already declick per voice via applyFadeIn.
- Piano Roll "Free" grid mode: notes can be placed, moved, and
  stretched to arbitrary tick positions/lengths without grid snapping
  (previously only possible by holding Alt in Nudge mode). Grid lines
  and the step recorder still use the quantization setting.
- Native PipeWire audio backend (`AudioPipeWire`, selectable in
  Preferences → Audio settings): connects as a Music-role playback
  stream with session-manager format negotiation. On systems without a
  reachable PipeWire daemon it falls back to silent rendering, like the
  PulseAudio backend.
- Linux-only release workflow (`.github/workflows/release.yml`): on a
  `v*` tag it builds x86_64/arm64 AppImages, attaches the CycloneDX SBOM
  and `SHA256SUMS` (plus optional GPG signatures when the
  `GPG_PRIVATE_KEY`/`GPG_PASSPHRASE` secrets are set), and opens a draft
  GitHub release for review. There are no macOS/Windows release builds.

[Unreleased]: https://github.com/Demomaker/3ms/compare/HEAD...main
