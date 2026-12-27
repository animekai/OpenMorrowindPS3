.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Define PSL1GHT (ruta de la instalacion de psl1ght)")
endif
ifeq ($(strip $(PS3DEV)),)
$(error "Define PS3DEV (ruta del ps3toolchain)")
endif

include $(PSL1GHT)/ppu_rules
.RECIPEPREFIX := >

# ----------------------------------------------------------------------------
# Identidad del PKG
# ----------------------------------------------------------------------------
VERSION          := v0.1
FECHA_PKG        ?= $(shell date +"%m%d-%H%M")
export FECHA_PKG
export FECHA_PKG_STRING := $(FECHA_PKG)

VERSION_PREFIX   := gcmrsx
PKG_NAME         := OpenMorrowindPS3_$(VERSION)_$(VERSION_PREFIX)_$(FECHA_PKG)
TARGET           := $(PKG_NAME)
BUILD            := build

TITLE            := OpenMorrowind PS3 RSX $(VERSION) ($(FECHA_PKG))
APPID            := MORR0004
CONTENTID        := UP0001-$(APPID)_00-0000000000000000

# Assets del PKG (ICON0/PIC1/SND0/USRDIR). No se suben al repositorio:
# ver pkgfiles/README.md
PKGFILES         := $(CURDIR)/pkgfiles
ICON0            := $(PKGFILES)/ICON0.PNG

# ----------------------------------------------------------------------------
# Rutas de la toolchain (todo derivado de PS3DEV/PSL1GHT, sin rutas absolutas)
# ----------------------------------------------------------------------------
PS3_CPP_SRCS     := $(wildcard source/*.cpp)
PS3_C_SRCS       := $(wildcard source/*.c)
PS3_OBJS         := $(foreach src,$(PS3_CPP_SRCS),$(BUILD)/$(basename $(notdir $(src))).o) \
                    $(foreach src,$(PS3_C_SRCS),$(BUILD)/$(basename $(notdir $(src))).o)

ZLIB_INC         := $(PS3DEV)/build/ps3libraries/build/zlib-1.2.13
ZLIB_LIB         := $(PS3DEV)/portlibs/ppu/lib
INCLUDES         := -Isource -I$(PSL1GHT)/ppu/include \
                    -I$(PSL1GHT)/ppu/powerpc64-ps3-elf/include \
                    -I$(PSL1GHT)/portlibs/ppu/include -I$(ZLIB_INC)

MACHDEP          := -D__CELLOS_LV2__ -D__PS3__ -DPS3
CFLAGS           := $(MACHDEP) $(INCLUDES) -O2 -Wall
CXXFLAGS         := $(MACHDEP) $(INCLUDES) -O2 -std=c++17 -fno-exceptions -fno-rtti -Wall \
                    -fpermissive -DOPENMORROWIND_PKG_NAME=\"$(PKG_NAME)\"
LDFLAGS          := -Wl,--Map=$(notdir $@).map
LIBPATHS         := -L$(PSL1GHT)/ppu/lib -L$(PSL1GHT)/portlibs/ppu/lib -L$(ZLIB_LIB)
LIBS             := -lrsx -lgcm_sys -lio -lsysutil -lsysmodule -lrt -llv2 -lz -lm -lstdc++

.PHONY: all clean pkg dirs backup_pkg

all: pkg

dirs:
> @mkdir -p $(BUILD)

$(BUILD)/%.o: source/%.cpp | dirs
> @echo "CXX $<"
> $(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: source/%.c | dirs
> @echo "CC $<"
> $(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(PS3_OBJS)
> @echo "LD $@"
> $(CXX) $^ $(LDFLAGS) $(LIBPATHS) $(LIBS) -o $@

pkg: $(TARGET).elf
> @echo "Building self/pkg..."
> SELF_ELF="$(BUILDDIR)/$(notdir $(TARGET).elf)"; \
> $(STRIP) $(TARGET).elf -o "$$SELF_ELF"; \
> $(SPRX) "$$SELF_ELF"; \
> $(SELF) "$$SELF_ELF" "$(BUILDDIR)/$(TARGET).self"; \
> $(FSELF) "$$SELF_ELF" "$(BUILDDIR)/$(TARGET).fake.self"; \
> mkdir -p $(BUILDDIR)/pkg/USRDIR; \
> if [ -f "$(ICON0)" ]; then cp "$(ICON0)" "$(BUILDDIR)/pkg/ICON0.PNG"; fi; \
> $(SELF_NPDRM) "$$SELF_ELF" "$(BUILDDIR)/pkg/USRDIR/EBOOT.BIN" $(CONTENTID) >> /dev/null; \
> $(SFO) --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) "$(BUILDDIR)/pkg/PARAM.SFO"; \
> for f in ICON0.PNG PIC1.PNG SND0.AT3; do \
>   if [ -f "$(PKGFILES)/$$f" ]; then cp "$(PKGFILES)/$$f" "$(BUILDDIR)/pkg/"; fi; \
> done; \
> if [ -d "$(PKGFILES)/USRDIR" ]; then cp -rf "$(PKGFILES)/USRDIR" "$(BUILDDIR)/pkg/"; fi; \
> $(PKG) --contentid $(CONTENTID) "$(BUILDDIR)/pkg/" "$(TARGET).pkg" >> /dev/null; \
> cp "$(TARGET).pkg" "$(basename $(TARGET).pkg).gnpdrm.pkg"; \
> $(PACKAGE_FINALIZE) "$(basename $(TARGET).pkg).gnpdrm.pkg"; \
> echo "PKG creado: $(TARGET).pkg"

backup_pkg:
> @mkdir -p ../backups
> @PKG="$(lastword $(sort $(wildcard $(CURDIR)/OpenMorrowindPS3_*.pkg)))"; \
> if [ -z "$$PKG" ]; then echo "No hay OpenMorrowindPS3_*.pkg generado"; exit 1; fi; \
> cp "$$PKG" ../backups/; echo "Backup: backups/$$(basename $$PKG)"

clean:
> rm -rf $(BUILD) $(TARGET).elf $(TARGET).self $(TARGET).fake.self $(TARGET).pkg