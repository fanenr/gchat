#!/bin/sh
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

set -eu
cd "$1"
version=$2
app_id=$3
out=build-flatpak
flatpak_dir=${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}

mkdir -p "$out"
flatpak run --env=FLATPAK_USER_DIR="$flatpak_dir" \
  --command=flatpak-builder org.flatpak.Builder \
  --user --install-deps-from=flathub --force-clean \
  --state-dir="$out/state" --repo="$out/repo" \
  "$out/app" "packaging/flatpak/$app_id.yml"
arch=$(flatpak --default-arch)
flatpak build-bundle \
  --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
  "$out/repo" "$out/gchat-$version-$arch.flatpak" "$app_id" stable
