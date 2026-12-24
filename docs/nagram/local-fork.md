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
  `local` branch and tag, builds the Linux package, publishes the signed APT
  index/packages to the `apt-pool` GitHub release (the tiny `apt-repo` branch
  holds only `install.sh` and the public key), and lets GitHub Actions build
  and publish Windows x64 plus the update feed (`updates` release) from that
  tag. The pool keeps the last few `.deb` files outside git, under GitHub
  Release's 2 GiB asset limit, so package size has headroom.
- Versions: `--local N` gives Debian version `<upstream>.<rev>+localN` where
  `<rev> = 3 + N - 1`; `published-versions.txt` in the pool records every
  version ever published so a later release must sort above it.
- Linux install:
  `curl -fsSL https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/apt-repo/install.sh | sudo bash`
  then `sudo apt update && sudo apt upgrade`.
- Windows install:
  `irm https://raw.githubusercontent.com/ChAndrey06/Nagram-Qt/local/install-windows.ps1 | iex`
  (the installed app updates through this fork's `updates` feed).
- Signing keys and API credentials stay outside the repository and in GitHub
  Actions secrets; never commit them.
