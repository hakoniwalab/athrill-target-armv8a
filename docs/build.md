# Build athrill3

Choose a build for your host. Both builds enable the JIT.

- For Raspberry Pi OS or Nerves on **macOS or Linux**, use [CMake](#macos-and-linux-with-cmake).
  The launcher looks for `build/athrill3` by default.
- On **Windows x64**, use [Zig and Ninja](#windows-with-zig-and-ninja) with `tools/hako.py`.
  The script also works on macOS and Linux with the host's compilers.

## What you need

Use Git, Python 3.8 or newer and a POSIX shell with `awk`. On Windows, run
the commands in **Git Bash** from Git for Windows.

- **CMake on macOS or Linux.** Install CMake 3.16 or newer, Make, C and C++
  compilers, `pkg-config` and the libyaml development files. For the last two,
  use `brew install pkg-config libyaml` on macOS or
  `sudo apt install pkg-config libyaml-dev` on Debian or Ubuntu.
- **Python build with `tools/hako.py`.** Install CMake 3.24 or newer for
  `cmake --fresh`. On Windows, put [Zig](https://ziglang.org/) and
  [Ninja](https://ninja-build.org/) on `PATH` so that `zig version` and
  `ninja --version` work in Git Bash. You do not need Visual Studio. On macOS or
  Linux, install C and C++ compilers and Make. The script builds libyaml from source.

For the two CTest checks of saved state fields, also put `clang` on `PATH`.
Local test runs skip these checks if `clang` is missing.

## Get the sources

If you already have `athrill-target-armv8a`, go to its root and skip the first
block. Otherwise start in an empty directory.

```bash
git clone https://github.com/hakoniwalab/athrill-target-armv8a.git
cd athrill-target-armv8a
```

Run the remaining commands from `athrill-target-armv8a`. Clone the core
(`athrill`), Arm instructions and interrupts (`athrill-arm-common`), device
models (`athrill-device`) and JIT library (`sljit`) **beside** this directory.
Skip the clone for any dependency you already have there.

```bash
git clone https://github.com/toppers/athrill.git ../athrill
git clone https://github.com/hakoniwalab/athrill-arm-common.git ../athrill-arm-common
git clone https://github.com/hakoniwalab/athrill-device.git ../athrill-device
git clone https://github.com/zherczeg/sljit.git ../sljit
```

Use [versions.txt](../versions.txt) from your current checkout to select the
four commits. The `athrill-target-armv8a` line names a release. Leave this
checkout on the branch or tag you want to build. If you reuse a dependency,
save your work and fetch any missing commits first.

```bash
for repo in athrill athrill-arm-common athrill-device sljit; do
  git -C "../$repo" checkout --detach "$(awk -v name="$repo" '$1 == name {print $2}' versions.txt)"
done
```

## macOS and Linux with CMake

After [getting the sources](#get-the-sources), build a Release executable
with the JIT enabled.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON
cmake --build build -j4
```

CMake finds libyaml through `pkg-config` (`yaml-0.1`). To build it from source
instead, add `-DATHRILL_DEVICE_YAML_SOURCE_DIR=/path/to/libyaml` to the first command.

You can now use `build/athrill3` to [run a first program](../README.md#build-and-test)
or continue with [Raspberry Pi OS](raspberry-pi-os.md#2-the-image-of-a-card)
or [Nerves](nerves.md#start-one-machine-at-a-time).

Optionally, run the [tests](testing.md) from the same directory.

```bash
(cd build && ctest --output-on-failure)
```

## Windows with Zig and Ninja

[`tools/hako.py`](../tools/hako.py) selects Ninja and the Zig toolchain on Windows.
After [getting the sources](#get-the-sources), check out libyaml next to the
other four repositories. Skip the clone if you already have `../libyaml`.

```bash
git clone https://github.com/yaml/libyaml.git ../libyaml
git -C ../libyaml checkout --detach "$(awk '$1 == "libyaml" {print $2}' versions.txt)"
```

Run the following commands in Git Bash. Use `python3` in place of `python` if
you run the script on macOS or Linux.

```bash
python tools/hako.py doctor
python tools/hako.py build
python tools/hako.py smoke
```

- `doctor` should report `OK` for each tool and checkout.
- `build` builds only the emulator. With the defaults in [hakoniwa-build.yaml](../hakoniwa-build.yaml),
  the Release executable is `.hako/build/athrill3.exe` on Windows.
- `smoke` runs the hello program and checks that the JIT ran. Look for
  `PASS behavioral smoke`.

On macOS or Linux, pass `--athrill .hako/build/athrill3` to the card launcher
to use the executable built by the script.

Two more commands are optional. `test` builds and runs the CTest suite.
`install` copies the executable to `../install/bin` as `athrill3-armv8a.exe`
on Windows or `athrill3-armv8a` on macOS and Linux.

```bash
python tools/hako.py test
python tools/hako.py --install-dir ../install install
```
