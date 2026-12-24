#!/usr/bin/env python3
"""Generate the signed public APT repo and publish it to the fork's apt-repo branch."""

import argparse
import gzip
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from email.utils import formatdate
from pathlib import Path

SRC = Path(__file__).resolve().parents[3]
ROOT = SRC.parent
SIGN_DIR = ROOT / "apt-signing"
GNUPGHOME = SIGN_DIR / "gnupg"
PUBLIC_GPG = SIGN_DIR / "nagram-apt-keyring.gpg"
PUBLIC_ASC = SIGN_DIR / "nagram-apt-keyring.asc"
LOCAL_PROPERTIES = Path(os.environ.get("NAGRAM_LOCAL_PROPERTIES", str(ROOT / "local.properties")))
REPO_OWNER = "ChAndrey06"
REPO_NAME = "Nagram-Qt"
REPO_URL = f"https://github.com/{REPO_OWNER}/{REPO_NAME}.git"
RAW_BASE = f"https://raw.githubusercontent.com/{REPO_OWNER}/{REPO_NAME}/apt-repo"
BRANCH = "apt-repo"
AUTHOR_NAME = "ChAndrey06"
AUTHOR_EMAIL = "121525251+ChAndrey06@users.noreply.github.com"
SAFE = re.compile(r"[^A-Za-z0-9._-]")
DEB_NAME = re.compile(r"^nagram-desktop_[0-9A-Za-z._+-]+_amd64\.deb$")

INSTALL_SH = r"""#!/bin/sh
# One-line install for Nagram Desktop (Ubuntu/Debian amd64):
#   curl -fsSL https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo/install.sh | sudo bash
set -eu
if [ "$(id -u)" -ne 0 ]; then
    echo "Run as root (for example: curl -fsSL ... | sudo bash)" >&2
    exit 1
fi
BASE="https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo"
KEYRING="/etc/apt/keyrings/nagram-desktop-apt.gpg"
SOURCES="/etc/apt/sources.list.d/nagram-desktop.list"
install -d -m 755 /etc/apt/keyrings
curl -fsSL "$BASE/nagram-apt-keyring.gpg" -o "$KEYRING"
chmod 644 "$KEYRING"
printf '%s\n' \
    "deb [signed-by=$KEYRING] $BASE/ ./" \
    > "$SOURCES"
chmod 644 "$SOURCES"
apt-get update
DEBIAN_FRONTEND=noninteractive apt-get install -y nagram-desktop
"""
# The branch holds these metadata files; .deb names are sanitized.
META = {
    "Packages",
    "Packages.gz",
    "Release",
    "InRelease",
    "Release.gpg",
    "nagram-apt-keyring.gpg",
    "nagram-apt-keyring.asc",
    "install.sh",
}


class AptRepoError(Exception):
    pass


def run(command, **kwargs):
    kwargs.setdefault("check", True)
    return subprocess.run(command, **kwargs)


def git_auth():
    return [
        "-c",
        "credential.helper=",
        "-c",
        "credential.helper=!gh auth git-credential",
    ]


def sanitize(name):
    return SAFE.sub(".", name)


def deb_field(deb, field):
    out = run(
        ["dpkg-deb", "--field", str(deb), field],
        capture_output=True,
        text=True,
    ).stdout
    if field == "Description":
        return out.rstrip("\n")
    return out.strip().splitlines()[0] if out.strip() else ""


def deb_version(deb):
    return deb_field(deb, "Version")


def version_gt(left, right):
    if left == right:
        return False
    return subprocess.run(["dpkg", "--compare-versions", left, "gt", right]).returncode == 0


def sort_versions_desc(versions):
    result = []
    for version in versions:
        for i, existing in enumerate(result):
            if version_gt(version, existing):
                result.insert(i, version)
                break
        else:
            result.append(version)
    return result


