export APP_VERSION	:=	3.6.1

ifeq ($(RELEASE),)
	export APP_VERSION	:=	$(APP_VERSION)-$(shell git describe --dirty --always)
endif

.PHONY: clean all switch2 nx pc dist-bin

# This fork ships the Switch 2 build (as CI does). The upstream nx and pc
# targets are kept but are not maintained and do not currently build.
all: switch2

switch2:
	$(MAKE) -f switch2/Makefile

romfs:
	@mkdir -p romfs

romfs/assets.zip	:	romfs assets
	@rm -f romfs/assets.zip
	@zip -rj romfs/assets.zip assets

dist-bin:	romfs/assets.zip
	$(MAKE) -f Makefile.nx dist-bin

nx:	romfs/assets.zip
	$(MAKE) -f Makefile.nx

pc:	romfs/assets.zip
	$(MAKE) -f Makefile.pc

clean:
	$(MAKE) -f switch2/Makefile clean
	@rm -Rf romfs
	$(MAKE) -f Makefile.pc clean
	$(MAKE) -f Makefile.nx clean
