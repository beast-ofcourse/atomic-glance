#!/usr/bin/env python3
"""Create a deterministic release archive and SHA256SUMS entry for Atomic Glance."""

import argparse
import gzip
import hashlib
import os
from pathlib import Path
import shutil
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
ARCHIVE_DOCS = [
    "LICENSE",
    "README.md",
    "CHANGELOG.md",
    "PDF_ENGINE_ARCHITECTURE.md",
    "PDF_ENGINE_PERFORMANCE.md",
    "CONTRIBUTING.md",
]


def deterministic_epoch() -> int:
    value = os.environ.get("SOURCE_DATE_EPOCH")
    if value and value.isdigit():
        return int(value)
    return 0


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def make_tar_gz(source: Path, archive: Path, epoch: int) -> None:
    root_name = source.name
    with archive.open("wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=epoch, compresslevel=9) as gz:
            with tarfile.open(fileobj=gz, mode="w") as tar:
                root_info = tarfile.TarInfo(name=root_name)
                root_info.type = tarfile.DIRTYPE
                root_info.mode = 0o755
                root_info.mtime = epoch
                tar.addfile(root_info)
                for path in sorted(source.rglob("*")):
                    rel = Path(root_name) / path.relative_to(source)
                    info = tarfile.TarInfo(name=rel.as_posix())
                    if path.is_dir():
                        info.type = tarfile.DIRTYPE
                        info.mode = 0o755
                        tar.addfile(info)
                        continue
                    data = path.read_bytes()
                    info.type = tarfile.REGTYPE
                    info.size = len(data)
                    info.mode = 0o755 if path.suffix in {"", ".sh"} else 0o644
                    info.mtime = epoch
                    info.uid = info.gid = 0
                    info.uname = info.gname = ""
                    tar.addfile(info, __import__("io").BytesIO(data))


def make_zip(source: Path, archive: Path, epoch: int) -> None:
    # ZIP timestamps store seconds since 1980; clamp to 1980-01-01 for reproducibility.
    date_time = (1980, 1, 1, 0, 0, 0)
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        root_name = source.name
        root_info = zipfile.ZipInfo(filename=root_name + "/", date_time=date_time)
        root_info.external_attr = (0o040755 << 16)
        root_info.create_system = 3
        zf.writestr(root_info, b"")
        for path in sorted(source.rglob("*")):
            rel = Path(root_name) / path.relative_to(source)
            if path.is_dir():
                info = zipfile.ZipInfo(filename=rel.as_posix() + "/", date_time=date_time)
                info.external_attr = (0o040755 << 16)
                zf.writestr(info, b"")
                continue
            info = zipfile.ZipInfo(filename=rel.as_posix(), date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            mode = 0o100755 if path.suffix in {"", ".sh"} else 0o100644
            info.external_attr = (mode << 16)
            info.create_system = 3
            zf.writestr(info, path.read_bytes())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--os", required=True, choices=["linux", "macos", "windows"])
    parser.add_argument("--arch", required=True)
    parser.add_argument("--out-dir", required=True, type=Path)
    parser.add_argument("--runtime-dir", type=Path,
                        help="Optional directory whose contents (DLLs, share/, lib/) are merged into the archive root")
    args = parser.parse_args()

    build_dir: Path = args.build_dir
    out_dir: Path = args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    epoch = deterministic_epoch()
    stem = f"atomic-glance-{args.version}-{args.os}-{args.arch}"
    stage = out_dir / f"_stage-{stem}"
    if stage.exists():
        shutil.rmtree(stage)
    root = stage / stem
    (root / "bin").mkdir(parents=True)
    (root / "share" / "atomic-glance").mkdir(parents=True)

    exe_suffix = ".exe" if args.os == "windows" else ""
    binaries = [f"atomic-glance{exe_suffix}", f"atomic-glance-cli{exe_suffix}"]
    files = []
    for name in binaries:
        src = build_dir / name
        if not src.is_file():
            raise SystemExit(f"missing required binary: {src}")
        dst = root / "bin" / name
        shutil.copy2(src, dst)
        dst.chmod(0o755)
        files.append(f"bin/{name}")

    extensions = build_dir / "extensions"
    if not extensions.is_dir():
        extensions = ROOT / "extensions"
    if extensions.is_dir():
        for path in sorted(extensions.rglob("*")):
            rel = Path("share/atomic-glance/extensions") / path.relative_to(extensions)
            target = root / rel
            if path.is_dir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)
                files.append(rel.as_posix())

    if args.runtime_dir is not None:
        if not args.runtime_dir.is_dir():
            raise SystemExit(f"missing runtime directory: {args.runtime_dir}")
        runtime_root = args.runtime_dir.resolve()
        for path in sorted(runtime_root.rglob("*")):
            rel = path.relative_to(runtime_root)
            target = root / rel
            if path.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
            rel_posix = rel.as_posix()
            if rel_posix not in files:
                files.append(rel_posix)

    for name in ARCHIVE_DOCS:
        doc = ROOT / name
        if doc.is_file():
            shutil.copy2(doc, root / name)
            files.append(name)

    (root / "MANIFEST.txt").write_text("\n".join(sorted(files)) + "\n", encoding="utf-8")
    files.append("MANIFEST.txt")
    if args.os == "windows":
        uninstall = root / "UNINSTALL.ps1"
        uninstall.write_text(
            "param([string]$InstallDir = $PSScriptRoot)\n"
            "$manifest = Join-Path $InstallDir 'MANIFEST.txt'\n"
            "if (Test-Path $manifest) {\n"
            "  Get-Content $manifest | ForEach-Object {\n"
            "    $target = Join-Path $InstallDir $_\n"
            "    if (Test-Path $target) { Remove-Item -LiteralPath $target -Force }\n"
            "  }\n"
            "}\n"
            "Write-Host 'Atomic Glance files removed.'\n",
            encoding="utf-8",
        )
        files.append("UNINSTALL.ps1")
    else:
        uninstall = root / "UNINSTALL.sh"
        uninstall.write_text(
            "#!/bin/sh\n"
            "set -eu\n"
            "DIR=${1:-$(CDPATH= cd -- \"$(dirname -- \"$0\")\" && pwd)}\n"
            "if [ -f \"$DIR/MANIFEST.txt\" ]; then\n"
            "  while IFS= read -r rel; do\n"
            "    [ -n \"$rel\" ] || continue\n"
            "    rm -f -- \"$DIR/$rel\"\n"
            "  done < \"$DIR/MANIFEST.txt\"\n"
            "fi\n"
            "rm -f -- \"$DIR/MANIFEST.txt\" \"$DIR/UNINSTALL.sh\"\n"
            "echo 'Atomic Glance files removed.'\n",
            encoding="utf-8",
        )
        uninstall.chmod(0o755)
        files.append("UNINSTALL.sh")

    archive = out_dir / (stem + (".zip" if args.os == "windows" else ".tar.gz"))
    if args.os == "windows":
        make_zip(root, archive, epoch)
    else:
        make_tar_gz(root, archive, epoch)
    shutil.rmtree(stage)

    sums = out_dir / "SHA256SUMS.txt"
    lines = []
    if sums.is_file():
        lines = [line for line in sums.read_text(encoding="utf-8").splitlines() if line.strip()]
    entry = f"{sha256(archive)}  {archive.name}"
    lines = [line for line in lines if not line.endswith("  " + archive.name)]
    lines.append(entry)
    sums.write_text("\n".join(sorted(lines)) + "\n", encoding="utf-8")
    print(entry)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
