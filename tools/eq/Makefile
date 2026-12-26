CROSS_CC ?= ../../out/musicos/host/bin/arm-buildroot-linux-gnueabihf-gcc
CFLAGS   ?= -O2 -Wall -Wextra

all: musicos-eq-stock

musicos-eq-stock: eq_stock_load.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f musicos-eq-stock

.PHONY: all clean
