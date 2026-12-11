#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

include $(DEVKITARM)/ds_rules

# Programme ARM7 du son (ds/arm7, construit avant par construire.sh, ARM7_ELF=...) : remplace ds7_maine.elf de calico. docs/son.md
ifneq ($(strip $(ARM7_ELF)),)
_ARM7_ELF	:=	-7 $(ARM7_ELF)
endif

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# INCLUDES is a list of directories containing extra header files
#---------------------------------------------------------------------------------
TARGET		:=	DarkSaviorDS
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	include build
NITRO		:=	nitrofiles

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
# code ARM (pas Thumb) : docs/performance.md §2
ARCH	:=	-march=armv5te -mtune=arm946e-s -marm

CFLAGS	:=	-g -Wall -O2 -ffunction-sections -fdata-sections\
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -DARM9
# ROM de comparaison d'une optimisation en mesure : make MESURE=-DOPTI_...=0 (systemes.h)
CFLAGS	+=	$(MESURE)
CFLAGS	+=	$(VIEWER)
# diagnostic local (systemes.h) : variable DIAG de construire.sh
CFLAGS	+=	$(DIAG)
CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=ds_arm9.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
# fonctions du jeu principal que seuls les modules (liés à part, ds/modules.sh) appellent : --gc-sections les supprimerait
LDFLAGS	+=	-Wl,--undefined=saturn_attente
# noyaux des bouquets du fond 445 (source/feux_445.c, extra local facultatif), appelés seulement par le module 445 ; VPATH : passe
# de make dans build/
ifneq ($(wildcard $(addsuffix /feux_445.c,source $(VPATH))),)
LDFLAGS	+=	-Wl,--undefined=m445_noyau_deplacer -Wl,--undefined=m445_noyau_projeter -Wl,--undefined=m445_noyau_polygones
endif

#---------------------------------------------------------------------------------
# any extra libraries we wish to link with the project
#---------------------------------------------------------------------------------
LIBS	:= -lfilesystem -lfat -lnds9


#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:=	$(LIBNDS)

#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)

ifneq ($(strip $(NITRO)),)
export NITRO_FILES	:=	$(CURDIR)/$(NITRO)
endif

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.bin)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
	export LD	:=	$(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
	export LD	:=	$(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES	:=	$(addsuffix .o,$(BINFILES)) \
					$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
					$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean

# ARRET_ELF=1 : s'arrête à l'ELF (construire.sh empaquette la ROM une seule fois, après les modules)
#---------------------------------------------------------------------------------
$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile $(if $(ARRET_ELF),$(OUTPUT).elf)

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).nds $(TARGET).ds.gba


#---------------------------------------------------------------------------------
else

DEPENDS	:=	$(OFILES:.o=.d)

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
$(OUTPUT).nds	: 	$(OUTPUT).elf
$(OUTPUT).elf	:	$(OFILES)

# logique traduite (saturn_logique_N.c, compilées en parallèle) : sans informations de débogage, beaucoup plus rapide à compiler
# + Thumb (-mthumb après -marm : le dernier l'emporte) : code traduit nettement plus compact, RAM comptée (docs/memoire.md). À mesurer : « logique » ms
saturn_logique_%.o : CFLAGS += -g0 -mthumb

#---------------------------------------------------------------------------------
%.bin.o %_bin.h	:	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	$(bin2o)


-include $(DEPENDS)

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
