#!/usr/bin/env bash
# Fetches the SDL3 stack at fixed releases into libs/ and builds it as static
# libraries for the GFX build flag on Linux. libs/SDL3* are not part of the
# repository. Run from the repository root; needs git, cmake and the
# development packages SDL3, SDL3_ttf and SDL3_image are built from.
set -euo pipefail

# get <directory> <repository> <tag> <commit>
get() {
    local dir="libs/$1" repo="$2" tag="$3" want="$4"
    if [ ! -d "$dir" ]; then
        git clone -q --depth 1 --branch "$tag" "https://github.com/libsdl-org/$repo.git" "$dir"
    fi
    if [ "$(git -C "$dir" rev-parse HEAD)" != "$want" ]; then
        echo "ERROR: $dir is not $repo $tag ($want); remove it and run again" >&2
        exit 1
    fi
}

get SDL3       SDL       release-3.4.8 d9d5536704d585616d4db3c8ba3c4ff6fc2757e1
get SDL3_image SDL_image release-3.4.4 bec9134a26c7d0f31b36d6083c25296e04cabff5
get SDL3_ttf   SDL_ttf   release-3.2.2 a1ce3670aec736ecbf0936c43f2f0cc53aa61e5b
get SDL3_mixer SDL_mixer release-3.2.2 a5e1890afc5115ffd16cefdbb4d50f74bf4970ce

bash build_libs.sh
