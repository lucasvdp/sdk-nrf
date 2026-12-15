/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "gd25le255e.h"
#include "qspi.h"

/* One page in the last sector is tested. */
#define TEST_ADDR (FLASH_SIZE - FLASH_SECTOR_SIZE)
#define TEST_LEN  FLASH_PAGE_SIZE

/* Power measurement sequence. */
#define SMALL_READ_LEN 32 /* One cache line */
#define LARGE_READ_LEN (64 * 1024)
#define IDLE_TIME_MS   1000

static uint8_t pattern[TEST_LEN];
static uint8_t erased[TEST_LEN];
static uint8_t read_buf[QSPI_MAX_DATA_LEN];

/* Erase, quad program and quad read back one page. */
static bool test_page(void)
{
	/* Erase first, so the test does not pass on data written by a previous run. */
	if (flash_sector_erase(TEST_ADDR)) {
		printf("Sector erase timeout\n");
		return false;
	}

	flash_quad_read(TEST_ADDR, read_buf, TEST_LEN);
	if (memcmp(read_buf, erased, TEST_LEN) != 0) {
		printf("Erase at 0x%08x: FAIL\n", TEST_ADDR);
		return false;
	}

	if (flash_quad_page_program(TEST_ADDR, pattern, TEST_LEN)) {
		printf("Page program failed\n");
		return false;
	}

	flash_quad_read(TEST_ADDR, read_buf, TEST_LEN);

	return memcmp(read_buf, pattern, TEST_LEN) == 0;
}

/* Quad read 'len' bytes (multiple of 4) in chunks of one transfer, the data is discarded. */
static void read_discard(uint32_t addr, size_t len)
{
	for (size_t off = 0; off < len; off += QSPI_MAX_DATA_LEN) {
		flash_quad_read(addr + off, read_buf, MIN(QSPI_MAX_DATA_LEN, len - off));
	}
}

int main(void)
{
	uint32_t id;

	printf("VPR VIO QSPI flash sample on %s\n", CONFIG_BOARD_TARGET);

	for (int i = 0; i < TEST_LEN; i++) {
		pattern[i] = i;
	}
	memset(erased, 0xFF, sizeof(erased));

	qspi_init();
	flash_wakeup();

	id = flash_read_jedec_id();
	printf("JEDEC ID: %06x %s\n", id, id == FLASH_JEDEC_ID ? "OK (" FLASH_NAME ")" : "FAIL");

	printf("Quad enable: %s\n", flash_quad_enable() ? "OK" : "FAIL");

	printf("Quad write and read %d bytes at 128 MHz: %s\n", TEST_LEN,
	       test_page() ? "OK" : "FAIL");

	/*
	 * The console output is blocking, only the last character (87 us at 115200 baud) may
	 * still be sent when a transfer starts.
	 */
	printf("Power: idle %u ms\n", IDLE_TIME_MS);
	k_msleep(IDLE_TIME_MS);

	printf("Power: read %u B\n", SMALL_READ_LEN);
	read_discard(0, SMALL_READ_LEN);

	printf("Power: idle %u ms\n", IDLE_TIME_MS);
	k_msleep(IDLE_TIME_MS);

	printf("Power: read %u B\n", LARGE_READ_LEN);
	read_discard(0, LARGE_READ_LEN);

	printf("Power: idle %u ms\n", IDLE_TIME_MS);
	k_msleep(IDLE_TIME_MS);

	printf("Power: deep power-down\n");
	flash_deep_power_down();

	while (1) {
		k_msleep(1000);
	}

	return 0;
}
