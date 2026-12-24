#!/usr/bin/env python3
"""Build the nagram-desktop .deb from the current source tree build."""

import argparse
import gzip
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[3]
ROOT = SRC.parent
OUT_RELEASE = SRC / "out" / "Release"
PACKAGE = "nagram-desktop"
ARCH = "amd64"
BINDIR = "/usr/bin"
MARKER = Path("/usr/share/NagramDesktop/externalupdater.d") / f"{PACKAGE}.conf"
GITHUB_FILE_LIMIT = 100 * 1024 * 1024

DEPENDS = [
    "libc6",
    "libpangocairo-1.0-0",
    "libcairo2",
    "libpangoft2-1.0-0",
    "libpango-1.0-0",
    "libfontconfig1",
    "libfreetype6",
    "libglib2.0-0t64",
    "libgtk-3-0t64",
    "libx11-6",
    "libxcb1",
    "libwayland-client0",
    "libdbus-1-3",
    "hicolor-icon-theme",
]
RECOMMENDS = [
    "libwebkit2gtk-4.1-0",
    "xdg-desktop-portal",
    "libpulse0",
    "libasound2t64",
    "libpipewire-0.3-0t64",
    "libva2",
    "geoclue-2.0",
]
ICONS = (
    ("icon16.png", "16x16"),
    ("icon16@2x.png", "16x16@2"),
    ("icon32.png", "32x32"),
    ("icon32@2x.png", "32x32@2"),
    ("icon48.png", "48x48"),
    ("icon48@2x.png", "48x48@2"),
    ("icon64.png", "64x64"),
    ("icon64@2x.png", "64x64@2"),
    ("icon128.png", "128x128"),
    ("icon128@2x.png", "128x128@2"),
    ("icon256.png", "256x256"),
    ("icon256@2x.png", "256x256@2"),
    ("icon512.png", "512x512"),
    ("icon512@2x.png", "512x512@2"),
)
SYMBOLIC_ICONS = (
    ("tray_monochrome.svg", "xyz.nextalone.nagram.desktop-symbolic.svg"),
    ("tray_monochrome_attention.svg", "xyz.nextalone.nagram.desktop-attention-symbolic.svg"),
    ("tray_monochrome_mute.svg", "xyz.nextalone.nagram.desktop-mute-symbolic.svg"),
)


class PackageError(Exception):
    pass


def version_parts(root=SRC):
    version = (root / "Telegram/build/version").read_text(encoding="utf-8")
    found = re.findall(r"^AppVersionStr +(\d+\.\d+\.\d+)$", version, re.MULTILINE)
    if len(found) != 1:
        raise PackageError("Telegram/build/version has no single AppVersionStr")
    nagram = (root / "Telegram/build/nagram_version").read_text(encoding="utf-8")
    revision = re.findall(r"^NagramRevision +([1-9][0-9]{0,2})$", nagram, re.MULTILINE)
    if len(revision) != 1:
        raise PackageError("Telegram/build/nagram_version has no single NagramRevision")
    return found[0], int(revision[0])


def deb_version(local_revision, root=SRC):
    if local_revision < 1:
        raise PackageError("local revision must be a positive integer")
    upstream, revision = version_parts(root)
    return f"{upstream}.{revision}+local{local_revision}"


def control_text(version, installed_size):
    return "\n".join(
        [
            f"Package: {PACKAGE}",
            f"Version: {version}",
            f"Architecture: {ARCH}",
            "Maintainer: Nagram Desktop Local Build <nagram-desktop@localhost>",
            f"Installed-Size: {installed_size}",
            "Depends: " + ", ".join(DEPENDS),
            "Recommends: " + ", ".join(RECOMMENDS),
            "Section: net",
            "Priority: optional",
            "Homepage: https://github.com/ChAndrey06/Nagram-Qt",
            "Description: Independent Telegram client based on Telegram Desktop",
            " Nagram Desktop is an independent Telegram client based on Telegram",
            " Desktop. This package carries the desktop entry, icons, D-Bus",
            " service and the current release binary.",
            "",
        ]
    )


def _write(path, data, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, str):
        data = data.encode("utf-8")
    path.write_bytes(data)
    path.chmod(mode)


def _install_file(src, dest, mode=0o644):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dest)
    dest.chmod(mode)


def _strip(path):
    subprocess.run(["strip", "--strip-unneeded", str(path)], check=True)


