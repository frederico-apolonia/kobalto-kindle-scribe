#!/bin/sh
# Cross-builds the Kindle package in the arm64 builder image (inputs: Qt, qtsensors, OpenSSL, FBInk and the sysroot,
# as made by the scripts in sdk/). Output: build/kindle/package.
#
#   KINDLE_SYSROOT   the sysroot copy with zlib and libpng that sdk/build-sysroot-libs.sh made (KINDLE_SYSROOT_LIBS there)
#   KINDLE_QT        Qt 6.11.3 build directory made by sdk/build-qt.sh (holds host/ and install/)
#   KINDLE_QTSENSORS install prefix of qtsensors 6.11.3 built for the Kindle
#   KINDLE_FBINK     FBInk tree with Release/libfbink.a built for the Kindle
#
# Optional: KINDLE_OUT (the build tree) and KINDLE_DEPENDENCY_CACHE take a directory or a Docker volume name.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
: "${KINDLE_SYSROOT:?}" "${KINDLE_QT:?}" "${KINDLE_QTSENSORS:?}" "${KINDLE_FBINK:?}"
out=${KINDLE_OUT:-$root/build/kindle}
cache=${KINDLE_DEPENDENCY_CACHE:-$root/build/dependency-cache}
case "$out" in */*) mkdir -p "$out" ;; esac
case "$cache" in */*) mkdir -p "$cache" ;; esac
# The container has no Git: the commit, the build number and the version are passed in.
commit=$(git -C "$root" rev-parse HEAD)
modified=OFF
[ -z "$(git -C "$root" status --porcelain --untracked-files=no)" ] || modified=ON
number=$(git -C "$root" rev-list --first-parent --count HEAD)
version="v$(jq -r .targetVersion "$root/assets/manifest.json")-nightly.$number"
exec docker run --rm --platform linux/arm64 -e KOBALT_CONTAINER_BUILD_ORIGIN=other -e KOBALT_RESOLVED_VERSION="$version" -e KOBALT_BUILD_NUMBER="$number" \
  -e KOBALT_KINDLE_QT=/build/install -e KOBALT_KINDLE_QT_HOST=/build/host -e KOBALT_KINDLE_QTSENSORS=/ssinstall -e KOBALT_KINDLE_FBINK=/fbink \
  -v "$root":/src:ro -v "$out":/out -v "$cache":/dependency-cache -v "$KINDLE_QT":/build:ro -v "$KINDLE_QTSENSORS":/ssinstall:ro \
  -v "$KINDLE_FBINK":/fbink:ro -v "$here/sdk/toolchain.cmake":/toolchain.cmake:ro -v "$KINDLE_SYSROOT":/kindle-sysroot:ro \
  "${KINDLE_BUILDER:-kobalt-kindle-builder}" bash -euc "
    cd /src
    cmake --preset kindle -B /out -DKOBALT_COMMIT=$commit -DKOBALT_COMMIT_MODIFIED=$modified -DKOBALT_BUILD_NUMBER=$number \
      -DKOBALT_DEPENDENCY_CACHE=/dependency-cache -DKOBALT_DEPENDENCY_JOBS=\${JOBS:-4} \
    && cmake --build /out --target package --parallel \${JOBS:-4}"
