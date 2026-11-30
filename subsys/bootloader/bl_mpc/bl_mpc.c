/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdbool.h>
#include <stdint.h>
#include <bl_mpc.h>

#include "bl_mpc_hw.h"

#define BL_MPC_BLOCKING_OVERRIDE_INDEX BL_MPC_REGION_COUNT_MAX

static inline bool is_boundary_aligned(uint32_t address)
{
	return (address % BL_MPC_GRANULARITY_BYTES) == 0U;
}

/**
 * @brief Validate the requested region list.
 *
 * Checks the region count, boundary alignment, range ordering, and permission
 * bits without accessing MPC.
 */
static int validate_requested_regions(const struct bl_mpc_region *regions, size_t region_count)
{
	if (regions == NULL || region_count == 0U) {
		return -EINVAL;
	}

	if (region_count > BL_MPC_REGION_COUNT_MAX) {
		return -ENOSPC;
	}

	for (size_t i = 0; i < region_count; i++) {
		if (!is_boundary_aligned(regions[i].start) ||
		    !is_boundary_aligned(regions[i].end) || regions[i].end <= regions[i].start ||
		    (regions[i].permissions & ~BL_MPC_PERM_ALL) != 0U) {
			return -EINVAL;
		}
	}

	return 0;
}

static bool override_is_configured(uint8_t index)
{
	bool enabled;
	bool locked;

	bl_mpc_hw_override_config_get(index, &enabled, &locked);

	return enabled || locked;
}

static bool override_is_locked_disabled(uint8_t index)
{
	bool enabled;
	bool locked;

	bl_mpc_hw_override_config_get(index, &enabled, &locked);

	return locked && !enabled;
}

/**
 * @brief Check whether the access-blocking override is locked enabled and grants no access.
 *
 * Memory-reduced SoC variants may configure it this way before the CPU starts.
 */
static bool blocking_override_is_preset(void)
{
	bool enabled;
	bool locked;

	bl_mpc_hw_override_config_get(BL_MPC_BLOCKING_OVERRIDE_INDEX, &enabled, &locked);

	return enabled && locked &&
	       !bl_mpc_hw_override_grants_access(BL_MPC_BLOCKING_OVERRIDE_INDEX);
}

/**
 * @brief Check whether any software-configurable override is enabled or locked.
 *
 * A preset access-blocking override is not treated as configured.
 */
static bool any_override_configured(void)
{
	for (uint8_t i = 0U; i < BL_MPC_REGION_COUNT_MAX; i++) {
		if (override_is_configured(i)) {
			return true;
		}
	}

	return override_is_configured(BL_MPC_BLOCKING_OVERRIDE_INDEX) &&
	       !blocking_override_is_preset();
}

/**
 * @brief Verify that all software-configurable overrides match the target state.
 *
 * Assigned overrides must be enabled, locked, and match their requested regions.
 * Unassigned overrides must be locked disabled. The access-blocking override must
 * be locked disabled or preset.
 */
static int verify_target_state(const struct bl_mpc_region *regions, uint8_t region_count)
{
	for (uint8_t i = 0U; i < region_count; i++) {
		bool enabled;
		bool locked;

		bl_mpc_hw_override_config_get(i, &enabled, &locked);
		if (!locked || !enabled || !bl_mpc_hw_override_matches(i, &regions[i])) {
			return -EIO;
		}
	}

	for (uint8_t i = region_count; i < BL_MPC_REGION_COUNT_MAX; i++) {
		if (!override_is_locked_disabled(i)) {
			return -EIO;
		}
	}

	if (!override_is_locked_disabled(BL_MPC_BLOCKING_OVERRIDE_INDEX) &&
	    !blocking_override_is_preset()) {
		return -EIO;
	}

	return 0;
}

int bl_mpc_protect_and_lock(const struct bl_mpc_region *regions, size_t region_count)
{
	int err = 0;
	uint8_t requested_count;

	err = validate_requested_regions(regions, region_count);
	if (err != 0) {
		return err;
	}

	requested_count = (uint8_t)region_count;

	if (any_override_configured()) {
		return -EACCES;
	}

	/* Program the requested overrides. */
	for (uint8_t i = 0U; i < requested_count; i++) {
		bl_mpc_hw_override_write(i, &regions[i]);
	}

	/* Disable the unassigned overrides. */
	for (uint8_t i = requested_count; i < BL_MPC_REGION_COUNT_MAX; i++) {
		bl_mpc_hw_override_lock_disabled(i);
	}

	/* Disable the access-blocking override unless it is preset. */
	if (!blocking_override_is_preset()) {
		bl_mpc_hw_override_lock_disabled(BL_MPC_BLOCKING_OVERRIDE_INDEX);
	}

	bl_mpc_hw_data_sync();
	bl_mpc_hw_instruction_sync();

	return verify_target_state(regions, requested_count);
}
