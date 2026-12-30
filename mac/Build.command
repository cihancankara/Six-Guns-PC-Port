#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $(uname -sm) != "Darwin x86_64" || $(sysctl -in sysctl.proc_translated) == 1 ]]; then
    echo "Use an Intel Mac for this build." >&2
    exit 1
fi
for tool in brew cmake ninja python3 clang++; do
    command -v "$tool" >/dev/null || { echo "Missing $tool. Read mac/README.md" >&2; exit 1; }
done
mkdir -p build/angle
archive=build/angle.tar.gz
digest=2f619e06bcdddc1e3e6fdfdf1abd3d7ada67483780d17577b668247ab6eeb266
if [[ ! -f $archive ]]; then
    curl -fLsS --retry 2 'https://github.com/yorickreum/angle-libs/releases/download/a96fca8/angle-macos-x64-a96fca8d5ee2ca61e8de419e38cd577579281c9e.tar.gz' -o "$archive.partial"
    mv "$archive.partial" "$archive"
fi
echo "$digest  $archive" | shasum -a 256 --check
tar -xzf "$archive" -C build/angle --strip-components=1
python3 -m venv build/mac-venv
build/mac-venv/bin/python -m pip install -r tools/requirements-aot.txt
build/mac-venv/bin/python mac/generate.py build/generated
cmake -S mac -B build/intel -G Ninja -DCMAKE_BUILD_TYPE=Release -DSG_GAME=ON \
    -DCMAKE_PREFIX_PATH="$(brew --prefix sdl2);$(brew --prefix nlohmann-json)" \
    -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
cmake --build build/intel --parallel "${JOBS:-3}"
ctest --test-dir build/intel --output-on-failure
cp -f build/intel/test/MacOS/SixGunsTest build/intel/SixGuns.app/Contents/MacOS/
codesign --force --sign - build/intel/SixGuns.app
codesign --verify --deep --strict build/intel/SixGuns.app
echo "Built build/intel/SixGuns.app"
