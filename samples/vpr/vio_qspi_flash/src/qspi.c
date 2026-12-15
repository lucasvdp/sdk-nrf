/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/irq.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <hal/nrf_vpr_csr.h>
#include <hal/nrf_vpr_csr_vio.h>
#include <hal/nrf_vpr_csr_vtim.h>

#include "qspi.h"

/*
 * QSPI controller on the FLPR using the VPR VIO shift engine, up to 128 MHz SCLK.
 *
 * How the shift engine is used:
 * - VTIM counter 0 (CNT0) runs at half the SCLK period. In OutBBufToggleClk mode, VIO 0 (SCLK)
 *   toggles on every CNT0 event and the next frame is output on every falling edge (SPI mode 0).
 * - All transfers use 4-bit frames on VIO 1..4 (IO3, IO0, IO2, IO1), so one 32-bit OUTB or INB
 *   word is 8 clocks: 1 byte in single line mode, 4 bytes in quad mode. Output pins in the
 *   shift range that are not part of the frame are driven low, so single line transfers use
 *   4-bit frames too, to keep HOLD# and WP# high.
 * - Words are queued in OUTB together with SHIFTCTRLB. Each write blocks until the last frame
 *   of the previous word. A transfer ends by queuing a NoShifting word holding the idle pin
 *   levels, without it the clock keeps toggling.
 * - For receiving, VTIM counter 1 (CNT1) runs once per SCLK period and samples VIO 1..4 into
 *   INB (input shifting on the output pins). The data pins are inputs during the receive phase.
 * - Once the shift engine has been used, CNT0 events copy OUTB to OUT, even in NoShifting
 *   mode, so CNT0 is stopped after every transfer.
 *
 * The flash data lines are not connected to the VIO in order. Data is reshuffled before it is
 * sent and after it is received (data_to_pins(), quad_bytes()), so the timing critical loops
 * only move words.
 */

/* VIO mapping of the on-board flash, see the vpr_launcher overlay. */
#define CLK_VIO 0
#define IO3_VIO 1 /* HOLD#/RESET# */
#define IO0_VIO 2 /* SI */
#define IO2_VIO 3 /* WP# */
#define IO1_VIO 4 /* SO */
#define CS_VIO	5

#define CLK_MASK BIT(CLK_VIO)
#define IO0_MASK BIT(IO0_VIO)
#define IO1_MASK BIT(IO1_VIO)
#define IO2_MASK BIT(IO2_VIO)
#define IO3_MASK BIT(IO3_VIO)
#define CS_MASK	 BIT(CS_VIO)

/* Single line SPI by default: IO1 is an input, HOLD# and WP# are kept high. */
#define DATA_PINS (IO0_MASK | IO1_MASK | IO2_MASK | IO3_MASK)
#define OUT_PINS  (CLK_MASK | IO0_MASK | IO2_MASK | IO3_MASK | CS_MASK)
#define IDLE_PINS (CS_MASK | IO2_MASK | IO3_MASK)

/* IO2 (WP#) and IO3 (HOLD#) high in a QSPI data nibble. */
#define IO2_IO3_HIGH 0xC

/* The shift engine uses 4-bit frames on VIO 1..4, 8 clocks per 32-bit word. */
#define FRAME_WIDTH 4
#define WORD_CLOCKS 8

/*
 * INB layout: one sample per nibble, oldest sample in bits 3..0.
 * Within a nibble bit n = VIO 1 + n: bit 0 = IO3, bit 1 = IO0, bit 2 = IO2, bit 3 = IO1.
 */
#define INB_IO1_BIT 3

/* Frames driven while receiving: HOLD# and WP# high, IO0 low. */
#define RX_FRAMES data_to_pins(0xCCCCCCCC)

BUILD_ASSERT(NRF_VPR_HAS_OUTMODE_SEL, "IO0 is not on VIO 0, shift output selection is required");

