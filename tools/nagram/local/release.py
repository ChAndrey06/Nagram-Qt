#!/usr/bin/env python3
"""One release command: bump/tag source, build Linux .deb, update APT branch, Windows CI."""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import apt_repo
import deb as debmod

SRC = Path(__file__).resolve().parents[3]
ROOT = SRC.parent
CCACHE = ROOT / "ccache"
LOG = ROOT / "release-build.log"
LOCAL_PROPERTIES = Path(os.environ.get("NAGRAM_LOCAL_PROPERTIES", str(ROOT / "local.properties")))
REPO = "ChAndrey06/Nagram-Qt"
REPO_URL = f"https://github.com/{REPO}.git"
AUTHOR_NAME = "ChAndrey06"
AUTHOR_EMAIL = "121525251+ChAndrey06@users.noreply.github.com"
# Upstream version/revision this fork is based on. A future upstream sync updates these.
BASE_UPSTREAM = "7.5.2"
BASE_REVISION = 3


class ReleaseError(Exception):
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


def read_properties():
    if not LOCAL_PROPERTIES.is_file():
        raise ReleaseError(f"missing credentials file: {LOCAL_PROPERTIES}")
    values = {}
    for line in LOCAL_PROPERTIES.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        values[key.strip()] = value.strip()
    api_id = values.get("TELEGRAM_APP_ID", "")
    api_hash = values.get("TELEGRAM_APP_HASH", "")
    if not re.fullmatch(r"[1-9][0-9]*", api_id):
        raise ReleaseError("TELEGRAM_APP_ID is missing or invalid")
    if not re.fullmatch(r"[0-9a-fA-F]{32}", api_hash):
        raise ReleaseError("TELEGRAM_APP_HASH is missing or invalid")
    return api_id, api_hash


def verify_build_credentials(api_id, api_hash):
    cache = (SRC / "out" / "CMakeCache.txt").read_text(encoding="utf-8")
    values = {}
    for line in cache.splitlines():
        if not line or line.startswith("#") or ":" not in line or "=" not in line:
            continue
        key, rest = line.split(":", 1)
        values[key] = rest.split("=", 1)[1]
    if values.get("TDESKTOP_API_TEST") not in ("OFF", "FALSE", "0", ""):
        raise ReleaseError("build tree still has TDESKTOP_API_TEST enabled")
    if values.get("TDESKTOP_API_ID") != api_id:
        raise ReleaseError("build tree API id does not match local.properties")
    if values.get("TDESKTOP_API_HASH") != api_hash:
        raise ReleaseError("build tree API hash does not match local.properties")


def redact(line, secrets):
    text = line.decode("utf-8", "replace")
    for secret in secrets:
        if secret and secret in text:
            text = text.replace(secret, "<redacted>")
    text = re.sub(r"(using api_id )[0-9]+", r"\1<redacted>", text)
    text = re.sub(r"\b[0-9a-fA-F]{32}\b", "<redacted>", text)
    return text


