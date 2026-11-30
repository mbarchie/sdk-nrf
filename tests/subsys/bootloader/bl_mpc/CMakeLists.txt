#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(bl_mpc)

set(BL_MPC_DIR ${ZEPHYR_NRF_MODULE_DIR}/subsys/bootloader/bl_mpc)

target_include_directories(app PRIVATE ${BL_MPC_DIR})
target_sources(app PRIVATE ${BL_MPC_DIR}/bl_mpc.c)

if(CONFIG_TEST_BL_MPC_FAKE OR CONFIG_TEST_BL_MPC_HW_REGS)
  target_compile_definitions(app PRIVATE ${CONFIG_TEST_BL_MPC_HOST_SOC})
endif()

if(CONFIG_TEST_BL_MPC_FAKE)
  target_sources(app PRIVATE src/main.c src/mpc_fakes.c)
elseif(CONFIG_TEST_BL_MPC_HW_REGS)
  set(NRFX_DIR ${ZEPHYR_HAL_NORDIC_MODULE_DIR}/nrfx)

  target_sources(app PRIVATE src/hw_nrf_test.c)
  set_source_files_properties(src/hw_nrf_test.c PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src/host_stubs;${NRFX_DIR};${NRFX_DIR}/bsp/stable/mdk"
    COMPILE_DEFINITIONS NRF_APPLICATION
  )
else()
  target_sources(app PRIVATE src/main.c ${BL_MPC_DIR}/bl_mpc_hw_nrf.c)
endif()
