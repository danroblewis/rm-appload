#!/bin/sh
# Build appload.so for the Paper Pro with the official SDK (OS 3.29.1.0), in an arm64 Linux container.
#   docker volume rmpp-sdk: the SDK installed under /opt/sdk/3.29
#   image rmweb-sdk: debian bookworm arm64
#   XOVI_REPO: a checkout of github.com/asivery/xovi (default: ../ref/xovi)
# Output: build-paperpro/appload.so (stripped) and build-paperpro/appload.debug.so (for addr2line)
set -eu
cd "$(dirname "$0")/.."
XOVI_REPO=$(cd "${XOVI_REPO:-../ref/xovi}" && pwd)
mkdir -p build-paperpro
docker run --rm --platform linux/arm64 -v rmpp-sdk:/opt/sdk -v "$PWD":/work -v "$XOVI_REPO":/xovi:ro -w /work/xovi rmweb-sdk bash -c '
  set -e
  . /opt/sdk/3.29/environment-setup-cortexa53-crypto-remarkable-linux
  export PATH="$OECORE_NATIVE_SYSROOT/usr/libexec:$PATH" XOVI_REPO=/xovi
  ./make.sh
  mv appload.so ../build-paperpro/appload.debug.so
  $STRIP -o ../build-paperpro/appload.so ../build-paperpro/appload.debug.so
'