#define MAX_DUMMY_WORDS (QSPI_MAX_DUMMY_CLOCKS / WORD_CLOCKS)

/* Single line frames for every byte value, see single_line_frames(). */
static uint32_t frame_lut[256];

/* Frames of one transfer: command, address and quad data. */
static uint32_t tx_frames[QSPI_MAX_CMD_LEN + QSPI_MAX_DATA_LEN / 4];

/* One extra word as the first INB read does not stall, plus dummy cycles and data. */
static uint32_t rx_raw[1 + MAX_DUMMY_WORDS + QSPI_MAX_DATA_LEN / 4];

/*
 * Map a QSPI data word (nibble bit n = IOn, first nibble in bits 31..28) to the VIO frame
 * layout used with frame width 4 starting at VIO 1 and the bit reversed OUTB write.
 */
static inline uint32_t data_to_pins(uint32_t data)
{
	return ((data & 0x11111111) << 1) |
	       ((data & 0x22222222) << 2) |
	       (data & 0x44444444) |
	       ((data & 0x88888888) >> 3);
}

/*
 * Single line SPI data as 4-bit frames: IO0 carries the data, HOLD# (IO3) and WP# (IO2)
 * stay high. Pins in the shift range that are not in the frame would be driven low.
 * Expands one byte, MSB first, to one 32-bit word (8 clocks).
 */
static uint32_t single_line_frames(uint8_t byte)
{
	uint32_t data = 0;

	for (int i = 0; i < 8; i++) {
		uint32_t nibble = IO2_IO3_HIGH | ((byte >> (7 - i)) & 1);

		data |= nibble << (28 - 4 * i);
	}

	return data_to_pins(data);
}

/* Quad data as 4-bit frames, 4 bytes per word (8 clocks), high nibble first. */
static void quad_frames(const uint8_t *data, size_t len, uint32_t *frames)
{
	for (size_t i = 0; i < len / 4; i++) {
		frames[i] = data_to_pins(sys_get_be32(&data[4 * i]));
	}
}

/* Extract the IO1 bits (single line SPI input) of one raw INB word, MSB first. */
static uint8_t single_line_byte(uint32_t raw)
{
	uint8_t value = 0;

	for (int i = 0; i < WORD_CLOCKS; i++) {
		value = (value << 1) | ((raw >> (4 * i + INB_IO1_BIT)) & 1);
	}

	return value;
}

/*
 * Convert raw INB words of a quad read to bytes. Every nibble holds one sample, the first
 * sample of a byte is its high nibble.
 */
static void quad_bytes(const uint32_t *raw, uint8_t *data, size_t words)
{
	for (size_t i = 0; i < words; i++) {
		uint32_t p = raw[i];
		/* Pin order (IO3, IO0, IO2, IO1) to nibble value (IO3 = MSB, IO0 = LSB). */
		uint32_t d = ((p & 0x11111111) << 3) |
			     ((p & 0x22222222) >> 1) |
			     (p & 0x44444444) |
			     ((p & 0x88888888) >> 2);

		/* First sample is in the low nibble of each byte, swap to get the high nibble. */
		d = ((d & 0x0F0F0F0F) << 4) | ((d >> 4) & 0x0F0F0F0F);

		sys_put_le32(d, &data[4 * i]);
	}
}

