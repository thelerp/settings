# Lerp Settings

Pure C++23 Desktop Settings (`lerp-settings`) backed by `lerp/core/settings-core`.

## Dependencies
- [LerpKit](https://github.com/thelerp/lerpkit) (`find_package(LerpKit 1.0 REQUIRED)`)
- Extra dependencies: Qt6::DBus, Qt6::Qml, lerp/core/settings-core

## Build & Install

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DCMAKE_PREFIX_PATH="$HOME/.local"
cmake --build build -j"$(nproc)"
cmake --install build --prefix "$HOME/.local"
```
