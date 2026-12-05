#!/usr/bin/env python3
"""Generate a CycloneDX 1.5 SBOM (JSON) for a ChessCpp build.

What went into the build, from the sources that know it:

  --vcpkg-root DIR   packages installed by vcpkg: a vcpkg root (classic mode)
                     or a build's vcpkg_installed folder (manifest mode); read
                     from the vcpkg/status file, without running vcpkg.
                     Use --triplet to pick one (default: all).
  --deb FILE         a .deb we built: its Depends: line, resolved to the
                     installed Debian/Ubuntu package versions (dpkg-query).
  --apt PKG ...      more Debian packages to list (e.g. build dependencies).
  --manifest         also list vcpkg.json dependencies not found elsewhere
                     (name only: no version is known for them).

Output is deterministic (sorted; serial number derived from the content;
timestamp from SOURCE_DATE_EPOCH if set), so the SBOM of a reproducible
build is itself reproducible.

  python3 tools/generate-sbom.py --deb build/linux-gcc/chesscpp_0.3.0_amd64.deb -o sbom.cdx.json
  python tools/generate-sbom.py --vcpkg-root C:/Users/me/vcpkg --triplet x64-windows -o sbom-windows.cdx.json

Scan it:  grype sbom:sbom.cdx.json      (or: osv-scanner --sbom=sbom.cdx.json)
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import subprocess
import sys
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def project_version() -> str:
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig")
    m = re.search(r"project\(\s*ChessCpp\s+VERSION\s+([0-9.]+)", text)
    return m.group(1) if m else "0.0.0"


def vcpkg_packages(root: Path, triplet: str | None) -> list[dict]:
    # classic mode: <vcpkg>/installed/vcpkg/status; manifest mode:
    # <build>/vcpkg_installed/vcpkg/status (pass the vcpkg_installed dir).
    status = root / "installed" / "vcpkg" / "status"
    if not status.exists():
        status = root / "vcpkg" / "status"
    if not status.exists():
        sys.exit(f"error: {status} not found (is {root} a vcpkg root with installed packages?)")
    out = []
    for para in status.read_text(encoding="utf-8").split("\n\n"):
        fields = {}
        for line in para.splitlines():
            if ":" in line and not line.startswith(" "):
                k, v = line.split(":", 1)
                fields[k.strip()] = v.strip()
        if "Package" not in fields or "Feature" in fields:  # feature paragraphs repeat the package
            continue
        if not fields.get("Status", "").endswith("installed") or "not-installed" in fields.get("Status", ""):
            continue
        arch = fields.get("Architecture", "")
        if triplet and arch != triplet:
            continue
        version = fields.get("Version", "")
        if fields.get("Port-Version", "0") not in ("", "0"):
            version += "#" + fields["Port-Version"]
        name = fields["Package"]
        out.append({
            "type": "library",
            "name": name,
            "version": version,
            "purl": f"pkg:generic/{name}@{version}?vcpkg_triplet={arch}",
            "properties": [{"name": "chesscpp:source", "value": "vcpkg"},
                           {"name": "vcpkg:triplet", "value": arch}],
        })
    return out


def os_release() -> tuple[str, str]:
    try:
        text = Path("/etc/os-release").read_text()
    except OSError:
        return "debian", ""
    vals = dict(re.findall(r'^(\w+)="?([^"\n]*)"?$', text, re.M))
    return vals.get("ID", "debian"), vals.get("VERSION_ID", "")


def deb_depends(deb: Path) -> list[str]:
    line = subprocess.run(["dpkg-deb", "-f", str(deb), "Depends"], check=True,
                          capture_output=True, text=True).stdout
    names = []
    for alt in line.split(","):
        first = alt.split("|")[0].strip()
        if first:
            names.append(re.split(r"[\s(]", first)[0])
    return names


def apt_packages(names: list[str]) -> list[dict]:
    distro, release = os_release()
    out = []
    for name in sorted(set(names)):
        r = subprocess.run(["dpkg-query", "-W", "-f=${Package}\t${Version}\t${Architecture}\n", name],
                           capture_output=True, text=True)
        if r.returncode != 0 or not r.stdout.strip():
            print(f"warning: {name} is not installed; listed without a version", file=sys.stderr)
            out.append({"type": "library", "name": name, "purl": f"pkg:deb/{distro}/{name}"})
            continue
        pkg, version, arch = r.stdout.splitlines()[0].split("\t")
        qualifiers = f"arch={arch}" + (f"&distro={distro}-{release}" if release else "")
        out.append({
            "type": "library",
            "name": pkg,
            "version": version,
            "purl": f"pkg:deb/{distro}/{pkg}@{version}?{qualifiers}",
            "properties": [{"name": "chesscpp:source", "value": "apt"}],
        })
    return out


def manifest_packages(known: set[str]) -> list[dict]:
    manifest = json.loads((ROOT / "vcpkg.json").read_text(encoding="utf-8"))
    out = []
    for dep in manifest.get("dependencies", []):
        name = dep if isinstance(dep, str) else dep["name"]
        if name not in known:
            out.append({"type": "library", "name": name, "purl": f"pkg:generic/{name}",
                        "properties": [{"name": "chesscpp:source", "value": "vcpkg.json (version unknown)"}]})
    return out


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--vcpkg-root", type=Path)
    ap.add_argument("--triplet")
    ap.add_argument("--deb", type=Path)
    ap.add_argument("--apt", nargs="*", default=[])
    ap.add_argument("--manifest", action="store_true")
    ap.add_argument("--name", default="chesscpp")
    ap.add_argument("-o", "--output", type=Path)
    args = ap.parse_args()

    components: list[dict] = []
    if args.vcpkg_root:
        components += vcpkg_packages(args.vcpkg_root, args.triplet)
    apt_names = list(args.apt)
    if args.deb:
        apt_names += deb_depends(args.deb)
    if apt_names:
        components += apt_packages(apt_names)
    if args.manifest:
        components += manifest_packages({c["name"] for c in components})

    for c in components:
        c["bom-ref"] = c["purl"]
    components.sort(key=lambda c: c["bom-ref"])

    version = project_version()
    root_ref = f"pkg:generic/{args.name}@{version}"
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    when = dt.datetime.fromtimestamp(int(epoch), dt.timezone.utc) if epoch else dt.datetime.now(dt.timezone.utc)

    bom = {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "version": 1,
        "metadata": {
            "timestamp": when.replace(microsecond=0).isoformat().replace("+00:00", "Z"),
            "tools": {"components": [{"type": "application", "name": "chesscpp generate-sbom.py"}]},
            "component": {"type": "application", "name": args.name, "version": version,
                          "bom-ref": root_ref, "purl": root_ref},
        },
        "components": components,
        "dependencies": [{"ref": root_ref, "dependsOn": [c["bom-ref"] for c in components]}]
                        + [{"ref": c["bom-ref"], "dependsOn": []} for c in components],
    }
    body = json.dumps(bom, sort_keys=True)
    bom["serialNumber"] = f"urn:uuid:{uuid.uuid5(uuid.NAMESPACE_URL, body)}"
    text = json.dumps(bom, indent=2, sort_keys=True) + "\n"
    if args.output:
        args.output.write_text(text, encoding="utf-8")
        print(f"wrote {args.output}: {len(components)} components", file=sys.stderr)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
