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

#include <zephyr/fff.h>

#include "bl_mpc_hw.h"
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

ZTEST(bl_mpc, test_invalid_region_after_valid)
{
	struct bl_mpc_region list[] = {regions[0], regions[1]};

	/* Every region must be validated before MPC is modified. */
	list[1].end++;
	zassert_equal(bl_mpc_protect_and_lock(list, ARRAY_SIZE(list)), -EINVAL);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_no_permissions)
{
	struct bl_mpc_region region = regions[0];

	/* A region without permissions is valid and denies read, write, and execute access. */
	region.permissions = 0U;
	zassert_ok(bl_mpc_protect_and_lock(&region, 1U));
	zassert_equal(fake_mpc_override_get(0U)->region.permissions, 0U);
}

ZTEST(bl_mpc, test_max_regions)
{
	struct bl_mpc_region list[BL_MPC_REGION_COUNT_MAX];

	for (uint8_t i = 0U; i < ARRAY_SIZE(list); i++) {
		list[i].start = (2U * i + 1U) * BL_MPC_GRANULARITY_BYTES;
		list[i].end = list[i].start + BL_MPC_GRANULARITY_BYTES;
		list[i].permissions = BL_MPC_PERM_RX;
	}

	/* All general overrides are assigned, so only the access-blocking override is disabled. */
	zassert_ok(bl_mpc_protect_and_lock(list, ARRAY_SIZE(list)));
	zassert_equal(fake_mpc_write_count_get(), BL_MPC_REGION_COUNT_MAX);
	zassert_equal(fake_mpc_disable_count_get(), 1U);
	zassert_false(fake_mpc_override_get(BL_MPC_REGION_COUNT_MAX)->enabled);
	zassert_true(fake_mpc_override_get(BL_MPC_REGION_COUNT_MAX)->locked);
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

ZTEST(bl_mpc, test_barrier_order)
{
	int data_sync = -1;
	int instruction_sync = -1;

	zassert_ok(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)));
	zassert_true(fff.call_history_idx < FFF_CALL_HISTORY_LEN, "call history overflow");

	/* MPC writes must complete before the barriers, and readback must follow them. */
	for (int i = 0; i < (int)fff.call_history_idx; i++) {
		fff_function_t call = fff.call_history[i];

		if (call == (fff_function_t)bl_mpc_hw_data_sync) {
			zassert_equal(data_sync, -1, "data barrier issued twice");
			data_sync = i;
		} else if (call == (fff_function_t)bl_mpc_hw_instruction_sync) {
			zassert_equal(instruction_sync, -1, "instruction barrier issued twice");
			instruction_sync = i;
		} else if (call == (fff_function_t)bl_mpc_hw_override_write ||
			   call == (fff_function_t)bl_mpc_hw_override_lock_disabled) {
			zassert_equal(data_sync, -1, "MPC written after the data barrier");
		} else if (call == (fff_function_t)bl_mpc_hw_override_matches) {
			zassert_true(instruction_sync >= 0, "readback before instruction barrier");
		}
	}

	zassert_true(data_sync >= 0, "data barrier not issued");
	zassert_true(instruction_sync > data_sync, "instruction barrier not after data barrier");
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

ZTEST(bl_mpc, test_assigned_override_mismatch)
{
	/* A readback failure for a requested override. */
	fake_mpc_set_match_failure(0U);

	/* A readback mismatch is reported after MPC has been configured. */
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);

	/* Retrying is rejected because the overrides are already locked. */
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
}

ZTEST(bl_mpc, test_assigned_override_lock_readback_failure)
{
	/* A requested override reads back as unlocked. */
	fake_mpc_set_lock_readback_failure(0U);

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_assigned_override_enable_readback_failure)
{
	/* A requested override reads back as disabled. */
	fake_mpc_set_enable_readback_failure(0U);

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_unassigned_override_lock_readback_failure)
{
	/* An unrequested override reads back as unlocked. */
	fake_mpc_set_lock_readback_failure(ARRAY_SIZE(regions));

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_unassigned_override_enable_readback_failure)
{
	/* An unrequested override reads back as enabled. */
	fake_mpc_set_enable_readback_failure(ARRAY_SIZE(regions));

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_blocking_override_lock_readback_failure)
{
	/* The access-blocking override reads back as unlocked. */
	fake_mpc_set_lock_readback_failure(BL_MPC_REGION_COUNT_MAX);

	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EIO);
}

