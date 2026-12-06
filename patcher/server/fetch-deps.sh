#!/usr/bin/env bash
# Fetches the build dependencies into deps/ at the commits the plugin is built against:
# the CS:GO SDK, Metamod:Source 1.12 and AMBuild. Used by the GitHub workflow; locally it
# sets up a fresh checkout the same way (Windows builds also want a Python venv with
# AMBuild). Pinned to the same commits as the HvH.gg Recast server plugin so both build
# against one known-good SDK/Metamod pair.
set -euo pipefail
cd "$(dirname "$0")"
fetch() { # <folder> <repository> <commit>
  if [ -d "deps/$1/.git" ] && [ "$(git -C "deps/$1" rev-parse HEAD)" = "$3" ]; then return; fi
  rm -rf "deps/$1"
  git init -q "deps/$1"
  git -C "deps/$1" fetch -q --depth 1 "$2" "$3"
  git -C "deps/$1" -c advice.detachedHead=false checkout -q FETCH_HEAD
}
fetch hl2sdk-csgo https://github.com/alliedmodders/hl2sdk.git 9cf2f325ea273559c7cae27b4f98518c18b8e322
fetch mmsource-1.12 https://github.com/alliedmodders/metamod-source.git cb47755826fad1483291e5dc00222aa64303d12f
# Its submodules: the SDK manifests (the build reads SdkHelpers.ambuild from them) and AMTL (headers, stdcxx.cpp).
git -C deps/mmsource-1.12 submodule update -q --init --depth 1
fetch ambuild https://github.com/alliedmodders/ambuild.git 01212cb57c96561f664b6dfb2ee10e66de6f81e4
