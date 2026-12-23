#!/bin/bash
# Build one public release target. Publication is owned by the workflow.
set -euo pipefail
case "$#:${1-}" in
    1:qt5|1:qt6) ;;
    *) echo 'Invalid release target' >&2; exit 2 ;;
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
mkdir -p build/release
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
jq -n --arg version "$version" --argjson number "$number" --arg target "$1" --arg commit "$(git rev-parse HEAD)" \
    --arg sdk "$image" --arg sha "$(shasum -a 256 "$package" | awk '{print $1}')" \
    '{version:$version,buildNumber:$number,target:$target,commit:$commit,sdk:$sdk,sha256:$sha}' > "build/release/build-$1.json"