ZTEST(bl_mpc, test_preset_blocking_override)
{
	const struct fake_mpc_override preset = {
		.enabled = true,
		.locked = true,
	};
	const struct fake_mpc_override *blocking;

	/* A preset access-blocking override that grants no access is left unchanged. */
	fake_mpc_override_set(BL_MPC_REGION_COUNT_MAX, &preset);
	zassert_ok(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)));
	zassert_equal(fake_mpc_write_count_get(), ARRAY_SIZE(regions));
	zassert_equal(fake_mpc_disable_count_get(), BL_MPC_REGION_COUNT_MAX - ARRAY_SIZE(regions));

	blocking = fake_mpc_override_get(BL_MPC_REGION_COUNT_MAX);
	zassert_true(blocking->enabled);
	zassert_true(blocking->locked);
}

ZTEST(bl_mpc, test_preset_blocking_override_granting_access)
{
	const struct fake_mpc_override preset = {
		.enabled = true,
		.locked = true,
		.grants_access = true,
	};

	/* A locked access-blocking override that grants access must be rejected. */
	fake_mpc_override_set(BL_MPC_REGION_COUNT_MAX, &preset);
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
	assert_mpc_unmodified();
}

ZTEST(bl_mpc, test_locked_disabled_blocking_override)
{
	const struct fake_mpc_override state = {
		.locked = true,
	};

	/* A locked disabled access-blocking override indicates a previous call. */
	fake_mpc_override_set(BL_MPC_REGION_COUNT_MAX, &state);
	zassert_equal(bl_mpc_protect_and_lock(regions, ARRAY_SIZE(regions)), -EACCES);
	assert_mpc_unmodified();
}

ZTEST_SUITE(bl_mpc, NULL, NULL, before, NULL, NULL);

#elif defined(CONFIG_TEST_BL_MPC_LOCKED_CONFLICT)

#include <hal/nrf_mpc.h>

#define HW_PERM_ALL                                                                                \
	(NRF_MPC_PERM_READ_MASK | NRF_MPC_PERM_WRITE_MASK | NRF_MPC_PERM_EXECUTE_MASK |            \
	 NRF_MPC_PERM_SECURE_MASK)

static uint8_t conflict_page[BL_MPC_GRANULARITY_BYTES] __aligned(BL_MPC_GRANULARITY_BYTES);

ZTEST(bl_mpc, test_locked_conflict)
{
	const struct bl_mpc_region requested = {
		.start = (uint32_t)(uintptr_t)conflict_page,
		.end = (uint32_t)(uintptr_t)(conflict_page + sizeof(conflict_page)),
		.permissions = BL_MPC_PERM_RW,
	};
	const nrf_mpc_override_config_t config = {
		.lock = true,
		.enable = true,
	};
	nrf_mpc_override_config_t unassigned;

	/* Overlapping overrides only add access rights, so a Secure RWX override is harmless. */
	nrf_mpc_override_startaddr_set(NRF_MPC00, 0U, requested.start);
	nrf_mpc_override_endaddr_set(NRF_MPC00, 0U, requested.end);
	nrf_mpc_override_perm_set(NRF_MPC00, 0U, HW_PERM_ALL);
	nrf_mpc_override_permmask_set(NRF_MPC00, 0U, HW_PERM_ALL);
	nrf_mpc_override_config_set(NRF_MPC00, 0U, &config);

	zassert_equal(bl_mpc_protect_and_lock(&requested, 1U), -EACCES);

	/* The rejected call must not have modified MPC00. */
	zassert_equal(nrf_mpc_override_startaddr_get(NRF_MPC00, 0U), requested.start);
	zassert_equal(nrf_mpc_override_endaddr_get(NRF_MPC00, 0U), requested.end);
	zassert_equal(nrf_mpc_override_perm_get(NRF_MPC00, 0U), HW_PERM_ALL);

	unassigned = nrf_mpc_override_config_get(NRF_MPC00, 1U);
	zassert_false(unassigned.enable);
	zassert_false(unassigned.lock);
}

ZTEST_SUITE(bl_mpc, NULL, NULL, NULL, NULL, NULL);

#elif defined(CONFIG_TEST_BL_MPC_PRESET_BLOCKING)

#include <hal/nrf_mpc.h>

#define BLOCKING_OVERRIDE_INDEX BL_MPC_REGION_COUNT_MAX
#define HW_PERM_ALL                                                                                \
	(NRF_MPC_PERM_READ_MASK | NRF_MPC_PERM_WRITE_MASK | NRF_MPC_PERM_EXECUTE_MASK |            \
	 NRF_MPC_PERM_SECURE_MASK)

static uint8_t preset_page[BL_MPC_GRANULARITY_BYTES] __aligned(BL_MPC_GRANULARITY_BYTES);
static uint8_t requested_page[BL_MPC_GRANULARITY_BYTES] __aligned(BL_MPC_GRANULARITY_BYTES);

