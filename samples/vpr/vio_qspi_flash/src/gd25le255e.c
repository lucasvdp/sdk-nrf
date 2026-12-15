/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "gd25le255e.h"
#include "qspi.h"

/* 4-byte address commands, they work in both 3-byte and 4-byte address mode. */
#define CMD_WRITE_ENABLE	 0x06
#define CMD_WRITE_ENABLE_VSR	 0x50 /* Volatile status register write */
#define CMD_WRITE_STATUS	 0x01 /* Status register 1 and 2 */
#define CMD_READ_STATUS		 0x05
#define CMD_READ_STATUS2	 0x35
#define CMD_RELEASE_DPD		 0xAB
#define CMD_DEEP_POWER_DOWN	 0xB9
#define CMD_READ_JEDEC		 0x9F
#define CMD_QUAD_READ_4B	 0x6C /* 1-1-4 */
#define CMD_QUAD_PAGE_PROGRAM_4B 0x34 /* 1-1-4 */
#define CMD_SECTOR_ERASE_4B	 0x21

/* Command and 4-byte address. */
#define CMD_ADDR_LEN 5

/* The dummy clocks also absorb the lost first sample at 128 MHz, see qspi.h. */
#define QUAD_READ_DUMMY_CLOCKS 8

/* Status register 1: Write In Progress. */
#define STATUS_WIP BIT(0)

/*
 * Status register 2: Quad Enable (QER S2B1v1). It is set with a Write Status command that
 * writes status register 1 and 2.
 */
#define STATUS2_QE BIT(1)

/* Release from deep power-down (tRES1). */
#define T_EXIT_DPD_US 30

#define ERASE_TIMEOUT_MS   500
#define PROGRAM_TIMEOUT_MS 10

BUILD_ASSERT(FLASH_PAGE_SIZE <= QSPI_MAX_DATA_LEN, "A page must fit in one transfer");

/* Single line command at 8 MHz. */
static void cmd(const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len)
{
	(void)qspi_cmd(tx, tx_len, rx, rx_len, QSPI_SPEED_8MHZ);
}

static void cmd_byte(uint8_t opcode)
{
	cmd(&opcode, 1, NULL, 0);
}

static uint8_t read_reg(uint8_t opcode)
{
	uint8_t value;

	cmd(&opcode, 1, &value, 1);

	return value;
}

/* Poll the Write In Progress bit after an erase or program command. */
static int wait_ready(uint32_t timeout_ms)
{
	for (uint32_t i = 0; i < timeout_ms * 10; i++) {
		if (!(read_reg(CMD_READ_STATUS) & STATUS_WIP)) {
			return 0;
		}
		k_busy_wait(100);
	}

	return -ETIMEDOUT;
}

/* Command followed by a 4-byte address. */
static void cmd_addr(uint8_t *buf, uint8_t opcode, uint32_t addr)
{
	buf[0] = opcode;
	sys_put_be32(addr, &buf[1]);
}

void flash_wakeup(void)
{
	cmd_byte(CMD_RELEASE_DPD);
	k_busy_wait(T_EXIT_DPD_US);
}

void flash_deep_power_down(void)
{
	cmd_byte(CMD_DEEP_POWER_DOWN);
}

uint32_t flash_read_jedec_id(void)
{
	uint8_t opcode = CMD_READ_JEDEC;
	uint8_t id[3];

	cmd(&opcode, 1, id, sizeof(id));

	return sys_get_be24(id);
}

bool flash_quad_enable(void)
{
	uint8_t sr1 = read_reg(CMD_READ_STATUS);
	uint8_t sr2 = read_reg(CMD_READ_STATUS2);

	if (!(sr2 & STATUS2_QE)) {
		uint8_t wrsr[] = {CMD_WRITE_STATUS, sr1, sr2 | STATUS2_QE};

		cmd_byte(CMD_WRITE_ENABLE_VSR);
		cmd(wrsr, sizeof(wrsr), NULL, 0);
	}

	return read_reg(CMD_READ_STATUS2) & STATUS2_QE;
}

int flash_sector_erase(uint32_t addr)
{
	uint8_t buf[CMD_ADDR_LEN];

	cmd_addr(buf, CMD_SECTOR_ERASE_4B, addr);

	cmd_byte(CMD_WRITE_ENABLE);
	cmd(buf, sizeof(buf), NULL, 0);

	return wait_ready(ERASE_TIMEOUT_MS);
}

int flash_quad_page_program(uint32_t addr, const uint8_t *data, size_t len)
{
	uint8_t buf[CMD_ADDR_LEN];
	int err;

	cmd_addr(buf, CMD_QUAD_PAGE_PROGRAM_4B, addr);

	cmd_byte(CMD_WRITE_ENABLE);
	err = qspi_quad_write(buf, sizeof(buf), data, len, QSPI_SPEED_128MHZ);
	if (err) {
		return err;
	}

	return wait_ready(PROGRAM_TIMEOUT_MS);
}

int flash_quad_read(uint32_t addr, uint8_t *data, size_t len)
{
	uint8_t buf[CMD_ADDR_LEN];

	cmd_addr(buf, CMD_QUAD_READ_4B, addr);

	return qspi_quad_read(buf, sizeof(buf), QUAD_READ_DUMMY_CLOCKS, data, len,
			      QSPI_SPEED_128MHZ);
}
