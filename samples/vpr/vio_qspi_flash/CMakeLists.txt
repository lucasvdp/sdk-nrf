# Copyright (c) 2026 Nordic Semiconductor ASA
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(vpr_vio_qspi_flash)

# NORDIC SDK APP START
target_sources(app PRIVATE
  src/main.c
  src/qspi.c
  src/gd25le255e.c
)
# NORDIC SDK APP END
