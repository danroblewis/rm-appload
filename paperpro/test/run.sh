#!/bin/sh
# Build and run paperpro/test/stress.cpp against the sources in SRC (default: this tree's), in the SDK container.
# Usage: paperpro/test/run.sh [SRC] -- race 300
set -eu
cd "$(dirname "$0")/../.."
SRC=$PWD; if [ "$1" != -- ]; then SRC=$(cd "$1" && pwd); shift; fi; shift
mkdir -p build-paperpro/shots
docker run --rm --platform linux/arm64 --shm-size 256m -v rmpp-sdk:/opt/sdk -v "$PWD":/work -v "$SRC":/src:ro -w /tmp rmweb-sdk bash -c '
  set -e
  . /opt/sdk/3.29/environment-setup-cortexa53-crypto-remarkable-linux
  T=$SDKTARGETSYSROOT
  mkdir -p /tmp/b && cd /tmp/b && cp -r /src/src . && cp /work/paperpro/test/stress.cpp .
  "$OECORE_NATIVE_SYSROOT"/usr/libexec/moc src/qtfb/FBController.h -o moc.cpp
  I=""; for m in Core Gui Qml Quick Network Test QmlIntegration; do I="$I -I$T/usr/include/Qt$m"; done
  $CXX -std=c++20 -g -O1 -fPIC -D_REENTRANT -DQT_GUI_LIB -DQT_QUICK_LIB -I. -Isrc -I$T/usr/include $I stress.cpp moc.cpp src/qtfb/*.cpp -o stress \
    -lQt6Test -lQt6Quick -lQt6Qml -lQt6Gui -lQt6Core -lpthread 2>&1 | grep -E "error|undefined" || true
  L=$(ls $T/lib/ld-linux-aarch64.so.1 $T/usr/lib/ld-linux-aarch64.so.1 2>/dev/null | head -1)
  export QT_PLUGIN_PATH=$T/usr/lib/plugins QML2_IMPORT_PATH=$T/usr/lib/qml QT_QPA_FONTDIR=$T/usr/share/fonts/ttf/noto HOME=/tmp
  set +e
  timeout 300 $L --library-path $T/lib:$T/usr/lib ./stress "$@" 2>err.txt; rc=$?
  grep -v "QTFB" err.txt | tail -15; echo "exit code $rc"; exit $rc
' sh "$@"