ZTEST(bl_mpc, test_preset_blocking_override)
{
	const struct bl_mpc_region requested = {
		.start = (uint32_t)(uintptr_t)requested_page,
		.end = (uint32_t)(uintptr_t)(requested_page + sizeof(requested_page)),
		.permissions = BL_MPC_PERM_RW,
	};
	const nrf_mpc_override_config_t config = {
		.lock = true,
		.enable = true,
	};
	nrf_mpc_override_config_t blocking;

	/* PERM bits outside PERMMASK are not applied, so this override grants no access. */
	nrf_mpc_override_startaddr_set(NRF_MPC00, BLOCKING_OVERRIDE_INDEX,
				       (uint32_t)(uintptr_t)preset_page);
	nrf_mpc_override_endaddr_set(NRF_MPC00, BLOCKING_OVERRIDE_INDEX,
				     (uint32_t)(uintptr_t)(preset_page + sizeof(preset_page)));
	nrf_mpc_override_perm_set(NRF_MPC00, BLOCKING_OVERRIDE_INDEX, HW_PERM_ALL);
	nrf_mpc_override_permmask_set(NRF_MPC00, BLOCKING_OVERRIDE_INDEX, 0U);
	nrf_mpc_override_config_set(NRF_MPC00, BLOCKING_OVERRIDE_INDEX, &config);

	zassert_ok(bl_mpc_protect_and_lock(&requested, 1U));

	blocking = nrf_mpc_override_config_get(NRF_MPC00, BLOCKING_OVERRIDE_INDEX);
	zassert_true(blocking.enable);
	zassert_true(blocking.lock);
	zassert_equal(nrf_mpc_override_perm_get(NRF_MPC00, BLOCKING_OVERRIDE_INDEX), HW_PERM_ALL);
	zassert_equal(nrf_mpc_override_permmask_get(NRF_MPC00, BLOCKING_OVERRIDE_INDEX), 0U);
}

ZTEST_SUITE(bl_mpc, NULL, NULL, NULL, NULL, NULL);

#else

#include <zephyr/ztest_error_hook.h>
#include <hal/nrf_mpc.h>

#define FAULT_THREAD_STACK_SIZE 1024

static uint8_t protected_page[BL_MPC_GRANULARITY_BYTES] __aligned(BL_MPC_GRANULARITY_BYTES);
static K_THREAD_STACK_DEFINE(fault_thread_stack, FAULT_THREAD_STACK_SIZE);
static struct k_thread fault_thread;

static volatile uint32_t fault_count;
static volatile unsigned int fault_reason;
static volatile bool fault_memaccerr;
static volatile uint32_t fault_address;

void ztest_post_fatal_error_hook(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(esf);

	fault_count++;
	fault_reason = reason;
	fault_memaccerr = nrf_mpc_event_check(NRF_MPC00, NRF_MPC_EVENT_MEMACCERR);
	fault_address = nrf_mpc_memaccerr_address_get(NRF_MPC00);
}

static void write_protected_page(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	volatile uint8_t *protected_byte = protected_page;

	ztest_set_fault_valid(true);
	*protected_byte = 1U;
	/* A buffered write faults imprecisely and must be taken while the fault is still valid. */
	__DSB();
	ztest_set_fault_valid(false);
}

ZTEST(bl_mpc, test_protect_verify_and_fault)
{
	const struct bl_mpc_region region = {
		.start = (uint32_t)(uintptr_t)protected_page,
		.end = (uint32_t)(uintptr_t)(protected_page + sizeof(protected_page)),
		.permissions = BL_MPC_PERM_R,
	};

	zassert_ok(bl_mpc_protect_and_lock(&region, 1U));
	nrf_mpc_event_clear(NRF_MPC00, NRF_MPC_EVENT_MEMACCERR);

	/* The kernel aborts the faulting thread, so the write runs outside the test thread. */
	k_thread_create(&fault_thread, fault_thread_stack,
			K_THREAD_STACK_SIZEOF(fault_thread_stack), write_protected_page, NULL, NULL,
			NULL, k_thread_priority_get(k_current_get()), 0, K_NO_WAIT);
	zassert_ok(k_thread_join(&fault_thread, K_FOREVER));

	zassert_equal(fault_count, 1U, "write to a read-only region did not fault");
	zassert_equal(fault_reason, K_ERR_CPU_EXCEPTION);
	zassert_true(fault_memaccerr, "MPC did not report the access error");
	zassert_between_inclusive(fault_address, region.start, region.end - 1U);
	zassert_equal(protected_page[0], 0U, "write reached the read-only region");
}

ZTEST_SUITE(bl_mpc, NULL, NULL, NULL, NULL, NULL);

#endif
