# SPDX-License-Identifier: MIT
# Everything needed to build and test Kingfisher: BlocksDS (DS), devkitARM (3DS),
# makerom (.cia) and a PC compiler for the unit tests.
#
# amd64 only, because makerom has no arm64 release. Docker emulates it on ARM computers.

# When changing the BlocksDS version, retest Wi-Fi: see "Looks odd, is deliberate" in AGENTS.md
FROM --platform=linux/amd64 skylyrac/blocksds:slim-v2.1.0 AS blocksds
RUN wf-pacman -Sy --noconfirm blocksds-mbedtls && wf-config clean-caches --all

# devkitPro only publishes "latest"
FROM --platform=linux/amd64 devkitpro/devkitarm:latest

COPY --from=blocksds /opt/wonderful /opt/wonderful
ENV WONDERFUL_TOOLCHAIN=/opt/wonderful \
    BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core \
    BLOCKSDSEXT=/opt/wonderful/thirdparty/blocksds/external

# Not 0.19.0: see Makefile.3ds
RUN curl -fsSL --retry 3 -o /tmp/makerom.zip \
        https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.18.4/makerom-v0.18.4-ubuntu_x86_64.zip \
    && echo "dd596854718c195c6e3229286be485b122921715555af8ae5cf8e9a465d9f970  /tmp/makerom.zip" | sha256sum -c - \
    && unzip -q /tmp/makerom.zip makerom -d /usr/local/bin \
    && chmod 755 /usr/local/bin/makerom \
    && rm /tmp/makerom.zip

# Fail here rather than in the middle of someone's first build
RUN /opt/wonderful/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-gcc --version \
    && test -f "$BLOCKSDSEXT/mbedtls/lib/libmbedtls.a" \
    && "$DEVKITARM/bin/arm-none-eabi-gcc" --version \
    && command -v 3dsxtool && command -v smdhtool && command -v bin2s \
    && ! ldd /usr/local/bin/makerom | grep "not found" \
    && gcc --version

# Files built in the mounted folder should belong to you, not to root
RUN useradd --create-home --shell /bin/bash dev
USER dev
