/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <hal/nrf_mpc.h>

#include "bl_mpc_hw.h"

#define HW_PERM_ACCESS_MASK                                                                        \
	(NRF_MPC_PERM_READ_MASK | NRF_MPC_PERM_WRITE_MASK | NRF_MPC_PERM_EXECUTE_MASK)

#define HW_PERMMASK_ALL (HW_PERM_ACCESS_MASK | NRF_MPC_PERM_SECURE_MASK)

#define MPC_INSTANCE (NRF_MPC00)

static uint32_t permissions_to_hw(uint32_t permissions)
{
	uint32_t hw_permissions = NRF_MPC_PERM_SECURE_MASK;

	if ((permissions & BL_MPC_PERM_READ) != 0U) {
		hw_permissions |= NRF_MPC_PERM_READ_MASK;
	}

	if ((permissions & BL_MPC_PERM_WRITE) != 0U) {
		hw_permissions |= NRF_MPC_PERM_WRITE_MASK;
	}

	if ((permissions & BL_MPC_PERM_EXECUTE) != 0U) {
		hw_permissions |= NRF_MPC_PERM_EXECUTE_MASK;
	}

	return hw_permissions;
}

void bl_mpc_hw_override_config_get(uint8_t index, bool *enabled, bool *locked)
{
	nrf_mpc_override_config_t config = nrf_mpc_override_config_get(MPC_INSTANCE, index);

	*enabled = config.enable;
	*locked = config.lock;
}

bool bl_mpc_hw_override_matches(uint8_t index, const struct bl_mpc_region *region)
{
	bool matches = nrf_mpc_override_startaddr_get(MPC_INSTANCE, index) == region->start &&
		       nrf_mpc_override_endaddr_get(MPC_INSTANCE, index) == region->end &&
		       nrf_mpc_override_perm_get(MPC_INSTANCE, index) ==
			       permissions_to_hw(region->permissions) &&
		       nrf_mpc_override_permmask_get(MPC_INSTANCE, index) == HW_PERMMASK_ALL;

#if NRF_MPC_HAS_OVERRIDE_OWNERID
	matches = matches && nrf_mpc_override_ownerid_get(MPC_INSTANCE, index) == NRF_OWNER_NONE;
#endif

	return matches;
}

bool bl_mpc_hw_override_grants_access(uint8_t index)
{
	return (nrf_mpc_override_perm_get(MPC_INSTANCE, index) &
		nrf_mpc_override_permmask_get(MPC_INSTANCE, index) & HW_PERM_ACCESS_MASK) != 0U;
}

void bl_mpc_hw_override_write(uint8_t index, const struct bl_mpc_region *region)
{
	nrf_mpc_override_config_t config = {
		.lock = true,
		.enable = true,
	};

	nrf_mpc_override_startaddr_set(MPC_INSTANCE, index, region->start);
	nrf_mpc_override_endaddr_set(MPC_INSTANCE, index, region->end);
	nrf_mpc_override_perm_set(MPC_INSTANCE, index, permissions_to_hw(region->permissions));
	nrf_mpc_override_permmask_set(MPC_INSTANCE, index, HW_PERMMASK_ALL);
#if NRF_MPC_HAS_OVERRIDE_OWNERID
	nrf_mpc_override_ownerid_set(MPC_INSTANCE, index, NRF_OWNER_NONE);
#endif
	nrf_mpc_override_config_set(MPC_INSTANCE, index, &config);
}

void bl_mpc_hw_override_lock_disabled(uint8_t index)
{
	nrf_mpc_override_config_t config = {
		.lock = true,
		.enable = false,
	};

	nrf_mpc_override_config_set(MPC_INSTANCE, index, &config);
}

void bl_mpc_hw_data_sync(void)
{
	__DSB();
}

void bl_mpc_hw_instruction_sync(void)
{
	__ISB();
}
