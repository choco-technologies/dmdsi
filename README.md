# dmdsi

[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![CI](https://github.com/choco-technologies/dmdsi/actions/workflows/ci.yml/badge.svg)](https://github.com/choco-technologies/dmdsi/actions/workflows/ci.yml)

dmdsi DMOD library module.

## Description

Driver of the MIPI DSI host (video and command mode), with the chip-specific part in dmdsi_port. First target: ESP32-P4.

The driver registers `/dev/dmdsi0` with the graphics ioctls of `dmdrvi_ioctl.h` (two frame buffers, in the heap "psram"). The keys of
its `.ini` section are listed in `include/dmdsi.h`; `configs/board/esp32p4-lcd8.ini` is the 8" 800x1280 panel of the Waveshare
ESP32-P4-WIFI6-Touch-LCD-8. It needs the PSRAM (dmqspi, dmpsram) started before it.

## Building

### Using CMake

```bash
mkdir -p build
cd build
cmake ..
cmake --build .
```

CMake automatically uses an installed `dmod-dev` SDK. Without an SDK it fetches
dmod's `develop` branch from GitHub. With the SDK installed, a self-contained
module builds without a DMOD checkout or network access.

Pass `-DDMOD_DIR=/path/to/local/dmod` to select a local checkout, even when the
SDK is installed. The checkout needs its submodules: use `git clone --recursive`
or run `git submodule update --init --recursive` in an existing checkout.
To force the GitHub source build while an SDK is installed, pass
`-DDMOD_USE_INSTALLED_SDK=OFF`. Use separate build directories when switching
between source and installed SDK builds.

For an SDK in a custom prefix, pass `-DCMAKE_PREFIX_PATH=/path/to/prefix`.
Existing `DMOD_TOOLS_NAME` profiles also work with the SDK, for example
`-DDMOD_TOOLS_NAME=arch/armv7/cortex-m7` with the corresponding compiler
installed.

### Using Make

```bash
make DMOD_MODE=DMOD_MODULE DMOD_DIR=/path/to/dmod
```

The legacy Make integration uses a source checkout. For a `dmod-dev` installation,
use the CMake commands above.

## Testing

Tests are built automatically alongside the module (see `tests/`). Once built,
run them with `ctest`:

```bash
cd build
ctest --output-on-failure
```

`ctest` installs the test module's dependencies with `dmf-get` and then runs
it through `dmod_loader`. To run it manually instead:

```bash
export DMOD_DMF_DIR=$(pwd)/build/dmf
dmf-get install -d ${DMOD_DMF_DIR}/test_dmdsi-local.dmd -y
dmod_loader build/dmf/test_dmdsi.dmf
```

## Usage

<TBD>

This library module provides functions that can be used by other modules:

```c
#include "dmdsi.h"
```

## API

| Function | Description |
|----------|-------------|
| `dmdsi_create()` | Create a new `dmdsi_t` instance. |
| `dmdsi_destroy()` | Destroy an instance created by `_create()`. |
| `dmdsi_is_valid()` | Check whether a handle is a valid instance. |

See [include/dmdsi.h](include/dmdsi.h) for the full
declarations and [docs/api-reference.md](docs/api-reference.md) for the
complete reference.

## Documentation

See the `docs/` directory:

- **[api-reference.md](docs/api-reference.md)** - Complete API documentation

View documentation using `dmf-man dmdsi`.

## Hardware Port

This module ships two DMOD modules: the architecture-independent
`dmdsi` and `dmdsi_port`, which contains the
architecture-specific implementation. The active architecture is selected via
`DMOD_CPU_FAMILY` (default: `esp32p4`):

```bash
cmake .. -DDMOD_CPU_FAMILY=esp32p4
```

See [docs/port-implementation.md](docs/port-implementation.md) for how to add
another architecture. Port-specific files:

```
├── include/dmdsi_port.h
├── src/port/
│   ├── CMakeLists.txt
│   └── esp32p4/
│       ├── config.cmake
│       └── port.c
└── dmdsi_port.dmr
```
## Project Structure

```
dmdsi/
├── docs/              # Documentation (markdown format)
├── include/           # Public headers
│   └── dmdsi.h
├── src/
│   └── dmdsi.c
├── tests/
│   ├── CMakeLists.txt
│   └── dmdsi_test.c
├── CMakeLists.txt
├── Makefile
├── dmdsi.dmr
└── manifest.dmm
```

## Author

Patryk Kubiak

## License

MIT
