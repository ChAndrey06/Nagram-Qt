#!/bin/sh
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