/* SHIFTCTRLB register value, same packing as nrf_vpr_csr_vio_shift_ctrl_buffered_set(). */
static inline uint32_t shift_ctrl_reg(const nrf_vpr_csr_vio_shift_ctrl_t *ctrl)
{
	return ((ctrl->shift_count << VPRCSR_NORDIC_SHIFTCTRLB_SHIFTCNTB_VALUE_Pos) &
		VPRCSR_NORDIC_SHIFTCTRLB_SHIFTCNTB_VALUE_Msk) |
	       ((ctrl->out_mode << VPRCSR_NORDIC_SHIFTCTRLB_OUTMODEB_MODE_Pos) &
		VPRCSR_NORDIC_SHIFTCTRLB_OUTMODEB_MODE_Msk) |
	       ((ctrl->frame_width << VPRCSR_NORDIC_SHIFTCTRLB_OUTMODEB_FRAMEWIDTH_Pos) &
		VPRCSR_NORDIC_SHIFTCTRLB_OUTMODEB_FRAMEWIDTH_Msk) |
	       (((uint32_t)ctrl->sel << VPRCSR_NORDIC_SHIFTCTRLB_OUTMODEB_SEL_Pos) &
		VPRCSR_NORDIC_OUTMODEB_SEL_Msk) |
	       ((ctrl->in_mode << VPRCSR_NORDIC_SHIFTCTRLB_INMODEB_MODE_Pos) &
		VPRCSR_NORDIC_SHIFTCTRLB_INMODEB_MODE_Msk);
}

/*
 * Shift out 'words' frame words (8 clocks each), SPI mode 0.
 * The shift engine drives SCLK (OutBBufToggleClk), data changes on the falling edge.
 * 'out_pins' are outputs during the transfer, in addition to the default outputs.
 * CS must be asserted by the caller. All pins are restored to their level before the call.
 */
static void spi_tx(const uint32_t *frames, size_t words, uint16_t out_pins,
		   uint16_t cnt0_top)
{
	uint16_t idle = nrf_vpr_csr_vio_out_get();
	uint16_t dir = nrf_vpr_csr_vio_dir_get();

	nrf_vpr_csr_vio_mode_out_t out_mode = {
		.mode = NRF_VPR_CSR_VIO_SHIFT_OUTB_TOGGLE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
	};
	nrf_vpr_csr_vio_shift_ctrl_t data_ctrl = {
		.shift_count = WORD_CLOCKS - 1,
		.out_mode = NRF_VPR_CSR_VIO_SHIFT_OUTB_TOGGLE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
		.in_mode = NRF_VPR_CSR_VIO_MODE_IN_CONTINUOUS,
	};
	nrf_vpr_csr_vio_shift_ctrl_t end_ctrl = {
		.shift_count = 0,
		.out_mode = NRF_VPR_CSR_VIO_SHIFT_NONE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
		.in_mode = NRF_VPR_CSR_VIO_MODE_IN_CONTINUOUS,
	};

	/* CNT0 reloads every half SCLK period, it is started below. */
	nrf_vpr_csr_vtim_count_mode_set(0, NRF_VPR_CSR_VTIM_COUNT_RELOAD);
	nrf_vpr_csr_vtim_simple_counter_top_set(0, cnt0_top);
	nrf_vpr_csr_vio_dir_set(dir | out_pins);
	nrf_vpr_csr_vio_mode_in_set(NRF_VPR_CSR_VIO_MODE_IN_CONTINUOUS);
	nrf_vpr_csr_vio_mode_out_set(&out_mode);

	/* Shift count 0: the first OUTB write is loaded together with SHIFTCTRLB. */
	nrf_vpr_csr_vio_shift_cnt_out_set(0);
	nrf_vpr_csr_vio_shift_ctrl_buffered_set(&data_ctrl);
	nrf_vpr_csr_vio_out_buffered_reversed_word_set(frames[0]);

	/* Start with 1 so the first CNT0 event happens immediately. */
	nrf_vpr_csr_vtim_simple_counter_set(0, 1);

	/* Each write blocks until the last frame of the previous word. */
	for (size_t i = 1; i < words; i++) {
		nrf_vpr_csr_vio_shift_ctrl_buffered_set(&data_ctrl);
		nrf_vpr_csr_vio_out_buffered_reversed_word_set(frames[i]);
	}

	/*
	 * Queue the idle levels. Without a queued word the clock keeps toggling. When loaded in
	 * NoShifting mode, OUTB is shifted once more by the frame width before it is copied to
	 * OUT, hence the shift.
	 */
	nrf_vpr_csr_vio_shift_ctrl_buffered_set(&end_ctrl);
	nrf_vpr_csr_vio_out_buffered_set((uint32_t)idle << FRAME_WIDTH);

	/* The idle word is loaded once the last frame has been shifted out. */
	while (nrf_vpr_csr_vio_out_buffered_dirty_check()) {
	}

	/* Stop CNT0, its events would copy OUTB to OUT again. */
	nrf_vpr_csr_vtim_count_mode_set(0, NRF_VPR_CSR_VTIM_COUNT_STOP);
	nrf_vpr_csr_vtim_simple_wait_set(0, false, 0);

	out_mode.mode = NRF_VPR_CSR_VIO_SHIFT_NONE;
	nrf_vpr_csr_vio_mode_out_set(&out_mode);
	nrf_vpr_csr_vio_out_set(idle);
	nrf_vpr_csr_vio_dir_set(dir);
}