def build_linux(api_id, api_hash):
    if not (SRC / "out" / "CMakeCache.txt").is_file():
        raise ReleaseError("src/out is not configured; run the documented first build")
    CCACHE.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(
        {
            "CONFIG": "Release",
            "CCACHE_SLOPPINESS": "pch_defines,time_macros",
            "CCACHE_MAXSIZE": "4G",
            "NAGRAM_API_ID": api_id,
            "NAGRAM_API_HASH": api_hash,
        }
    )
    command = [
        "docker",
        "run",
        "--rm",
        "-u",
        f"{os.getuid()}:{os.getgid()}",
        "-v",
        f"{SRC}:/usr/src/tdesktop",
        "-v",
        f"{CCACHE}:/var/cache/ccache",
        "-e",
        "CONFIG",
        "-e",
        "CCACHE_SLOPPINESS",
        "-e",
        "CCACHE_MAXSIZE",
        "-e",
        "NAGRAM_API_ID",
        "-e",
        "NAGRAM_API_HASH",
        "tdesktop:centos_env",
        "env",
        "-u",
        "CCACHE_DISABLE",
        "/usr/src/tdesktop/Telegram/build/docker/centos_env/build.sh",
        "-D",
        "CMAKE_CONFIGURATION_TYPES=Release",
        "-D",
        "CMAKE_COMPILE_WARNING_AS_ERROR=OFF",
        "-D",
        "DESKTOP_APP_DISABLE_AUTOUPDATE=ON",
        "-D",
        "CMAKE_INSTALL_LIBEXECDIR=bin",
        "-D",
        "TDESKTOP_API_TEST=OFF",
        "-D",
        "NAGRAM_API_FROM_LOCAL=ON",
        "-D",
        "NAGRAM_CI_BUILD=0",
    ]
    secrets = [api_id, api_hash]
    old_umask = os.umask(0o077)
    try:
        with LOG.open("w", encoding="utf-8") as log:
            process = subprocess.Popen(
                command,
                cwd=SRC,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            assert process.stdout is not None
            for raw in process.stdout:
                log.write(redact(raw, secrets))
            code = process.wait()
    finally:
        os.umask(old_umask)
    LOG.chmod(0o600)
    if code != 0:
        tail = LOG.read_text(encoding="utf-8").splitlines()[-25:]
        raise ReleaseError(
            "Linux build failed with exit code %d; last log lines:\n%s"
            % (code, "\n".join(tail))
        )
    verify_build_credentials(api_id, api_hash)


def source_version():
    upstream = (SRC / "Telegram/build/version").read_text(encoding="utf-8")
    found = re.findall(r"^AppVersionStr +(\d+\.\d+\.\d+)$", upstream, re.MULTILINE)
    if len(found) != 1:
        raise ReleaseError("cannot read AppVersionStr")
    if found[0] != BASE_UPSTREAM:
        raise ReleaseError(
            f"upstream version is {found[0]}, release script base is {BASE_UPSTREAM}; update release.py"
        )
    return found[0]


def bump_and_tag(local_revision):
    upstream = source_version()
    revision = BASE_REVISION + local_revision - 1
    if revision > 999:
        raise ReleaseError("revision exceeds NagramRevision maximum 999")
    version_file = SRC / "Telegram/build/nagram_version"
    wanted = f"NagramRevision {revision}\nNagramChannel stable\n"
    status = run(
        ["git", "-C", str(SRC), "status", "--porcelain"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    changed_file = version_file.read_text(encoding="utf-8") != wanted
    dirty = []
    for line in status.splitlines():
        if line[3:] == "Telegram/build/nagram_version":
            continue
        dirty.append(line)
    if dirty:
        raise ReleaseError(
            "source tree has uncommitted changes; commit them before releasing:\n"
            + "\n".join(dirty)
        )
    if changed_file:
        version_file.write_text(wanted, encoding="utf-8")
        run(["git", "-C", str(SRC), "add", "Telegram/build/nagram_version"])
        run(
            [
                "git",
                "-C",
                str(SRC),
                "-c",
                f"user.name={AUTHOR_NAME}",
                "-c",
                f"user.email={AUTHOR_EMAIL}",
                "commit",
                "-q",
                "-m",
                f"chore(release): {upstream}.{revision}",
            ]
        )
    tag = f"v{upstream}.{revision}"
    exists = subprocess.run(
        ["git", "-C", str(SRC), "rev-parse", "-q", "--verify", f"refs/tags/{tag}"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    ).returncode == 0
    if not exists:
        run(
            [
                "git",
                "-C",
                str(SRC),
                "-c",
                f"user.name={AUTHOR_NAME}",
                "-c",
                f"user.email={AUTHOR_EMAIL}",
                "tag",
                "-a",
                tag,
                "-m",
                f"Nagram Desktop {upstream}.{revision} (local{local_revision})",
            ]
        )
    head = run(
        ["git", "-C", str(SRC), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    run(
        [
            "git",
            "-C",
            str(SRC),
            "push",
            "--quiet",
            "origin",
            "local",
            f"refs/tags/{tag}",
        ]
    )
    return tag, head


def wait_for_windows(tag, head, deb):
    run_id = None
    for _ in range(30):
        out = run(
            [
                "gh",
                "run",
                "list",
                "--repo",
                REPO,
                "--workflow",
                "local-release.yml",
                "--event",
                "push",
                "--limit",
                "20",
                "--json",
                "databaseId,headSha,status,conclusion,displayTitle,url",
            ],
            capture_output=True,
            text=True,
        ).stdout
        for item in json.loads(out):
            if item.get("headSha") == head:
                run_id = item["databaseId"]
                print(f"Windows CI run: {item['url']}", flush=True)
                break
        if run_id:
            break
        time.sleep(10)
    if not run_id:
        raise ReleaseError(f"no local-release.yml run found for {tag} ({head})")
    result = subprocess.run(
        ["gh", "run", "watch", str(run_id), "--repo", REPO, "--exit-status"],
        check=False,
    )
    if result.returncode != 0:
        raise ReleaseError(f"Windows CI run failed: https://github.com/{REPO}/actions/runs/{run_id}")
    run(
        ["gh", "release", "upload", tag, str(deb), "--clobber", "--repo", REPO],
        check=False,
    )


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--local",
        type=int,
        required=True,
        help="local release number N: version <upstream>.<rev>+localN",
    )
    parser.add_argument("--keep", type=int, default=2, help="package versions kept in apt repo")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--skip-windows-wait", action="store_true")
    parser.add_argument("--no-tag", action="store_true", help="do not commit, tag or push source")
    args = parser.parse_args(argv)
    try:
        api_id, api_hash = read_properties()
        tag = head = None
        if not args.no_tag:
            target_version = (
                f"{BASE_UPSTREAM}.{BASE_REVISION + args.local - 1}+local{args.local}"
            )
            if args.local < 1 or BASE_REVISION + args.local - 1 > 999:
                raise ReleaseError("local revision is outside the NagramRevision range")
            apt_repo.check_new_version(target_version)
            tag, head = bump_and_tag(args.local)
            print(f"Tagged and pushed {tag}", flush=True)
        if not args.skip_build:
            print("Building Linux Release ...", flush=True)
            build_linux(api_id, api_hash)
        verify_build_credentials(api_id, api_hash)
        deb, version = debmod.build(args.local)
        print(f"Package: {deb}")
        print(f"Version: {version}")
        print(f"Size: {deb.stat().st_size} bytes")
        print(f"SHA-256: {hashlib.sha256(deb.read_bytes()).hexdigest()}", flush=True)
        stage, versions = apt_repo.publish(deb=deb, keep=args.keep)
        print(f"APT repo updated: {', '.join(versions)}", flush=True)
        if tag and not args.skip_windows_wait:
            wait_for_windows(tag, head, deb)
        elif tag:
            print(f"Windows CI started by tag {tag}; not waiting (--skip-windows-wait).", flush=True)
    except (
        ReleaseError,
        debmod.PackageError,
        apt_repo.AptRepoError,
        OSError,
        subprocess.CalledProcessError,
    ) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
