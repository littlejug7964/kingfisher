# SPDX-License-Identifier: MIT
# Builds kingfisher.nds. Needs BlocksDS and its Mbed TLS package:
#   wf-pacman -S blocksds-toolchain blocksds-mbedtls

BLOCKSDS	?= /opt/blocksds/core
BLOCKSDSEXT	?= /opt/blocksds/external
WONDERFUL_TOOLCHAIN	?= /opt/wonderful

NAME		:= kingfisher
GAME_TITLE	:= Kingfisher
GAME_SUBTITLE	:= IRC client
GAME_AUTHOR	:= for bouncers and friends
GAME_ICON	:= assets/icon.bmp

include $(BLOCKSDS)/sys/default_makefiles/rom_arm9arm7/Makefile

# Tests of the portable part, compiled for the PC
check:
	$(MAKE) -C tests check
.PHONY: check

# The 3DS version
3ds:
	$(MAKE) -f Makefile.3ds
.PHONY: 3ds
