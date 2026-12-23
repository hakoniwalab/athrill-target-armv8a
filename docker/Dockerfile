# Toolchain for the Athrill Armv8-A target's tests: GCC for AArch64 bare-metal
# programs, GNU objdump and llvm-objdump (the decoder's cross-check) and
# QEMU's Cortex-A72 (the instruction tests' expected output).
FROM ubuntu:24.04

RUN apt-get update \
 && apt-get install -y --no-install-recommends gcc-aarch64-linux-gnu libc6-dev-arm64-cross \
    binutils-aarch64-linux-gnu qemu-system-arm llvm python3 \
 && rm -rf /var/lib/apt/lists/*

# On an arm64 host this GCC is the native one and calls plain `as` and `ld`,
# which the binutils package above has only under their prefixed names.
RUN if [ "$(uname -m)" = aarch64 ] && [ ! -e /usr/bin/as ]; then \
      ln -s aarch64-linux-gnu-as /usr/bin/as && ln -s aarch64-linux-gnu-ld /usr/bin/ld; \
    fi
