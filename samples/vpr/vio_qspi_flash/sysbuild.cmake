# Copyright (c) 2026 Nordic Semiconductor ASA
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause

if("${BOARD}" MATCHES "nrf9251" AND "${BOARD_QUALIFIERS}" MATCHES "cpuflpr")
  set(vpr_launcher_EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/sysbuild/vpr_launcher/nrf9251_flpr.overlay CACHE INTERNAL "")
endif()
