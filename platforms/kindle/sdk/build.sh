#!/bin/sh
# Cross-builds platforms/kindle in the arm64 builder image (inputs: Qt, qtsensors, OpenSSL, FBInk and the sysroot, as in the other scripts here). Output: build/kindle/package.
#
#   KINDLE_SYSROOT   the sysroot copy with zlib and libpng that sdk/build-sysroot-libs.sh made (KINDLE_SYSROOT_LIBS there)
#   KINDLE_QT        Qt 6.11.3 build directory made by sdk/build-qt.sh (holds host/ and install/)
#   KINDLE_QTSENSORS install prefix of qtsensors 6.11.3 built for the Kindle
#   KINDLE_FBINK     FBInk tree with Release/libfbink.a built for the Kindle
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
: "${KINDLE_SYSROOT:?}" "${KINDLE_QT:?}" "${KINDLE_QTSENSORS:?}" "${KINDLE_FBINK:?}"
mkdir -p "$root/build/kindle" "$root/build/dependency-cache"
# The container has no Git: the commit, the build number and the version are passed in.
commit=$(git -C "$root" rev-parse HEAD)
modified=OFF
[ -z "$(git -C "$root" status --porcelain --untracked-files=no)" ] || modified=ON
number=$(git -C "$root" rev-list --first-parent --count HEAD)
version="v$(jq -r .targetVersion "$root/assets/manifest.json")-nightly.$number"
exec docker run --rm --platform linux/arm64 -e KOBALT_CONTAINER_BUILD_ORIGIN=other -e KOBALT_RESOLVED_VERSION="$version" -e KOBALT_BUILD_NUMBER="$number" \
  -v "$root":/src -v "$root/build/kindle":/out -v "$root/build/dependency-cache":/dependency-cache -v "$KINDLE_QT":/build -v "$KINDLE_QTSENSORS":/ssinstall:ro \
  -v "$KINDLE_FBINK":/fbink:ro -v "$here/toolchain.cmake":/toolchain.cmake:ro -v "$KINDLE_SYSROOT":/kindle-sysroot:ro \
  "${KINDLE_BUILDER:-kobalt-kindle-builder}" bash -euc "
    cmake -S /src/platforms/kindle -B /out -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=/build/install/lib/cmake/Qt6/qt.toolchain.cmake -DQT_HOST_PATH=/build/host \
      -DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=/ssinstall -DQT_NO_PRIVATE_MODULE_WARNING=ON -DFBINK_SOURCE=/fbink \
      -DKOBALT_COMMIT=$commit -DKOBALT_COMMIT_MODIFIED=$modified -DKOBALT_BUILD_NUMBER=$number \
      -DKOBALT_DEPENDENCY_CACHE=/dependency-cache -DKOBALT_DEPENDENCY_JOBS=\${JOBS:-4} \
    && cmake --build /out --target package --parallel \${JOBS:-4}"
