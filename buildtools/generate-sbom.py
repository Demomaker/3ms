#!/usr/bin/env python3
"""Generate a CycloneDX SBOM for LMMS from in-tree metadata.

Inputs (all in the repository, no network required):

- ``.gitmodules``: git submodules (name, path, url, branch)
- ``vcpkg.json``: vcpkg manifest dependencies
- ``CMakeLists.txt``: project version, for the root component

The output is deterministic (components sorted by name, no timestamp) so it
can be diffed and reproduced. License information for individual third-party
components is intentionally omitted: submodule licenses vary and are not
declared in-tree, so asserting them here would be guessing.

Usage: generate-sbom.py [-o OUTPUT]   (default: stdout)
"""

import argparse
import configparser
import json
import re
import sys
from pathlib import Path


def project_version(root: Path) -> str:
    """Extract VERSION_MAJOR.MINOR.RELEASE[-STAGE] from CMakeLists.txt."""
    text = (root / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace")
    fields = {}
    for key in ("VERSION_MAJOR", "VERSION_MINOR", "VERSION_RELEASE", "VERSION_STAGE"):
        match = re.search(rf"SET\({key}\s+\"?([^\")\s]+)\"?\)", text)
        fields[key] = match.group(1) if match else ""
    version = ".".join(
        fields[k] for k in ("VERSION_MAJOR", "VERSION_MINOR", "VERSION_RELEASE") if fields[k]
    )
    if fields["VERSION_STAGE"]:
        version += f"-{fields['VERSION_STAGE']}"
    return version or "unknown"


def submodule_components(root: Path) -> list:
    parser = configparser.ConfigParser(interpolation=None)
    if not parser.read(root / ".gitmodules", encoding="utf-8"):
        return []
    components = []
    for section in parser.sections():
        values = parser[section]
        name = section.removeprefix("submodule ").strip().strip('"')
        url = values.get("url", "")
        component = {
            "type": "library",
            "name": name,
            "bom-ref": f"submodule:{name}",
            "properties": [
                {"name": "lmms:source", "value": "git-submodule"},
                {"name": "lmms:path", "value": values.get("path", "")},
            ],
        }
        if values.get("branch"):
            component["properties"].append(
                {"name": "lmms:branch", "value": values["branch"]}
            )
        match = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$", url)
        if match:
            owner, repo = match.groups()
            component["publisher"] = owner
            component["externalReferences"] = [
                {"type": "vcs", "url": f"https://github.com/{owner}/{repo}"}
            ]
            component["purl"] = f"pkg:github/{owner}/{repo}"
        components.append(component)
    return components


def vcpkg_components(root: Path) -> list:
    manifest = root / "vcpkg.json"
    if not manifest.exists():
        return []
    data = json.loads(manifest.read_text(encoding="utf-8"))
    components = []
    for dependency in data.get("dependencies", []):
        if isinstance(dependency, str):
            name, features = dependency, []
        else:
            name = dependency.get("name", "unknown")
            features = dependency.get("features", [])
        component = {
            "type": "library",
            "name": name,
            "bom-ref": f"vcpkg:{name}",
            "properties": [{"name": "lmms:source", "value": "vcpkg"}],
        }
        if features:
            component["properties"].append(
                {"name": "lmms:vcpkg-features", "value": ",".join(sorted(features))}
            )
        components.append(component)
    return components


def main() -> int:
    arg_parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    arg_parser.add_argument("-o", "--output", help="output file (default: stdout)")
    arg_parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="repository root (default: parent of this script's directory)",
    )
    args = arg_parser.parse_args()

    root = args.root
    components = submodule_components(root) + vcpkg_components(root)
    components.sort(key=lambda c: (c["bom-ref"], c["name"]))

    bom = {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "version": 1,
        "metadata": {
            "component": {
                "type": "application",
                "name": "lmms",
                "version": project_version(root),
                "bom-ref": "lmms",
                "licenses": [{"expression": "GPL-2.0-or-later"}],
            }
        },
        "components": components,
    }

    text = json.dumps(bom, indent=2) + "\n"
    if args.output:
        Path(args.output).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
