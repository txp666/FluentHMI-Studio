#!/bin/sh
set -eu

case "$(dpkg --print-architecture)" in
    amd64) archive=ubuntu; official=http://archive.ubuntu.com/ubuntu/ ;;
    arm64) archive=ubuntu-ports; official=http://ports.ubuntu.com/ubuntu-ports/ ;;
    *) echo 'Unsupported Ubuntu architecture' >&2; exit 1 ;;
esac
mirror="https://mirrors.mit.edu/$archive/"
sources=${1:-/etc/apt/sources.list.d/ubuntu.sources}
# Hosted x64 runners restore this mirror-list URI during apt update. Keep its index identity.
if grep -q '^URIs:.*mirror+file:/etc/apt/apt-mirrors.txt' "$sources"; then
    # APT randomizes unprioritized mirrors. Try MIT first and the official archive on failure.
    printf '%s\tpriority:1\n%s\n' "$mirror" "$official" > "${2:-/etc/apt/apt-mirrors.txt}"
else
    # Direct sources (ARM runners and clean containers) retain suites, components and Signed-By.
    sed -i "s|^URIs:.*|URIs: $mirror $official|" "$sources"
fi
