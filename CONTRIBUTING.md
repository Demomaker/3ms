# Contributing to LMMS

Thanks for helping improve LMMS. This document covers setup, building,
testing, and the conventions used in this repository.

Before starting a new big feature, please always file an issue describing the
idea (see `README.md`) or ask in a tech channel on Discord
(<https://lmms.io/chat/>) and wait for feedback before implementing it.

## Getting the source

LMMS uses git submodules (plugins and 3rd-party code under `src/3rdparty/`),
so clone recursively:

```sh
git clone --recursive https://github.com/LMMS/lmms.git
cd lmms
```

If you already cloned without submodules, run
`git submodule update --init --recursive`.

## Dependencies and building

Platform-specific dependency lists and detailed build instructions are in
`doc/wiki/Compiling.md` (the wiki submodule) and `INSTALL.txt`; the online
manual is at <https://github.com/LMMS/lmms/wiki/Compiling>.

Build out-of-tree:

```sh
mkdir build
cd build
cmake ..
cmake --build . -j"$(nproc)"
```

Configure options are summarized at the end of the CMake run (audio/MIDI
backends, plugins, sanitizers such as `-DWANT_ASAN=ON`). After installing a
missing dependency, remove `CMakeCache.txt` and re-run CMake, as noted in
`INSTALL.txt`.

## Testing

Run the unit tests from the build tree (this is what CI runs):

```sh
cd build/tests
ctest --output-on-failure
```

New core logic should come with tests in `tests/src/` (Qt Test based, one
binary per file, registered in `tests/CMakeLists.txt`).

Scripted checks (also run in CI):

```sh
tests/scripted/verify && tests/scripted/check-strings && tests/scripted/check-namespace
```

Nightly CI (`.github/workflows/sanitizers.yml`) additionally builds with
AddressSanitizer/UBSan and ThreadSanitizer and measures coverage with gcovr.
To reproduce locally, enable the corresponding `WANT_ASAN`/`WANT_UBSAN`/
`WANT_TSAN` CMake options; sanitizers cannot be combined with each other
(e.g. ASan and TSan are mutually exclusive).

## Code style

- C++20, formatted per `.clang-format` (tabs, 120-column limit). Run
  `clang-format` on files you touch; avoid unrelated reformatting.
- `.clang-tidy` contains the project's static-analysis configuration.
- Keep changes focused: one concern per commit/PR where practical.

## Pull requests

- Reference the issue the PR addresses.
- Add a short entry under `## [Unreleased]` in `CHANGELOG.md`, in the matching
  subsection (Added / Changed / Fixed / Security).
- Make sure the build and tests pass (see above) and CI is green.
- Contributions are made under the project's license, GPL-2.0-or-later
  (see `LICENSE.txt`).

## Reporting bugs and security issues

Use the issue templates in `.github/ISSUE_TEMPLATE/` for bugs and feature
requests. For security vulnerabilities, follow `SECURITY.md` instead — do not
open a public issue.
