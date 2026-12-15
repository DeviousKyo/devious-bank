#---------------------------------------------------------------------------------
# Devious Bank for Switch - bank + local network trading with the 3DS app.
# Based on the devkitPro Switch application template. Build from the project root with
#   powershell -ExecutionPolicy Bypass -File .\build.ps1 switch
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
TARGET		:=	DeviousBank
BUILD		:=	build

PKSMCORE	:=	../lib/PKSM-Core

# The shared core (bank, slots, storage, trade protocol, summaries) is the same code the
# 3DS app uses; platform/switch holds the libnx parts.
SOURCES		:=	source \
				../source/core \
				../source/platform/switch \
				$(PKSMCORE)/source/i18n \
				$(PKSMCORE)/source/personal \
				$(PKSMCORE)/source/pkx \
				$(PKSMCORE)/source/sav \
				$(PKSMCORE)/source/utils \
				$(PKSMCORE)/source/wcx \
				$(PKSMCORE)/memecrypto

DATA		:=
INCLUDES	:=	source \
				../include \
				../source \
				$(PKSMCORE)/include \
				$(PKSMCORE)/include/enums \
				$(PKSMCORE)/include/personal \
				$(PKSMCORE)/include/pkx \
				$(PKSMCORE)/include/sav \
				$(PKSMCORE)/include/utils \
				$(PKSMCORE)/include/wcx \
				$(PKSMCORE)/memecrypto

# romfs is assembled at build time (see romfs-stage below) from:
#   switch/romfs/            the bundled font (and its license)
#   romfs/i18n, romfs/personal   PKSM-Core's game data, shared with the 3DS build
#   assets/pkm_icons/*.png   the Pokemon box icons, shared with the 3DS build
ROMFS		:=	$(BUILD)/romfs

APP_TITLE	:=	Devious Bank
APP_AUTHOR	:=	Devious Bank contributors
APP_VERSION	:=	0.1.0
ICON		:=	icon.jpg

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS	:=	-g -Wall -O2 -ffunction-sections \
			$(ARCH) $(DEFINES)

CFLAGS	+=	$(INCLUDE) -D__SWITCH__ `$(PREFIX)pkg-config --cflags sdl2 SDL2_ttf SDL2_image`

# PKSM-Core needs exceptions and RTTI (the 3DS build uses the same flags).
CXXFLAGS	:= $(CFLAGS) -std=gnu++23 -fexceptions -frtti

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS	:=	`$(PREFIX)pkg-config --libs sdl2 SDL2_ttf SDL2_image` -lnx

LIBDIRS	:= $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

export LD	:=	$(CXX)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export APP_ICON := $(TOPDIR)/$(ICON)
export NROFLAGS += --icon=$(APP_ICON)
export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)

.PHONY: $(BUILD) clean all romfs-stage

all: $(BUILD)

# Copies only what changed, so later builds are quick.
romfs-stage:
	@mkdir -p $(ROMFS)/pkm $(ROMFS)/font
	@cp -ru romfs/font/. $(ROMFS)/font/
	@cp -ru ../romfs/i18n ../romfs/personal $(ROMFS)/
	@cp -u ../assets/pkm_icons/*.png $(ROMFS)/pkm/

$(BUILD): romfs-stage
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

all	:	$(OUTPUT).nro

# The .nro embeds romfs: rebuild it when the staged data changes (not exported - the list
# is long).
ROMFS_FILES	:=	$(shell find $(TOPDIR)/$(ROMFS) -type f)

$(OUTPUT).nro	:	$(OUTPUT).elf $(OUTPUT).nacp $(ROMFS_FILES)

$(OUTPUT).elf	:	$(OFILES)

$(OFILES_SRC)	: $(HFILES_BIN)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
