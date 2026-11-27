/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <stdint.h>

#include <zephyr/ztest.h>

#include <bl_mpc.h>

#if defined(CONFIG_TEST_BL_MPC_FAKE)

#include "mpc_fakes.h"

static const struct bl_mpc_region regions[] = {
	{
		.start = 0x1000U,
		.end = 0x2000U,
		.permissions = BL_MPC_PERM_RX,
	},
	{
		.start = 0x3000U,
		.end = 0x5000U,
		.permissions = BL_MPC_PERM_RW,
	},
};

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	fake_mpc_reset();
}

static void assert_mpc_unmodified(void)
{
	zassert_equal(fake_mpc_write_count_get(), 0U);
	zassert_equal(fake_mpc_disable_count_get(), 0U);
}

ZTEST(bl_mpc, test_invalid_region_list)
{
	zassert_equal(bl_mpc_protect_and_lock(NULL, 1U), -EINVAL);
	zassert_equal(bl_mpc_protect_and_lock(regions, 0U), -EINVAL);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_too_many_regions)
{
	zassert_equal(bl_mpc_protect_and_lock(regions, BL_MPC_REGION_COUNT_MAX + 1U), -ENOSPC);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_misaligned_region)
{
	struct bl_mpc_region invalid = regions[0];

	/* Misaligned start address. */
	invalid.start++;
	zassert_equal(bl_mpc_protect_and_lock(&invalid, 1U), -EINVAL);

	/* Misaligned end address. */
	invalid = regions[0];
	invalid.end++;
	zassert_equal(bl_mpc_protect_and_lock(&invalid, 1U), -EINVAL);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_invalid_region_range)
{
	struct bl_mpc_region invalid = regions[0];

	/* End address same as start address. */
	invalid.end = invalid.start;
	zassert_equal(bl_mpc_protect_and_lock(&invalid, 1U), -EINVAL);

	/* End address before start address. */
	invalid = regions[0];
	invalid.end = invalid.start - BL_MPC_GRANULARITY_BYTES;
	zassert_equal(bl_mpc_protect_and_lock(&invalid, 1U), -EINVAL);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_invalid_permissions)
{
	struct bl_mpc_region invalid = regions[0];

	/* Invalid permission bits. */
	invalid.permissions = BL_MPC_PERM_ALL | (1U << 3);
	zassert_equal(bl_mpc_protect_and_lock(&invalid, 1U), -EINVAL);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_program_and_lock)
{
	zassert_ok(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)));
	zassert_equal(fake_mpc_write_count_get(), ARRAY_SIZE(regions));

	/* Requested overrides must be enabled, locked, and match their regions. */
	for (uint8_t i = 0U; i < ARRAY_SIZE(regions); i++) {
		const struct fake_mpc_override *state = fake_mpc_override_get(i);

		zassert_true(state->enabled);
		zassert_true(state->locked);
		zassert_mem_equal(&state->region, &regions[i], sizeof(regions[i]));
	}

	/* Unassigned general overrides must be disabled and locked. */
	for (uint8_t i = ARRAY_SIZE(regions); i < BL_MPC_REGION_COUNT_MAX; i++) {
		const struct fake_mpc_override *state = fake_mpc_override_get(i);

		zassert_false(state->enabled);
		zassert_true(state->locked);
	}

	/* The access-blocking override must also be disabled and locked. */
	const struct fake_mpc_override *blocking = fake_mpc_override_get(BL_MPC_REGION_COUNT_MAX);

	zassert_false(blocking->enabled);
	zassert_true(blocking->locked);
}

ZTEST(bl_mpc, test_reject_repeat)
{
	zassert_ok(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)));

	uint32_t write_count = fake_mpc_write_count_get();
	uint32_t disable_count = fake_mpc_disable_count_get();

	/* A repeated call must be rejected without modifying MPC again. */
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
	zassert_equal(fake_mpc_write_count_get(), write_count);
	zassert_equal(fake_mpc_disable_count_get(), disable_count);
}

