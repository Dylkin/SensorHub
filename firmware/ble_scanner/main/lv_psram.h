#pragma once

#include <stddef.h>

/* Included by LVGL's lv_mem.c when it initializes its built-in TLSF pool. */
void *lv_psram_pool_alloc(size_t size);
#define LV_MEM_POOL_ALLOC lv_psram_pool_alloc