/*
 * Receive 'words' words of 8 clocks with the shift engine, SPI mode 0.
 * The same 4-bit frames as for TX are used, VIO 1..4 are sampled on every rising edge by
 * CNT1 (input shifting on the output pins). 'in_pins' are inputs during the transfer, output
 * pins in the frame keep HOLD# and WP# high.
 * Stores the raw INB values: one extra word first, as the first INB read does not stall.
 */
static void spi_rx(uint32_t *raw, size_t words, uint16_t in_pins, uint16_t cnt0_top)
{
	uint16_t idle = nrf_vpr_csr_vio_out_get();
	uint16_t dir = nrf_vpr_csr_vio_dir_get();

	nrf_vpr_csr_vio_mode_out_t out_mode = {
		.mode = NRF_VPR_CSR_VIO_SHIFT_OUTB_TOGGLE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
	};
	nrf_vpr_csr_vio_shift_ctrl_t data_ctrl = {
		.shift_count = WORD_CLOCKS - 1,
		.out_mode = NRF_VPR_CSR_VIO_SHIFT_OUTB_TOGGLE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
		.in_mode = NRF_VPR_CSR_VIO_MODE_IN_SHIFT,
	};
	/* Input keeps shifting after the clock stops, so a misaligned INB read can not hang. */
	nrf_vpr_csr_vio_shift_ctrl_t end_ctrl = {
		.shift_count = WORD_CLOCKS - 1,
		.out_mode = NRF_VPR_CSR_VIO_SHIFT_NONE,
		.frame_width = FRAME_WIDTH,
		.sel = IO3_VIO,
		.in_mode = NRF_VPR_CSR_VIO_MODE_IN_SHIFT,
	};
	uint32_t *p = &raw[1];
	uint32_t n = words - 1;

	/* CNT0 drives SCLK as in spi_tx(), CNT1 triggers the input sampling. */
	nrf_vpr_csr_vtim_count_mode_set(0, NRF_VPR_CSR_VTIM_COUNT_RELOAD);
	nrf_vpr_csr_vtim_count_mode_set(1, NRF_VPR_CSR_VTIM_COUNT_RELOAD);
	nrf_vpr_csr_vtim_simple_counter_top_set(0, cnt0_top);
	/* CNT1 samples once per SCLK period. */
	nrf_vpr_csr_vtim_simple_counter_top_set(1, 2 * (cnt0_top + 1) - 1);

	/*
	 * The clock and the output frames work as in spi_tx(), the first word is loaded
	 * together with SHIFTCTRLB.
	 */
	nrf_vpr_csr_vio_dir_set(dir & ~in_pins);
	nrf_vpr_csr_vio_mode_out_set(&out_mode);
	nrf_vpr_csr_vio_mode_in_set(NRF_VPR_CSR_VIO_MODE_IN_SHIFT);
	nrf_vpr_csr_vio_shift_cnt_out_set(0);
	nrf_vpr_csr_vio_shift_cnt_in_set(0);
	nrf_vpr_csr_vio_shift_ctrl_buffered_set(&data_ctrl);
	nrf_vpr_csr_vio_out_buffered_reversed_word_set(RX_FRAMES);

	/*
	 * The first CNT1 event only loads SHIFTCNTIN, it does not sample, and it must be
	 * triggered right away (starting CNT1 at any other value shifts the data by one bit).
	 * CNT0 starts half a period later, so every following CNT1 event (once per period)
	 * coincides with a rising edge.
	 */
	nrf_vpr_csr_vtim_combined_counter_set(NRF_VPR_CSR_VTIM_COUNTER_VAL((cnt0_top + 2), 1));

	raw[0] = nrf_vpr_csr_vio_in_buffered_get();

	/*
	 * Timing critical: at 128 MHz SCLK there are only 16 core cycles per word.
	 *
	 * Equivalent C:
	 *	for (i = 0; i < words - 1; i++) {
	 *		// Queue the next word (blocks until the last frame of the current word)
	 *		nrf_vpr_csr_vio_shift_ctrl_buffered_set(&data_ctrl);
	 *		nrf_vpr_csr_vio_out_buffered_reversed_word_set(RX_FRAMES);
	 *		// Read the current word (blocks until it is received)
	 *		*p++ = nrf_vpr_csr_vio_in_buffered_get();
	 *	}
	 */
	if (n) {
		__asm__ volatile(
			"loop%=:\n"
			"	csrw	%[sctrl], %[ctrl]\n"
			"	csrw	%[outbrw], %[frames]\n"
			"	csrr	t0, %[inb]\n"
			"	sw	t0, 0(%[p])\n"
			"	addi	%[p], %[p], 4\n"
			"	addi	%[n], %[n], -1\n"
			"	bnez	%[n], loop%=\n"
			: [p] "+r"(p), [n] "+r"(n)
			: [sctrl] "i"(VPRCSR_NORDIC_SHIFTCTRLB),
			  [outbrw] "i"(VPRCSR_NORDIC_OUTBRW),
			  [inb] "i"(VPRCSR_NORDIC_INB),
			  [ctrl] "r"(shift_ctrl_reg(&data_ctrl)),
			  [frames] "r"(RX_FRAMES)
			: "t0", "memory");
	}

	/* Queue the idle levels (see spi_tx()) and read the last word. */
	nrf_vpr_csr_vio_shift_ctrl_buffered_set(&end_ctrl);
	nrf_vpr_csr_vio_out_buffered_set((uint32_t)idle << FRAME_WIDTH);
	*p = nrf_vpr_csr_vio_in_buffered_get();

	while (nrf_vpr_csr_vio_out_buffered_dirty_check()) {
	}

	/* Stop both counters, CNT0 events would copy OUTB to OUT again. */
	nrf_vpr_csr_vtim_count_mode_set(0, NRF_VPR_CSR_VTIM_COUNT_STOP);
	nrf_vpr_csr_vtim_simple_wait_set(0, false, 0);
	nrf_vpr_csr_vtim_count_mode_set(1, NRF_VPR_CSR_VTIM_COUNT_STOP);
	nrf_vpr_csr_vtim_simple_wait_set(1, false, 0);

	out_mode.mode = NRF_VPR_CSR_VIO_SHIFT_NONE;
	nrf_vpr_csr_vio_mode_out_set(&out_mode);
	nrf_vpr_csr_vio_mode_in_set(NRF_VPR_CSR_VIO_MODE_IN_CONTINUOUS);
	nrf_vpr_csr_vio_out_set(idle);
	nrf_vpr_csr_vio_dir_set(dir);
}

