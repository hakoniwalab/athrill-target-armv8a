# Toolchain for the Athrill Armv8-A target's tests: GCC for AArch64 bare-metal
# programs, GNU objdump and llvm-objdump (the decoder's cross-check),
# QEMU's Cortex-A72 (the tests' expected output), and what Linux and BusyBox
# need to be built (test/linux).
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

RUN apt-get update \
 && apt-get install -y --no-install-recommends make flex bison bc \
 && rm -rf /var/lib/apt/lists/*
