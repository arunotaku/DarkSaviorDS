#---------------------------------------------------------------------------------
# Programme ARM7 de Dark Savior DS (son7.elf) : services de calico + pilote son 68000 de la Saturn traduit. docs/son.md
# Construit par construire.sh avant la ROM (make ARM7_ELF=.../son7.elf dans ds/). D'après le modèle combined/arm7 de devkitPro.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

include $(DEVKITARM)/ds_rules

TARGET   := son7
BUILD    := build
SOURCES  := source
INCLUDES := source ../include

# Thumb (code compact : la WRAM de l'ARM7 est petite), -O2 : le pilote tourne à chaque minuterie du SCSP
ARCH :=	-march=armv4t -mtune=arm7tdmi -mthumb

CFLAGS   := -g -Wall -O2 -ffunction-sections -fdata-sections\
            $(ARCH) $(INCLUDE) -DARM7
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=ds_arm7.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(notdir $*).map

LIBS := -lnds7

LIBDIRS	:= $(LIBNDS)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export ARM7ELF := $(CURDIR)/$(TARGET).elf
export DEPSDIR := $(CURDIR)/$(BUILD)
export VPATH := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

export LD := $(CC)
export OFILES := $(CFILES:.c=.o) $(SFILES:.s=.o)
export INCLUDE  := $(foreach dir,$(INCLUDES),-iquote $(CURDIR)/$(dir))\
                   $(foreach dir,$(LIBDIRS),-I$(dir)/include)\
                   -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf

else

DEPENDS	:=	$(OFILES:.o=.d)

$(ARM7ELF) : $(OFILES)

-include $(DEPENDS)

endif
