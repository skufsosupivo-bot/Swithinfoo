ifeq ($(strip $(DEVKITPRO)),)
$(error Set DEVKITPRO, e.g. export DEVKITPRO=/opt/devkitpro)
endif

export PATH := $(DEVKITPRO)/devkitA64/bin:$(DEVKITPRO)/tools/bin:$(PATH)

NAME    := switchinfo
CC      := aarch64-none-elf-gcc
ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS  := -O2 -Wall $(ARCH) -D__SWITCH__ -I$(DEVKITPRO)/libnx/include
LDFLAGS := -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -L$(DEVKITPRO)/libnx/lib

all: $(NAME).nro

$(NAME).elf: main.c
	$(CC) $(CFLAGS) $< $(LDFLAGS) -lnx -lm -o $@

$(NAME).nro: $(NAME).elf
	nacptool --create "Switch Info" "Me" "1.0.0" $(NAME).nacp
	elf2nro $< $@ --nacp=$(NAME).nacp

clean:
	rm -f $(NAME).elf $(NAME).nro $(NAME).nacp
