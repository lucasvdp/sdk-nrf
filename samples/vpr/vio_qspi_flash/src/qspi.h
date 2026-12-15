/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef QSPI_H_
#define QSPI_H_

#include <stddef.h>
#include <stdint.h>

/*
 * SPI mode 0 QSPI controller using the VPR VIO shift engine. Commands and addresses are sent
 * on IO0 (single line), data is single line or quad.
 *
 * Speed: the value is the CNT0 TOP, SCLK = core clock / (2 * (speed + 1)).
 * At 128 MHz the first received sample is lost, reads only work if they start with at least
 * 8 dummy clocks, which absorb it.
 */
#define QSPI_SPEED_8MHZ	  15
#define QSPI_SPEED_128MHZ 0

/* Max length of command, address and mode bytes. */
#define QSPI_MAX_CMD_LEN 8

/* Max data length of one transfer. */
#define QSPI_MAX_DATA_LEN 256

/* Max number of dummy clocks of a quad read. */
#define QSPI_MAX_DUMMY_CLOCKS 32

/* Assign the shift engine and set the pins to idle (CS# high, HOLD# and WP# high). */
void qspi_init(void);

/*
 * Single line transfer: send 'tx_len' bytes on IO0, then receive 'rx_len' bytes on IO1.
 * 'rx_len' may be 0.
 */
int qspi_cmd(const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len, uint16_t speed);

/*
 * Quad write (1-1-4): send 'cmd_len' bytes on IO0, then 'len' data bytes on IO0..IO3.
 * 'len' must be a multiple of 4.
 */
int qspi_quad_write(const uint8_t *cmd, size_t cmd_len, const uint8_t *data, size_t len,
		    uint16_t speed);

/*
 * Quad read (1-1-4): send 'cmd_len' bytes on IO0, wait 'dummy_clocks', then receive 'len' data
 * bytes on IO0..IO3. 'dummy_clocks' must be a multiple of 8, 'len' a multiple of 4.
 */
int qspi_quad_read(const uint8_t *cmd, size_t cmd_len, size_t dummy_clocks, uint8_t *data,
		   size_t len, uint16_t speed);

#endif /* QSPI_H_ */
