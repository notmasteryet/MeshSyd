#pragma once
#include <stdio.h>
#define esp_rom_printf(...) fprintf(stderr, __VA_ARGS__)
