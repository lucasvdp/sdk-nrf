/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef GD25LE255E_H_
#define GD25LE255E_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* GigaDevice GD25LE255E, 256 Mbit 1.8 V QSPI NOR flash on the nRF9251 DK. */

#define FLASH_NAME	  "GD25LE255E"
#define FLASH_JEDEC_ID	  0xc86019
#define FLASH_SIZE	  (32 * 1024 * 1024)
#define FLASH_SECTOR_SIZE 4096
#define FLASH_PAGE_SIZE	  256

/* Release from deep power-down, it may have been left there by a previous application. */
void flash_wakeup(void);

/* Enter deep power-down, only flash_wakeup() is accepted after this. */
void flash_deep_power_down(void);

uint32_t flash_read_jedec_id(void);

/*
 * Quad transfers need the QE bit. It is set in the volatile status register only, so the
 * non-volatile value is not changed and QE is cleared again at power-off.
 */
bool flash_quad_enable(void);

/* Erase the sector at 'addr' (single line, 8 MHz). */
int flash_sector_erase(uint32_t addr);

/*
 * Quad page program (1-1-4) at 128 MHz. 'len' must be a multiple of 4 and may not cross a
 * page boundary.
 */
int flash_quad_page_program(uint32_t addr, const uint8_t *data, size_t len);

/* Quad output fast read (1-1-4) at 128 MHz, 'len' must be a multiple of 4. */
int flash_quad_read(uint32_t addr, uint8_t *data, size_t len);

#endif /* GD25LE255E_H_ */
