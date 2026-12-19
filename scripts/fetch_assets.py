#!/usr/bin/env python3
"""Fetch and extract the scene packages described by a manifest.

The repository does not carry the multi-gigabyte scene archives.  This script verifies and caches
them under a git-ignored directory, extracts only the glTF, its referenced buffers and images, and
the package's credit notice, and writes a small provenance record beside them.  It is intentionally
standard-library only so a clean Linux or Windows checkout can fetch a scene without extra tools.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import posixpath
import shutil
import sys
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HASH_CHUNK = 8 * 1024 * 1024


class FetchError(RuntimeError):
    """A manifest, archive or extraction error that should be printed without a traceback."""


def format_bytes(size: int) -> str:
    value = float(size)
    for unit in ("B", "KiB", "MiB", "GiB"):
        if value < 1024.0 or unit == "GiB":
            return f"{value:.2f} {unit}" if unit != "B" else f"{int(value)} B"
        value /= 1024.0
    return f"{size} B"


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while True:
            block = stream.read(HASH_CHUNK)
            if not block:
                break
            digest.update(block)
    return digest.hexdigest()


def download(url: str, target: Path, expected_bytes: int) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".part")
    print(f"downloading {url}")
    request = urllib.request.Request(url, headers={"User-Agent": "muyo-asset-fetch/1"})
    try:
        with urllib.request.urlopen(request, timeout=120) as response, partial.open("wb") as out:
            total = int(response.headers.get("Content-Length", "0")) or expected_bytes
            written = 0
            last_decile = -1
            while True:
                block = response.read(HASH_CHUNK)
                if not block:
                    break
                out.write(block)
                written += len(block)
                if total > 0:
                    decile = written * 10 // total
                    if decile != last_decile:
                        print(f"  {written / total * 100.0:5.1f}% ({format_bytes(written)})")
                        last_decile = decile
    except Exception:
        partial.unlink(missing_ok=True)
        raise
    if expected_bytes and partial.stat().st_size != expected_bytes:
        actual = partial.stat().st_size
        partial.unlink(missing_ok=True)
        raise FetchError(f"{target.name}: downloaded {actual} bytes, expected {expected_bytes}")
    partial.replace(target)


def verify_archive(path: Path, expected_bytes: int, expected_sha256: str) -> bool:
    if not path.is_file():
        return False
    if expected_bytes and path.stat().st_size != expected_bytes:
        return False
    return sha256_file(path) == expected_sha256


def find_archive(package: dict, downloads_dir: Path, offline: bool) -> Path:
    filename = package["file"]
    local_candidates = [downloads_dir / filename, Path.home() / "Downloads" / filename]
    for candidate in local_candidates:
        if not candidate.is_file():
            continue
        if verify_archive(candidate, package.get("bytes", 0), package["sha256"]):
            if candidate != downloads_dir / filename:
                print(f"using local {candidate}")
            return candidate
        print(f"ignoring {candidate}: size or sha256 does not match the manifest", file=sys.stderr)

    target = downloads_dir / filename
    if offline:
        raise FetchError(f"{filename}: not present and --offline was requested")
    download(package["url"], target, package.get("bytes", 0))
    if not verify_archive(target, package.get("bytes", 0), package["sha256"]):
        raise FetchError(f"{filename}: downloaded archive does not match the manifest's size/sha256")
    return target


def decode_gltf_uri(uri: str) -> str | None:
    """Return the archive-local path a glTF URI names, or None for embedded data."""
    if not uri or uri.startswith("data:"):
        return None
    if "://" in uri:
        raise FetchError(f"external URI scheme in glTF is not supported: {uri}")
    # glTF URIs are URL-encoded paths; strip query/fragment before comparing with ZIP names.
    parsed = urllib.parse.urlsplit(uri)
    path = urllib.parse.unquote(parsed.path)
    return path.replace("\\", "/")


def referenced_archive_files(archive: zipfile.ZipFile, gltf_path: str) -> tuple[list[str], list[str]]:
    """Return (all files to extract, glTF-referenced auxiliary files) for one scene."""
    if gltf_path.lower().endswith(".glb"):
        return [gltf_path], []
    try:
        raw = archive.read(gltf_path)
    except KeyError as error:
        raise FetchError(f"archive has no {gltf_path}") from error
    try:
        document = json.loads(raw.decode("utf-8-sig"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise FetchError(f"{gltf_path}: not valid glTF JSON: {error}") from error

    base_dir = posixpath.dirname(gltf_path)
    wanted = [gltf_path]
    auxiliary: list[str] = []

    def add_uri(uri: object) -> None:
        if not isinstance(uri, str):
            return
        relative = decode_gltf_uri(uri)
        if relative is None:
            return
        name = posixpath.normpath(posixpath.join(base_dir, relative))
        if name.startswith("../") or name == ".." or name.startswith("/"):
            raise FetchError(f"{gltf_path}: URI escapes the archive: {uri}")
        if name not in wanted:
            wanted.append(name)
            auxiliary.append(name)

    for buffer in document.get("buffers", []):
        add_uri(buffer.get("uri"))
    for image in document.get("images", []):
        # Images with a bufferView are embedded in a binary buffer and need no separate file.
        if "uri" in image:
            add_uri(image.get("uri"))

    return wanted, auxiliary


def extract_package(archive_path: Path, package: dict, destination: Path) -> None:
    scene = package["scene"]
    credits = package.get("credits")
    print(f"extracting {package['id']} ({archive_path.name})")
    try:
        with zipfile.ZipFile(archive_path) as archive:
            wanted, auxiliary = referenced_archive_files(archive, scene)
            if credits:
                wanted.append(credits)
            names = set(archive.namelist())
            missing = [name for name in wanted if name not in names]
            if missing:
                raise FetchError(
                    f"{package['file']}: missing referenced file(s): " + ", ".join(missing[:5])
                )
            # Extract into the manifest's destination; every path came from the archive listing
            # (after glTF URI normalization and a containment check), not from shell input.
            for name in wanted:
                target = destination / name
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(name) as source, target.open("wb") as out:
                    shutil.copyfileobj(source, out, length=1024 * 1024)
    except zipfile.BadZipFile as error:
        raise FetchError(f"{archive_path.name}: not a readable ZIP archive") from error

    total = sum((destination / name).stat().st_size for name in wanted)
    print(
        f"  {package['scene']}: {len(auxiliary)} auxiliary files, "
        f"{format_bytes(total)} extracted"
    )


def load_manifest(path: Path) -> dict:
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise FetchError(f"{path}: cannot read manifest: {error}") from error
    if manifest.get("schema") != 1:
        raise FetchError(f"{path}: unsupported manifest schema {manifest.get('schema')!r}")
    return manifest


def select_packages(manifest: dict, groups: list[str]) -> list[dict]:
    wanted = []
    for group in groups:
        if group not in manifest["groups"]:
            raise FetchError(f"unknown group '{group}' (known: {', '.join(manifest['groups'])})")
        for package_id in manifest["groups"][group]:
            if package_id not in wanted:
                wanted.append(package_id)
    by_id = {package["id"]: package for package in manifest["packages"]}
    missing = [package_id for package_id in wanted if package_id not in by_id]
    if missing:
        raise FetchError(f"manifest groups name missing package(s): {', '.join(missing)}")
    return [by_id[package_id] for package_id in wanted]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--manifest",
        type=Path,
        default=REPO_ROOT / "scripts" / "manifests" / "intel_sponza.json",
        help="scene manifest to read (default: scripts/manifests/intel_sponza.json)",
    )
    parser.add_argument(
        "--group",
        action="append",
        help="group to fetch; may be repeated (default: the manifest's defaultGroups)",
    )
    parser.add_argument("--offline", action="store_true", help="fail instead of downloading missing archives")
    parser.add_argument("--force", action="store_true", help="re-extract files already present in the destination")
    args = parser.parse_args(argv)

    try:
        manifest = load_manifest(args.manifest)
        groups = args.group or manifest.get("defaultGroups") or ["core"]
        packages = select_packages(manifest, groups)
        destination = (REPO_ROOT / manifest["destination"]).resolve()
        downloads = (REPO_ROOT / manifest.get("downloads", ".cache/assets/downloads")).resolve()
        destination.mkdir(parents=True, exist_ok=True)
        downloads.mkdir(parents=True, exist_ok=True)

        records = []
        for package in packages:
            archive = find_archive(package, downloads, args.offline)
            marker = destination / ".fetched" / f"{package['id']}.json"
            previous = None
            if marker.is_file():
                try:
                    previous = json.loads(marker.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError):
                    previous = None
            already_extracted = (
                not args.force
                and previous is not None
                and previous.get("sha256") == package["sha256"]
                and previous.get("scene") == package["scene"]
            )
            if already_extracted:
                print(f"{package['scene']}: already extracted")
            else:
                extract_package(archive, package, destination)
                marker.parent.mkdir(parents=True, exist_ok=True)
                marker.write_text(
                    json.dumps({"sha256": package["sha256"], "scene": package["scene"]}) + "\n",
                    encoding="utf-8",
                )
            records.append(
                {
                    "id": package["id"],
                    "title": package.get("title", package["id"]),
                    "file": package["file"],
                    "sha256": package["sha256"],
                    "scene": package["scene"],
                    "credits": package.get("credits"),
                }
            )

        provenance = destination / "provenance.json"
        provenance.write_text(
            json.dumps(
                {
                    "manifest": str(args.manifest.relative_to(REPO_ROOT))
                    if args.manifest.is_relative_to(REPO_ROOT)
                    else str(args.manifest),
                    "groups": groups,
                    "sourcePage": manifest.get("sourcePage"),
                    "license": manifest.get("license"),
                    "packages": records,
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
        )
        print(f"extracted scenes are under {destination}")
        print(f"package hashes and credits are recorded in {provenance}")
    except FetchError as error:
        print(f"fetch_assets: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
