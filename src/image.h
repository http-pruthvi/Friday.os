#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
/* Decode PNG or baseline JPEG to 0x00RRGGBB pixels (kmalloc'd, caller kfree()s). Large images come back downscaled. */
bool img_decode(const uint8_t *file, size_t n, uint32_t **px, int *w, int *h);
