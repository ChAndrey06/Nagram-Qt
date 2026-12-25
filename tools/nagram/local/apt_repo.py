#!/usr/bin/env python3
"""Publish the signed APT repository: small install files on apt-repo, packages/index in GitHub release apt-pool."""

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
REPO = f"{REPO_OWNER}/{REPO_NAME}"
REPO_URL = f"https://github.com/{REPO}.git"
RAW_BASE = f"https://raw.githubusercontent.com/{REPO}/apt-repo"
REPO_BASE = f"https://github.com/{REPO}/releases/download/apt-pool"
BRANCH = "apt-repo"
POOL_RELEASE = "apt-pool"
AUTHOR_NAME = "ChAndrey06"
AUTHOR_EMAIL = "121525251+ChAndrey06@users.noreply.github.com"
ASSET_RE = re.compile(r"^nagram-desktop_([0-9A-Za-z._~-]+)_amd64\.deb$")
DEB_FIELDS = (
    "Package",
    "Version",
    "Architecture",
    "Maintainer",
    "Installed-Size",
    "Section",
    "Priority",
    "Homepage",
)

INSTALL_SH = r"""#!/bin/sh
# One-line install for Nagram Desktop (Ubuntu/Debian amd64):
#   curl -fsSL https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo/install.sh | sudo bash
set -eu
if [ "$(id -u)" -ne 0 ]; then
    echo "Run as root (for example: curl -fsSL ... | sudo bash)" >&2
    exit 1
fi
BASE="https://github.com/ChAndrey06/Nagram-Qt/releases/download/apt-pool"
KEY_URL="https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo/nagram-apt-keyring.gpg"
KEYRING="/etc/apt/keyrings/nagram-desktop-apt.gpg"
SOURCES="/etc/apt/sources.list.d/nagram-desktop.list"
install -d -m 755 /etc/apt/keyrings
curl -fsSL "$KEY_URL" -o "$KEYRING"
chmod 644 "$KEYRING"
printf '%s\n' \
    "deb [signed-by=$KEYRING] $BASE/ ./" \
    > "$SOURCES"
chmod 644 "$SOURCES"
apt-get update
DEBIAN_FRONTEND=noninteractive apt-get install -y nagram-desktop
"""
BRANCH_FILES = {
    "install.sh",
    "nagram-apt-keyring.gpg",
    "nagram-apt-keyring.asc",
    "published-versions.txt",
}
META_FILES = {
    "Packages",
    "Packages.gz",
    "Release",
    "InRelease",
    "Release.gpg",
    "nagram-apt-keyring.gpg",
    "nagram-apt-keyring.asc",
    "published-versions.txt",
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


def asset_name(version):
    if "+" in version:
        safe = version.replace("+", "_")
    else:
        safe = version.replace("~", "_")
    name = f"nagram-desktop_{safe}_amd64.deb"
    if not ASSET_RE.fullmatch(name):
        raise AptRepoError(f"cannot encode version {version!r} in an asset name")
    return name


def version_from_asset(name):
    match = ASSET_RE.fullmatch(name)
    if not match:
        raise AptRepoError(f"not a package asset: {name}")
    raw = match.group(1)
    if "_local" not in raw:
        raise AptRepoError(f"unknown package asset version: {name}")
    return raw.replace("_local", "+local")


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
        lines = [f"{key}: {deb_field(deb, key)}" for key in DEB_FIELDS]
        lines += [f"Depends: {deb_field(deb, 'Depends')}"]
        lines += [f"Recommends: {deb_field(deb, 'Recommends')}"]
        lines += [
            f"Filename: ./{asset}",
            f"Size: {len(data)}",
            f"MD5sum: {hashlib.md5(data).hexdigest()}",
            f"SHA256: {hashlib.sha256(data).hexdigest()}",
            f"SHA512: {hashlib.sha512(data).hexdigest()}",
            f"Description: {deb_field(deb, 'Description')}",
        ]
        stanzas.append("\n".join(line for line in lines if line.split(": ", 1)[1] != ""))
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


def check_public():
    out = run(
        ["gh", "api", f"repos/{REPO}", "--jq", ".private"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    if out != "false":
        raise AptRepoError(f"{REPO} is not confirmed public (gh api returned {out!r})")


def ensure_pool_release():
    result = subprocess.run(
        ["gh", "release", "view", POOL_RELEASE, "--repo", REPO],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    if result.returncode != 0:
        run(
            [
                "gh",
                "release",
                "create",
                POOL_RELEASE,
                "--repo",
                REPO,
                "--prerelease",
                "--target",
                "local",
                "--title",
                "APT package pool",
                "--notes",
                "Signed Nagram Desktop APT index and .deb packages. Install with the public apt-repo installer.",
            ]
        )


def release_assets():
    out = run(
        ["gh", "release", "view", POOL_RELEASE, "--repo", REPO, "--json", "assets", "--jq", ".assets[].name"],
        capture_output=True,
        text=True,
    ).stdout
    return [line.strip() for line in out.splitlines() if line.strip()]


def download_asset(name, directory):
    run(
        ["gh", "release", "download", POOL_RELEASE, "--repo", REPO, "--pattern", name, "--dir", str(directory)],
        stdout=subprocess.DEVNULL,
    )
    path = Path(directory) / name
    if not path.is_file():
        raise AptRepoError(f"could not download pool asset {name}")
    return path


def read_history(pool_tmp):
    if "published-versions.txt" not in release_assets():
        return []
    path = download_asset("published-versions.txt", pool_tmp)
    versions = [line.strip() for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
    return versions


def secret_values():
    values = []
    if LOCAL_PROPERTIES.is_file():
        for line in LOCAL_PROPERTIES.read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                key, value = line.split("=", 1)
                if key.strip() in ("TELEGRAM_APP_ID", "TELEGRAM_APP_HASH", "KEYSTORE_PASS", "ALIAS_PASS"):
                    value = value.strip()
                    if len(value) >= 4:
                        values.append(value.encode())
    return values


def check_small_files(stage, allowed):
    forbidden = (
        b"BEGIN OPENSSH PRIVATE KEY",
        b"BEGIN PGP PRIVATE KEY",
        b"BEGIN RSA PRIVATE KEY",
        b"BEGIN PRIVATE KEY",
        b"KEYSTORE_PASS",
        b"TELEGRAM_APP_ID",
        b"TELEGRAM_APP_HASH",
    )
    values = secret_values()
    for path in stage.rglob("*"):
        if ".git" in path.parts or not path.is_file():
            continue
        rel = path.relative_to(stage).as_posix()
        if rel not in allowed:
            raise AptRepoError(f"unexpected file in APT metadata: {rel}")
        data = path.read_bytes()
        for marker in forbidden:
            if marker in data:
                raise AptRepoError(f"forbidden secret marker in {rel}")
        for value in values:
            if value in data:
                raise AptRepoError(f"credential value found in {rel}")


def check_new_version(version):
    """Fail before tagging if version does not sort above every published version."""
    check_public()
    existing = subprocess.run(
        ["gh", "release", "view", POOL_RELEASE, "--repo", REPO],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    if existing.returncode != 0:
        return
    tmp = Path(tempfile.mkdtemp(prefix="apt-history-", dir=ROOT / "build"))
    try:
        history = set(read_history(tmp))
        for name in release_assets():
            if ASSET_RE.fullmatch(name):
                history.add(version_from_asset(name))
        blocking = [v for v in history if v == version or version_gt(v, version)]
        if blocking:
            raise AptRepoError(
                f"version {version} must sort above every ever-published version: "
                + ", ".join(sort_versions_desc(blocking))
            )
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def publish(debs=None, deb=None, keep=2, only=False, extra_history=()):
    """Publish the signed pool to release apt-pool and the tiny apt-repo branch."""
    (ROOT / "build").mkdir(exist_ok=True)
    check_public()
    ensure_pool_release()
    pool_tmp = Path(tempfile.mkdtemp(prefix="apt-pool-", dir=ROOT / "build"))
    try:
        assets = release_assets()
        existing_deb_assets = [name for name in assets if ASSET_RE.fullmatch(name)]
        existing_versions = {version_from_asset(name): name for name in existing_deb_assets}
        history = set(read_history(pool_tmp))
        history.update(existing_versions.keys())
        history.update(extra_history)

        if deb is not None:
            deb = Path(deb).resolve()
            if not deb.is_file():
                raise AptRepoError(f"missing deb: {deb}")
            new_version = deb_version(deb)
            new_asset = asset_name(new_version)
            if not only:
                newer = [v for v in history if version_gt(v, new_version)]
                same = [v for v in history if v == new_version]
                if newer or same:
                    raise AptRepoError(
                        f"version {new_version} does not sort above every previously published version "
                        f"({', '.join(sort_versions_desc(list(history)))})"
                    )
            candidates = [(deb, new_asset, new_version)]
            if not only:
                for version, name in existing_versions.items():
                    if version == new_version:
                        continue
                    path = download_asset(name, pool_tmp)
                    candidates.append((path, name, version))
            by_version = {}
            for path, asset, version in candidates:
                by_version.setdefault(version, (path, asset, version))
            order = [new_version] if only else sort_versions_desc(list(by_version.keys()))
            selected_versions = order[: max(1, keep)]
            selected = [by_version[v] for v in selected_versions]
        elif debs:
            selected = []
            for item in debs:
                path = Path(item).resolve()
                version = deb_version(path)
                selected.append((path, asset_name(version), version))
            selected_versions = [version for _, _, version in selected]
        else:
            raise AptRepoError("no deb given")

        history.add(selected_versions[0])
        history_text = "\n".join(sort_versions_desc(list(history))) + "\n"

        # 1. Upload package assets to the apt-pool release.
        deb_stage = pool_tmp / "debs"
        deb_stage.mkdir()
        deb_files = []
        for source, asset, _ in selected:
            dest = deb_stage / asset
            shutil.copyfile(source, dest)
            dest.chmod(0o644)
            deb_files.append(dest)
        run(
            [
                "gh",
                "release",
                "upload",
                POOL_RELEASE,
                *[str(path) for path in deb_files],
                "--clobber",
                "--repo",
                REPO,
            ]
        )

        # 2. Build and upload signed index metadata.
        meta_stage = ROOT / "build" / "apt-pool-meta"
        if meta_stage.exists():
            shutil.rmtree(meta_stage)
        meta_stage.mkdir(parents=True)
        final = []
        for source, asset, _ in selected:
            dest = meta_stage / asset
            shutil.copyfile(source, dest)
            dest.chmod(0o644)
            final.append((dest, asset))
        release_metadata(meta_stage, final)
        for path in meta_stage.glob("*.deb"):
            path.unlink()
        (meta_stage / "published-versions.txt").write_text(history_text, encoding="utf-8")
        shutil.copyfile(PUBLIC_GPG, meta_stage / "nagram-apt-keyring.gpg")
        shutil.copyfile(PUBLIC_ASC, meta_stage / "nagram-apt-keyring.asc")
        for path in meta_stage.iterdir():
            if path.is_file():
                path.chmod(0o644)
        check_small_files(meta_stage, META_FILES)
        run(
            [
                "gh",
                "release",
                "upload",
                POOL_RELEASE,
                *[str(path) for path in sorted(meta_stage.iterdir()) if path.is_file()],
                "--clobber",
                "--repo",
                REPO,
            ]
        )

        # 3. Drop stale package assets from the pool (keep only selected versions).
        keep_assets = {asset for _, asset, _ in selected}
        for name in existing_deb_assets:
            if name not in keep_assets:
                run(
                    ["gh", "release", "delete-asset", POOL_RELEASE, name, "--yes", "--repo", REPO]
                )

        # 4. Replace the apt-repo branch with small installer/key files only.
        branch_stage = ROOT / "build" / "apt-branch"
        if branch_stage.exists():
            shutil.rmtree(branch_stage)
        branch_stage.mkdir(parents=True)
        shutil.copyfile(PUBLIC_GPG, branch_stage / "nagram-apt-keyring.gpg")
        shutil.copyfile(PUBLIC_ASC, branch_stage / "nagram-apt-keyring.asc")
        (branch_stage / "install.sh").write_text(INSTALL_SH, encoding="utf-8")
        (branch_stage / "published-versions.txt").write_text(history_text, encoding="utf-8")
        for path in branch_stage.iterdir():
            if path.is_file():
                path.chmod(0o644)
        check_small_files(branch_stage, BRANCH_FILES)
        run(["git", "-C", str(branch_stage), "init", "-q", "-b", BRANCH])
        run(["git", "-C", str(branch_stage), "add", "-A"])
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
            ["git", "-C", str(branch_stage), "commit", "-q", "-m", "Update APT installer and published versions"],
            env=env,
        )
        run(["git", "-C", str(branch_stage), "remote", "add", "origin", REPO_URL])
        run(
            ["git", *git_auth(), "-C", str(branch_stage), "push", "--quiet", "--force", "origin", f"HEAD:{BRANCH}"],
            capture_output=True,
            text=True,
        )
        return branch_stage, selected_versions
    finally:
        shutil.rmtree(pool_tmp, ignore_errors=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--deb", help="new .deb to publish")
    parser.add_argument("--only", action="store_true", help="drop all other versions from the index")
    parser.add_argument("--keep", type=int, default=2)
    parser.add_argument("--ever-published", action="append", default=[], help="record an earlier published version in history")
    args = parser.parse_args(argv)
    try:
        stage, versions = publish(deb=args.deb, keep=args.keep, only=args.only, extra_history=args.ever_published)
    except (AptRepoError, OSError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 1
    print(f"apt pool/release updated from {stage}: {', '.join(versions)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
