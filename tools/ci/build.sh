#!/bin/bash
# Build one public release target. Publication is owned by the workflow.
set -euo pipefail
case "$#:${1-}:${2-}" in
    1:qt5:|1:qt6:|1:kindle:) mode=full ;;
    2:kindle:--assemble) mode=assemble ;;
    2:kindle:--runtime|2:kindle-softfp:--runtime) mode=runtime ;;
    *) echo 'Invalid release target or build phase' >&2; exit 2 ;;
esac
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
version=$(bash tools/ci/version.sh)
number=$(cmake -DPRINT_BUILD_NUMBER=ON -P cmake/source-info.cmake)
export KOBALT_RELEASE_VERSION=$version
export JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN)}
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || { echo 'JOBS must be positive' >&2; exit 2; }
echo "CI compiler jobs: $JOBS"
image=$(sh cmake/sdk-image.sh "$1")
if [[ $mode == runtime ]]; then
    docker pull --platform linux/amd64 "$image"
    KOBALT_KINDLE_TARGET="$1" bash cmake/kindle/build-runtime.sh
    # Tar preserves executable bits and the paths expected by both packagers.
    tar --zstd -cf "build/$1.tar.zst" -C build "$1/package" "$1/build_info.h"
    exit 0
fi
restore_runtime() {
    tar --zstd -xf "build/$1.tar.zst" -C build "$1/package" "$1/build_info.h"
    grep -Fq "kobaltBuildNumber = \"$number\"" "build/$1/build_info.h"
    grep -Fq "kobaltCommit = \"$(git rev-parse --short HEAD)\"" "build/$1/build_info.h"
}
mkdir -p build/release
softfp_image=
if [[ $1 == kindle ]]; then
    softfp_image=$(sh cmake/sdk-image.sh kindle-softfp)
    if [[ $mode == assemble ]]; then
        restore_runtime kindle
        restore_runtime kindle-softfp
        cmake -DBUILD="$root/build/kindle" -P cmake/kindle/archive.cmake
    else
        docker pull --platform linux/amd64 "$image"
        docker pull --platform linux/amd64 "$softfp_image"
        bash cmake/kindle/build.sh
    fi
    package=build/kindle/Kobalt-kindle-universal.zip
    (cd build/kindle && shasum -a 256 -c Kobalt-kindle-universal.zip.sha256)
    cp "$package" "$package.sha256" build/release/
else
    docker pull "$image"
    export KOBALT_DOCKER_CPUS=${KOBALT_DOCKER_CPUS:-$JOBS}
    verbose=$(bash tools/ci/diagnostics.sh "$version")
    # The adapter tests run first, with the package's logging, so the package
    # build reuses their objects.
    KOBALT_VERBOSE_DIAGNOSTICS=$verbose bash cmake/kobo/build.sh "$1" --check
    KOBALT_VERBOSE_DIAGNOSTICS=$verbose bash cmake/kobo/build.sh "$1"
    suffix=
    [[ $verbose != ON ]] || suffix=-diagnostic
    package="build/kobo-$1/Kobalt-nickel-$1$suffix.zip"
    cp "$package" "build/release/Kobalt-$1.zip"
fi
jq -n --arg version "$version" --argjson number "$number" --arg target "$1" --arg commit "$(git rev-parse HEAD)" \
    --arg sdk "$image" --arg softfp "$softfp_image" --arg sha "$(shasum -a 256 "$package" | awk '{print $1}')" \
    '{version:$version,buildNumber:$number,target:$target,commit:$commit,sdk:$sdk,sha256:$sha} + (if $softfp == "" then {} else {softfpSdk:$softfp} end)' > "build/release/build-$1.json"