def build(local_revision, out_dir=None, release_root=OUT_RELEASE):
    version = deb_version(local_revision)
    release_root = Path(release_root)
    binary = release_root / "Nagram"
    helper = release_root / "NagramDesktop" / "TelegramWidgetHelper"
    for required in (binary, helper):
        if not required.is_file():
            raise PackageError(f"missing build output: {required}")
    build_dir = ROOT / "build" / "deb"
    if build_dir.exists():
        shutil.rmtree(build_dir)
    root = build_dir / "root"
    root.mkdir(parents=True)

    _install_file(binary, root / "usr/bin/Nagram", 0o755)
    _strip(root / "usr/bin/Nagram")
    _install_file(helper, root / "usr/bin/NagramDesktop/TelegramWidgetHelper", 0o755)
    _strip(root / "usr/bin/NagramDesktop/TelegramWidgetHelper")

    art = SRC / "Telegram/Resources/art"
    for source_name, size in ICONS:
        source = art / source_name
        if not source.is_file():
            raise PackageError(f"missing icon: {source}")
        dest = root / f"usr/share/icons/hicolor/{size}/apps/xyz.nextalone.nagram.desktop.png"
        _install_file(source, dest)
    for source_name, dest_name in SYMBOLIC_ICONS:
        source = SRC / "Telegram/Resources/icons" / source_name
        if not source.is_file():
            raise PackageError(f"missing symbolic icon: {source}")
        _install_file(source, root / "usr/share/icons/hicolor/symbolic/apps" / dest_name)

    xdg = SRC / "lib/xdg"
    _install_file(
        xdg / "xyz.nextalone.nagram.desktop.desktop",
        root / "usr/share/applications/xyz.nextalone.nagram.desktop.desktop",
    )
    _install_file(
        xdg / "xyz.nextalone.nagram.desktop.metainfo.xml",
        root / "usr/share/metainfo/xyz.nextalone.nagram.desktop.metainfo.xml",
    )
    service = (xdg / "xyz.nextalone.nagram.desktop.service").read_text(encoding="utf-8")
    service = service.replace("@CMAKE_INSTALL_FULL_BINDIR@", BINDIR)
    _write(root / "usr/share/dbus-1/services/xyz.nextalone.nagram.desktop.service", service)
    _write(root / MARKER.relative_to("/"), f"{BINDIR}/Nagram\n")

    doc = root / "usr/share/doc" / PACKAGE
    _write(
        doc / "copyright",
        """Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: Nagram Desktop
Source: https://github.com/ChAndrey06/Nagram-Qt
License: GPL-3.0-or-later WITH OpenSSL-exception
 Nagram Desktop is based on Telegram Desktop; upstream source, history,
 license and copyright notices remain with their respective authors.
 See /usr/share/doc/nagram-desktop/LICENSE.gz for the full license text.
""",
    )
    _install_file(SRC / "LICENSE", doc / "LICENSE")
    changelog = (
        f"nagram-desktop ({version}) local; urgency=medium\n\n"
        "  * Local build from the current Nagram Desktop source tree.\n\n"
        " -- Nagram Desktop Local Build <nagram-desktop@localhost>  "
        "Thu, 24 Dec 2026 00:00:00 +0000\n"
    )
    _write(doc / "changelog.Debian.gz", gzip.compress(changelog.encode(), mtime=0))

    files = sorted(p for p in root.rglob("*") if p.is_file())
    md5 = "\n".join(
        f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.relative_to(root).as_posix()}"
        for p in files
    ) + "\n"
    _write(root / "DEBIAN/md5sums", md5)
    installed_size = (sum(p.stat().st_size for p in files) + 1023) // 1024
    _write(root / "DEBIAN/control", control_text(version, installed_size))

    out_dir = Path(out_dir) if out_dir else ROOT / "dist"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / f"{PACKAGE}_{version}_{ARCH}.deb"
    if out.exists():
        out.unlink()
    subprocess.run(
        ["dpkg-deb", "--root-owner-group", "-Zxz", "-z9", "--build", str(root), str(out)],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    if out.stat().st_size >= GITHUB_FILE_LIMIT:
        raise PackageError(
            f"{out} is {out.stat().st_size} bytes, at or above 100 MiB"
        )
    return out, version


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--local", type=int, required=True)
    parser.add_argument("--out", default=None)
    args = parser.parse_args(argv)
    try:
        out, version = build(args.local, args.out)
    except (PackageError, OSError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 1
    print(f"{out} {out.stat().st_size} {version}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
