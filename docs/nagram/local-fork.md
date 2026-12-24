# Nagram Desktop local fork

This public fork (`ChAndrey06/Nagram-Qt`) keeps upstream's default branch as a
clean mirror and carries the local desktop releases on the `local` branch.

- Remotes: `origin` is this fork, `upstream` is `NextAlone/Nagram-Qt`.
- Upstream sync: `git fetch upstream`, then merge `upstream/main` into `local`
  (or rebase your own commits when that is cleaner) and push `local` to
  `origin`. Keep `origin/main` untouched so GitHub's "Sync fork" works.
- Release: from a checkout with the build tree and credentials in place, run
  `tools/nagram/local/release.sh --local N`. It bumps the local revision in
  `Telegram/build/nagram_version`, tags `v<upstream>.<revision>`, pushes the
  `local` branch and tag, builds the Linux package, signs the public APT
  repository branch (`apt-repo`), and lets GitHub Actions build and publish
  Windows x64 plus the update feed (`updates` release) from that tag.
- Linux install:
  `curl -fsSL https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo/install.sh | sudo bash`
  then `sudo apt update && sudo apt upgrade`.
- Windows install:
  `irm https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/local/install-windows.ps1 | iex`
  (the installed app updates through this fork's `updates` feed).
- Signing keys and API credentials stay outside the repository and in GitHub
  Actions secrets; never commit them.
