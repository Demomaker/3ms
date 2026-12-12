<div align="center">
	<h1>
	<img src="cmake/linux/icons/256x256/apps/3ms.png" alt="3MS Logo" width="96"><br>3MS
	</h1>
	<p>A modern, Linux-first music production workspace</p>
	<p>
		<a href="https://github.com/Demomaker/3ms/releases">Releases</a>
		⦁︎
		<a href="https://github.com/Demomaker/3ms/issues">Issues</a>
		⦁︎
		<a href="INSTALL.txt">Build instructions</a>
		⦁︎
		<a href="CONTRIBUTING.md">Contributing</a>
	</p>
	<p>
		<a href="https://github.com/Demomaker/3ms/actions/workflows/build.yml"><img src="https://github.com/Demomaker/3ms/actions/workflows/build.yml/badge.svg" alt="Build status"></a>
		<a href="https://github.com/Demomaker/3ms/releases"><img src="https://img.shields.io/github/v/release/Demomaker/3ms?display_name=tag" alt="Latest release"></a>
		<a href="https://github.com/Demomaker/3ms/releases"><img src="https://img.shields.io/github/downloads/Demomaker/3ms/total.svg" alt="Overall downloads on GitHub"></a>
	</p>
</div>

What is 3MS?
--------------

3MS is an open-source digital audio workstation (DAW) for Linux, built for
composing, arranging, and mixing music. It includes an advanced Piano Roll,
a Beat Editor, a Song Editor, and a Mixer, plus track-based automation, a
built-in BS.1770 loudness meter, and support for VST2, LV2, LADSPA,
SoundFont2/GIG, and MIDI. It comes with 15+ synthesizer plugins by default.

3MS is a modernized fork of [LMMS](https://lmms.io): the same proven engine
and project format — existing LMMS projects (`.mmp` / `.mmpz`) open
unchanged — with a refreshed interface, a native PipeWire audio backend,
and production-grade hardening throughout.

Features
---------

* Song-Editor for arranging melodies, samples, patterns, and automation
* Pattern-Editor for creating beats and patterns
* An easy-to-use Piano-Roll for editing patterns and melodies, including a
  Free grid mode where notes and clips can be placed and stretched anywhere
  without snapping
* A Mixer with unlimited mixer channels and arbitrary number of effects
* Many powerful instrument and effect-plugins out of the box
* Full user-defined track-based automation and computer-controlled
  automation sources
* Compatible with many standards such as SoundFont2, VST2 (instruments and
  effects), LADSPA, LV2, GUS Patches, and full MIDI support
* MIDI file importing and exporting
* Microphone/audio-input recording directly onto a sample track in the
  Song-Editor, with a per-track recording-target chooser
* Native PipeWire backend (playback and capture) alongside ALSA, JACK,
  PulseAudio, SDL, and PortAudio; audio settings — interface, sample
  rate, PipeWire input device and quantum — apply live without restarting
* Tabbed workspace with reorderable tabs and per-layout window memory,
  optional workspace background artwork with dimmed editor layers, and a
  CAVA spectrum visualizer fed exclusively by the 3MS master output
* Persistent logs, `--diagnostics` bug reports, rotating project backups,
  a plugin crash blocklist, nightly sanitizer/fuzz CI, and an SBOM for
  every release

Downloads
---------

Linux AppImages (x86_64 and arm64) are published on the
[GitHub Releases page](https://github.com/Demomaker/3ms/releases), each
with `SHA256SUMS` checksums and a CycloneDX SBOM. Download, make the file
executable (`chmod +x 3ms-*.AppImage`), and run it. There are no macOS or
Windows builds.

Building
---------

Clone recursively (the project uses git submodules):

```sh
git clone --recursive https://github.com/Demomaker/3ms.git
cd 3ms
```

See [INSTALL.txt](INSTALL.txt) and `doc/wiki/Compiling.md` for dependency
lists and detailed build instructions. On Debian/Ubuntu, the host-native
helper script builds and smoke-tests without root:

```sh
./buildtools/build-native.sh
```

Contributing
--------------

Bug reports and feature requests are welcome via
[GitHub Issues](https://github.com/Demomaker/3ms/issues) — please use the
templates, and attach `3ms --diagnostics diagnostics.txt` output to bug
reports. For setup, testing, and code style, see
[CONTRIBUTING.md](CONTRIBUTING.md). Security vulnerabilities should be
reported privately — see [SECURITY.md](SECURITY.md).

License & attribution
----------------------

3MS is free software released under the GNU General Public License,
version 2 or later — see [LICENSE.txt](LICENSE.txt). Contributions are
made under the same license.

3MS is based on [LMMS](https://github.com/LMMS/lmms) by Tobias Doerffel
and its contributors. The upstream project, its documentation, and its
community continue at <https://lmms.io>. Copyright notices in the source
files are preserved, and a full upstream history is retained in this
repository's git log.
