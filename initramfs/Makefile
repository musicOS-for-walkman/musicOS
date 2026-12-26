ASSETS ?= ../../.tmp/m1/dual
STOCK_BOOT ?= ../../.tmp/m1/boot-current.img
BASE_ROOT ?=

all:
	ASSETS="$(ASSETS)" STOCK_BOOT="$(STOCK_BOOT)" BASE_ROOT="$(BASE_ROOT)" ./build.sh

clean:
	rm -rf build out

.PHONY: all clean
