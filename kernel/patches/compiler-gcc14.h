/*
 * Build-only shim for old kernels without compiler-gcc14.h.
 * Copy to $KERNEL_SRC/include/linux/compiler-gcc14.h when using GCC >= 14;
 * a 4.9-era cross compiler is preferred for 3.10 kernels.
 */
#include "compiler-gcc4.h"