/*
 * One CS framed transfer: send 'tx_words' frame words with 'out_pins' as extra outputs,
 * then receive 'rx_words' words of 8 clocks with 'in_pins' as inputs. 'raw' receives
 * rx_words + 1 raw INB words, the first one is invalid.
 * Interrupts are locked, the transfer loops can not be interrupted without losing data.
 */
static void xfer(const uint32_t *frames, size_t tx_words, uint16_t out_pins,
		       uint32_t *raw, size_t rx_words, uint16_t in_pins, uint16_t cnt0_top)
{
	unsigned int key = irq_lock();

	nrf_vpr_csr_vio_out_clear_set(CS_MASK);
	spi_tx(frames, tx_words, out_pins, cnt0_top);
	if (rx_words) {
		spi_rx(raw, rx_words, in_pins, cnt0_top);
	}
	nrf_vpr_csr_vio_out_or_set(CS_MASK);

	irq_unlock(key);
}

/* Single line frames of 'len' bytes in tx_frames, returns the number of words. */
static size_t single_line_tx(const uint8_t *buf, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		tx_frames[i] = frame_lut[buf[i]];
	}

	return len;
}

void qspi_init(void)
{
	/* Expanding a byte takes too long to do during a transfer at 128 MHz. */
	for (int i = 0; i < ARRAY_SIZE(frame_lut); i++) {
		frame_lut[i] = single_line_frames(i);
	}

	/* Enable VIO and VTIM, the pins are assigned to the FLPR by the vpr_launcher image. */
	nrf_vpr_csr_rtperiph_enable_set(true);
	nrf_vpr_csr_vtim_count_mode_set(0, NRF_VPR_CSR_VTIM_COUNT_STOP);
	nrf_vpr_csr_vtim_count_mode_set(1, NRF_VPR_CSR_VTIM_COUNT_STOP);

	/* CS# high, SCLK low, HOLD# and WP# high. */
	nrf_vpr_csr_vio_out_set(IDLE_PINS);
	nrf_vpr_csr_vio_dir_set(OUT_PINS);
}