ZTEST(bl_mpc, test_locked_disabled_override)
{
	const struct fake_mpc_override state = {
		.locked = true,
	};

	/* A locked override must be rejected even when it is disabled. */
	fake_mpc_override_set(0U, &state);
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
	zassert_equal(fake_mpc_write_count_get(), 0U);
	zassert_equal(fake_mpc_disable_count_get(), 0U);
}

ZTEST(bl_mpc, test_enabled_override_in_each_index)
{
	const struct fake_mpc_override state = {
		.enabled = true,
	};

	/* Check all general overrides and the access-blocking override. */
	for (uint8_t i = 0U; i <= BL_MPC_REGION_COUNT_MAX; i++) {
		fake_mpc_reset();
		fake_mpc_override_set(i, &state);

		/* A conflict must be rejected before MPC is modified. */
		zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES,
			      "override %u was not rejected", i);
		zassert_equal(fake_mpc_write_count_get(), 0U, "override %u was written", i);
		zassert_equal(fake_mpc_disable_count_get(), 0U, "override %u was disabled", i);
	}
}

ZTEST(bl_mpc, test_assigned_override_readback_failure)
{
	/* A readback failure for a requested override. */
	fake_mpc_set_match_failure(0U);

	/* A readback mismatch is reported after MPC has been configured. */
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);

	/* Retrying is rejected because the overrides are already locked. */
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
}

ZTEST(bl_mpc, test_unassigned_override_readback_failure)
{
	/* A readback failure for an unrequested override. */
	fake_mpc_set_config_readback_failure(ARRAY_SIZE(regions));

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_blocking_override_readback_failure)
{
	/* A readback failure for the access-blocking override. */
	fake_mpc_set_config_readback_failure(BL_MPC_REGION_COUNT_MAX);

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST_SUITE(bl_mpc, NULL, NULL, before, NULL, NULL);

#elif defined(CONFIG_TEST_BL_MPC_LOCKED_CONFLICT)

#include <hal/nrf_mpc.h>

ZTEST(bl_mpc, test_locked_conflict)
{
	static const struct bl_mpc_region requested = {
		.start = 0x20000000U,
		.end = 0x20001000U,
		.permissions = BL_MPC_PERM_RW,
	};
	nrf_mpc_override_config_t config = {
		.lock = true,
		.enable = true,
	};

	nrf_mpc_override_startaddr_set(NRF_MPC00, 0U, requested.start);
	nrf_mpc_override_endaddr_set(NRF_MPC00, 0U, requested.end);
	nrf_mpc_override_perm_set(NRF_MPC00, 0U, NRF_MPC_PERM_READ_MASK);
	nrf_mpc_override_config_set(NRF_MPC00, 0U, &config);

	zassert_equal(bl_mpc_protect_and_lock(&requested, 1U), -EACCES);
}

ZTEST_SUITE(bl_mpc, NULL, NULL, NULL, NULL, NULL);

#else

static uint8_t protected_page[BL_MPC_GRANULARITY_BYTES] __aligned(BL_MPC_GRANULARITY_BYTES);
static uint32_t expected_faults;
static uint32_t actual_faults;

void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(reason);
	ARG_UNUSED(esf);
	actual_faults++;
}

ZTEST(bl_mpc, test_protect_verify_and_fault)
{
	const struct bl_mpc_region region = {
		.start = (uint32_t)(uintptr_t)protected_page,
		.end = (uint32_t)(uintptr_t)(protected_page + sizeof(protected_page)),
		.permissions = BL_MPC_PERM_R,
	};
	volatile uint8_t *protected_byte = protected_page;

	protected_page[0] = 0U;

	zassert_ok(bl_mpc_protect_and_lock(&region, 1U));

	expected_faults++;
	*protected_byte = 1U;
	zassert_equal(actual_faults, expected_faults);
}

ZTEST_SUITE(bl_mpc, NULL, NULL, NULL, NULL, NULL);

#endif