def release_metadata(repo_dir, debs):
    entries = []
    for source, asset in debs:
        dest = repo_dir / asset
        if source.resolve() != dest.resolve():
            shutil.copyfile(source, dest)
        dest.chmod(0o644)
        entries.append((deb_field(dest, "Package"), deb_version(dest), asset))
    entries.sort(key=lambda item: (item[0], item[1]))
    stanzas = []
    for package, version, asset in entries:
        deb = repo_dir / asset
        data = deb.read_bytes()
        lines = [
            f"Package: {package}",
            f"Version: {version}",
            f"Architecture: {deb_field(deb, 'Architecture')}",
            f"Maintainer: {deb_field(deb, 'Maintainer')}",
            f"Installed-Size: {deb_field(deb, 'Installed-Size')}",
            f"Depends: {deb_field(deb, 'Depends')}",
            f"Recommends: {deb_field(deb, 'Recommends')}",
            f"Section: {deb_field(deb, 'Section')}",
            f"Priority: {deb_field(deb, 'Priority')}",
            f"Homepage: {deb_field(deb, 'Homepage')}",
            f"Filename: ./{asset}",
            f"Size: {len(data)}",
            f"MD5sum: {hashlib.md5(data).hexdigest()}",
            f"SHA256: {hashlib.sha256(data).hexdigest()}",
            f"SHA512: {hashlib.sha512(data).hexdigest()}",
            f"Description: {deb_field(deb, 'Description')}",
        ]
        stanzas.append("\n".join(lines))
    packages = "\n\n".join(stanzas) + "\n"
    (repo_dir / "Packages").write_text(packages, encoding="utf-8")
    (repo_dir / "Packages.gz").write_bytes(gzip.compress(packages.encode(), mtime=0))
    sums = {}
    for name in ("Packages", "Packages.gz"):
        data = (repo_dir / name).read_bytes()
        sums[name] = (
            len(data),
            hashlib.md5(data).hexdigest(),
            hashlib.sha256(data).hexdigest(),
            hashlib.sha512(data).hexdigest(),
        )
    lines = [
        "Origin: Nagram Desktop",
        "Label: Nagram Desktop",
        "Suite: stable",
        "Codename: stable",
        f"Date: {formatdate(usegmt=True)}",
        "Architectures: amd64",
        "Components: main",
        "Description: Signed Nagram Desktop APT repository",
        "MD5Sum:",
    ]
    for name in ("Packages", "Packages.gz"):
        size, md5, _, _ = sums[name]
        lines.append(f" {md5} {size} {name}")
    lines.append("SHA256:")
    for name in ("Packages", "Packages.gz"):
        size, _, sha256, _ = sums[name]
        lines.append(f" {sha256} {size} {name}")
    lines.append("SHA512:")
    for name in ("Packages", "Packages.gz"):
        size, _, _, sha512 = sums[name]
        lines.append(f" {sha512} {size} {name}")
    release = "\n".join(lines) + "\n"
    (repo_dir / "Release").write_text(release, encoding="utf-8")
    gpg_common = [
        "gpg",
        "--homedir",
        str(GNUPGHOME),
        "--batch",
        "--yes",
        "--pinentry-mode",
        "loopback",
        "--passphrase",
        "",
        "--digest-algo",
        "SHA256",
    ]
    run(
        gpg_common
        + ["--clearsign", "--output", str(repo_dir / "InRelease"), str(repo_dir / "Release")],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    run(
        gpg_common
        + ["--armor", "--detach-sign", "--output", str(repo_dir / "Release.gpg"), str(repo_dir / "Release")],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def fetch_branch_debs():
    tmp = Path(tempfile.mkdtemp(prefix="apt-fetch-", dir=ROOT / "build"))
    refs = run(
        ["git", *git_auth(), "ls-remote", "--heads", REPO_URL, BRANCH],
        capture_output=True,
        text=True,
    ).stdout.strip()
    if not refs:
        return tmp, []
    run(["git", "-C", str(tmp), "init", "-q"])
    run(["git", "-C", str(tmp), "remote", "add", "origin", REPO_URL])
    run(
        ["git", *git_auth(), "-C", str(tmp), "fetch", "--quiet", "--depth", "1", "origin", BRANCH],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    run(["git", "-C", str(tmp), "checkout", "--quiet", "FETCH_HEAD"])
    debs = []
    for path in sorted(tmp.glob("*.deb")):
        try:
            debs.append((path, path.name, deb_version(path)))
        except subprocess.CalledProcessError:
            pass
    return tmp, debs


def secret_values():
    values = []
    props = LOCAL_PROPERTIES
    if props.is_file():
        for line in props.read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                key, value = line.split("=", 1)
                if key.strip() in ("TELEGRAM_APP_ID", "TELEGRAM_APP_HASH", "KEYSTORE_PASS", "ALIAS_PASS"):
                    value = value.strip()
                    if len(value) >= 4:
                        values.append(value.encode())
    return values


def check_branch_files(stage):
    forbidden = (
        b"BEGIN OPENSSH PRIVATE KEY",
        b"BEGIN PGP PRIVATE KEY",
        b"BEGIN RSA PRIVATE KEY",
        b"KEYSTORE_PASS",
        b"TELEGRAM_APP_ID",
        b"TELEGRAM_APP_HASH",
    )
    values = secret_values()
    for path in stage.rglob("*"):
        if ".git" in path.parts or not path.is_file():
            continue
        rel = path.relative_to(stage).as_posix()
        if rel not in META and not re.fullmatch(r"nagram-desktop_[0-9A-Za-z._+-]+_amd64\.deb", path.name):
            raise AptRepoError(f"unexpected file in apt repo: {rel}")
        if path.suffix == ".deb":
            continue
        data = path.read_bytes()
        for marker in forbidden:
            if marker in data:
                raise AptRepoError(f"forbidden secret marker in {rel}")
        for value in values:
            if value in data:
                raise AptRepoError(f"credential value found in {rel}")


def publish(debs=None, deb=None, keep=2, only=False):
    """Publish apt-repo branch with the new deb and newest existing versions."""
    (ROOT / "build").mkdir(exist_ok=True)
    out = run(["gh", "api", f"repos/{REPO_OWNER}/{REPO_NAME}", "--jq", ".private"], capture_output=True, text=True).stdout.strip()
    if out != "false":
        raise AptRepoError(f"{REPO_OWNER}/{REPO_NAME} is not confirmed public")
    fetch_tmp, existing = fetch_branch_debs()
    try:
        if deb is not None:
            deb = Path(deb).resolve()
            if not deb.is_file():
                raise AptRepoError(f"missing deb: {deb}")
            new_version = deb_version(deb)
            new_asset = sanitize(deb.name)
            candidates = [(deb, new_asset, new_version)]
            if not only:
                for old, name, version in existing:
                    if version == new_version:
                        continue
                    candidates.append((old, sanitize(name), version))
            by_version = {}
            for path, asset, version in candidates:
                by_version.setdefault(version, (path, asset))
            order = sort_versions_desc(list(by_version.keys()))
            if only:
                order = [new_version]
            selected_versions = order[: max(1, keep)]
            selected = [by_version[v] for v in selected_versions]
        elif debs:
            selected = [(Path(p).resolve(), sanitize(Path(p).name)) for p in debs]
        else:
            raise AptRepoError("no deb given")

        stage = ROOT / "build" / "apt-stage"
        if stage.exists():
            shutil.rmtree(stage)
        stage.mkdir(parents=True)
        final = []
        for source, asset in selected:
            dest = stage / asset
            shutil.copyfile(source, dest)
            dest.chmod(0o644)
            final.append((dest, asset))
        release_metadata(stage, final)
        shutil.copyfile(PUBLIC_GPG, stage / "nagram-apt-keyring.gpg")
        shutil.copyfile(PUBLIC_ASC, stage / "nagram-apt-keyring.asc")
        (stage / "install.sh").write_text(INSTALL_SH, encoding="utf-8")
        for path in stage.iterdir():
            if path.is_file():
                path.chmod(0o644)
        check_branch_files(stage)

        run(["git", "-C", str(stage), "init", "-q", "-b", BRANCH])
        run(["git", "-C", str(stage), "add", "-A"])
        env = os.environ.copy()
        env.update(
            {
                "GIT_AUTHOR_NAME": AUTHOR_NAME,
                "GIT_AUTHOR_EMAIL": AUTHOR_EMAIL,
                "GIT_COMMITTER_NAME": AUTHOR_NAME,
                "GIT_COMMITTER_EMAIL": AUTHOR_EMAIL,
            }
        )
        run(
            ["git", "-C", str(stage), "commit", "-q", "-m", "Update APT repository"],
            env=env,
        )
        run(["git", "-C", str(stage), "remote", "add", "origin", REPO_URL])
        run(
            ["git", *git_auth(), "-C", str(stage), "push", "--quiet", "--force", "origin", f"HEAD:{BRANCH}"],
            capture_output=True,
            text=True,
        )
        return stage, [version for _, version in selected]
    finally:
        shutil.rmtree(fetch_tmp, ignore_errors=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--deb", help="new .deb to publish")
    parser.add_argument("--only", action="store_true", help="drop all other versions")
    parser.add_argument("--keep", type=int, default=2)
    args = parser.parse_args(argv)
    try:
        stage, versions = publish(deb=args.deb, keep=args.keep, only=args.only)
    except (AptRepoError, OSError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 1
    print(f"apt branch pushed from {stage}: {', '.join(versions)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