int qspi_cmd(const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len, uint16_t speed)
{
	/* One received byte per word. */
	if (tx_len == 0 || tx_len > QSPI_MAX_CMD_LEN || rx_len > ARRAY_SIZE(rx_raw) - 1) {
		return -EINVAL;
	}

	xfer(tx_frames, single_line_tx(tx, tx_len), 0, rx_raw, rx_len, IO1_MASK, speed);

	for (size_t i = 0; i < rx_len; i++) {
		rx[i] = single_line_byte(rx_raw[1 + i]);
	}

	return 0;
}

int qspi_quad_write(const uint8_t *cmd, size_t cmd_len, const uint8_t *data, size_t len,
		    uint16_t speed)
{
	size_t n;

	if (cmd_len == 0 || cmd_len > QSPI_MAX_CMD_LEN || len > QSPI_MAX_DATA_LEN || len % 4) {
		return -EINVAL;
	}

	n = single_line_tx(cmd, cmd_len);
	quad_frames(data, len, &tx_frames[n]);

	/* IO1 is an output for the quad data. */
	xfer(tx_frames, n + len / 4, IO1_MASK, NULL, 0, 0, speed);

	return 0;
}

int qspi_quad_read(const uint8_t *cmd, size_t cmd_len, size_t dummy_clocks, uint8_t *data,
		   size_t len, uint16_t speed)
{
	size_t dummy_words = dummy_clocks / WORD_CLOCKS;

	if (cmd_len == 0 || cmd_len > QSPI_MAX_CMD_LEN || len > QSPI_MAX_DATA_LEN || len % 4 ||
	    dummy_clocks > QSPI_MAX_DUMMY_CLOCKS || dummy_clocks % WORD_CLOCKS) {
		return -EINVAL;
	}

	/* All data pins are inputs from the dummy clocks on, the raw words are decoded after. */
	xfer(tx_frames, single_line_tx(cmd, cmd_len), 0, rx_raw, dummy_words + len / 4,
	     DATA_PINS, speed);

	quad_bytes(&rx_raw[1 + dummy_words], data, len / 4);

	return 0;
}
