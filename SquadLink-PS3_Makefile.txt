.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error Please set PSL1GHT to your PSL1GHT installation directory)
endif

TITLE       := SquadLink PS3
APPID       := SQLK00001
TITLE_ID    := $(APPID)
CONTENTID   := UP0001-$(APPID)_00-0000000000000000
ICON0       := $(CURDIR)/release/ICON0.PNG

include $(PSL1GHT)/ppu_rules

TARGET      := SquadLink_PS3
BUILD       := build
SOURCES     := source
PKGFILES    := $(CURDIR)/release

CFLAGS      := -O2 -Wall -Wextra -std=gnu99 -mcpu=cell $(MACHDEP) $(INCLUDE)
LDFLAGS     := $(MACHDEP) -Wl,-Map,$(notdir $@).map
LIBS        := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto \
               -lnet -lnetctl -lrsx -lgcm_sys -lio -lsysutil -lm \
               -ltiny3d -lfont -lsimdmath
LIBDIRS     := $(PORTLIBS)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT   := $(CURDIR)/$(TARGET)
export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)
export BUILDDIR := $(CURDIR)/$(BUILD)

CFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES    := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
sFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
SFILES      := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.S)))

ifeq ($(strip $(CPPFILES)),)
export LD := $(CC)
else
export LD := $(CXX)
endif

export OFILES := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) \
                 $(sFILES:.s=.o) $(SFILES:.S=.o)
export INCLUDE := $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  $(LIBPSL1GHT_INC) -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib) \
                   $(LIBPSL1GHT_LIB)

$(OUTPUT).pkg: $(ICON0) $(wildcard $(PKGFILES)/USRDIR/*)

.PHONY: all pkg clean run
all: pkg

$(BUILD):
	@mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

pkg: $(BUILD) $(OUTPUT).pkg

run: $(OUTPUT).self
	ps3load $<

clean:
	rm -rf $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self \
	       $(OUTPUT).pkg $(OUTPUT).gnpdrm.pkg

else

DEPENDS := $(OFILES:.o=.d)
$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
