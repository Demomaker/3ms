# Changelog

All notable changes to LMMS are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Versions prior to this changelog were documented in the GitHub release notes
(<https://github.com/LMMS/lmms/releases>).

## [Unreleased]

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
  renders a bundled demo project with `lmms --render` and verifies the
  output WAV is not silent.

[Unreleased]: https://github.com/LMMS/lmms/compare/HEAD...main
