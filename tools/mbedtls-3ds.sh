#!/bin/sh
# SPDX-License-Identifier: MIT
# Downloads and builds Mbed TLS for the 3DS. The packaged 3ds-mbedtls is an old
# release without TLS 1.3. Usage: mbedtls-3ds.sh OUTPUT_DIR
set -e
V=3.6.4
SHA=ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110
URL=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$V/mbedtls-$V.tar.bz2
[ -n "$1" ] || { echo "usage: $0 OUTPUT_DIR" >&2; exit 1; }
mkdir -p "$1"
cd "$1"
if [ ! -d "mbedtls-$V" ]; then
    [ -f mbedtls.tar.bz2 ] || curl -fL --retry 3 -o mbedtls.tar.bz2 "$URL"
    echo "$SHA  mbedtls.tar.bz2" | sha256sum -c - || { rm -f mbedtls.tar.bz2; exit 1; }
    tar xjf mbedtls.tar.bz2
fi
cat > kf_config.h <<'C'
// What the console cannot do, or Kingfisher does itself
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT    // the console's own generator
#define MBEDTLS_PLATFORM_MS_TIME_ALT
C
F="-O2 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations -ffunction-sections -fdata-sections -D__3DS__"
B=${DEVKITARM:?Install devkitPro first: https://devkitpro.org/wiki/Getting_Started}/bin/arm-none-eabi
make -C "mbedtls-$V/library" clean >/dev/null
make -C "mbedtls-$V/library" -j4 static CC="$B-gcc" AR="$B-ar" \
    CFLAGS="$F -DMBEDTLS_USER_CONFIG_FILE='\"$PWD/kf_config.h\"'" WARNING_CFLAGS=
mkdir -p lib
cp "mbedtls-$V"/library/libmbed*.a lib/
rm -rf include
cp -r "mbedtls-$V/include" include
cp kf_config.h include/
