#!/bin/sh
# Render the launcher of the sources in SRC (default: this tree's) to build-paperpro/shots/NAME.png; see launcher.cpp.
# The apps are the folders in build-paperpro/apps. Usage: paperpro/test/launcher.sh [SRC] -- NAME [APP-NAME [N]]
set -eu
cd "$(dirname "$0")/../.."
SRC=$PWD; if [ "$1" != -- ]; then SRC=$(cd "$1" && pwd); shift; fi; shift
mkdir -p build-paperpro/shots
docker run --rm --platform linux/arm64 --shm-size 256m -v rmpp-sdk:/opt/sdk -v "$PWD":/work -v "$SRC":/src:ro -w /tmp rmweb-sdk bash -c '
  set -e
  . /opt/sdk/3.29/environment-setup-cortexa53-crypto-remarkable-linux
  T=$SDKTARGETSYSROOT; X=$OECORE_NATIVE_SYSROOT/usr/libexec
  mkdir -p /tmp/b && cd /tmp/b && cp -r /src/src /src/resources . && cp /work/paperpro/test/launcher.cpp . && cp -r /work/build-paperpro/apps applications_root
  M=""; for h in AppLoad AppLoadCoordinator AppLibrary Launcher qtfb/FBController keyboard/layout; do f=moc_$(basename $h).cpp; $X/moc src/$h.h -o $f; M="$M $f"; done
  $X/rcc --no-compress -g cpp resources/resources.qrc > res.cpp
  I=""; for m in Core Gui Qml Quick Network Test QmlIntegration QuickControls2; do I="$I -I$T/usr/include/Qt$m"; done
  $CXX -std=c++20 -g -O1 -fPIC -D_REENTRANT -DQT_GUI_LIB -DQT_QUICK_LIB -I. -Isrc -Isrc/qtfb -Isrc/keyboard -I$T/usr/include $I launcher.cpp res.cpp $M \
    $(ls src/*.cpp src/qtfb/*.cpp src/keyboard/*.cpp | grep -v src/main.cpp) -o launcher \
    -lQt6Test -lQt6QuickControls2 -lQt6Quick -lQt6Qml -lQt6Network -lQt6Gui -lQt6Core -lpthread 2>&1 | grep -E "error|undefined" || true
  L=$(ls $T/lib/ld-linux-aarch64.so.1 $T/usr/lib/ld-linux-aarch64.so.1 2>/dev/null | head -1)
  printf "<fontconfig><dir>%s</dir><cachedir>/tmp/fc</cachedir></fontconfig>" $T/usr/share/fonts > /tmp/fonts.conf
  export FONTCONFIG_FILE=/tmp/fonts.conf QT_PLUGIN_PATH=$T/usr/lib/plugins QML2_IMPORT_PATH=$T/usr/lib/qml HOME=/tmp LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software
  # Device binaries need the sysroot loader; the puzzles app runs through a wrapper.
  if [ -f applications_root/sgt-puzzles/puzzles ]; then mv applications_root/sgt-puzzles/puzzles applications_root/sgt-puzzles/puzzles.bin
    printf "#!/bin/sh\nexec %s --library-path %s --argv0 ./puzzles ./puzzles.bin \"\$@\"\n" $L $T/lib:$T/usr/lib > applications_root/sgt-puzzles/puzzles; chmod +x applications_root/sgt-puzzles/puzzles; fi
  N=$1; shift; set +e
  timeout 170 $L --library-path $T/lib:$T/usr/lib ./launcher /work/build-paperpro/shots/$N.png "$@" 2>err.txt; rc=$?
  grep -v "QTFB\|Loaded app\|^\[AppLoad" err.txt | tail -12; echo "exit code $rc"; exit $rc
' sh "$@"
