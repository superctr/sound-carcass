/* C11's atomics under the names the C used, from <atomic>.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HOST_ATOMIC_H
#define HOST_ATOMIC_H

#include <atomic>

#define SCEMU_ATOMIC(T) std::atomic<T>

namespace scemu::host
{
using std::atomic_bool;
using std::atomic_int;
using std::atomic_size_t;
using std::atomic_uintptr_t;
using std::atomic_uint_fast64_t;
using std::atomic_flag;
using std::atomic_load;
using std::atomic_load_explicit;
using std::atomic_store;
using std::atomic_store_explicit;
using std::atomic_exchange;
using std::atomic_compare_exchange_weak;
using std::atomic_fetch_add;
using std::atomic_fetch_add_explicit;
using std::atomic_fetch_sub;
using std::atomic_flag_test_and_set_explicit;
using std::atomic_flag_clear_explicit;
using std::memory_order_relaxed;
using std::memory_order_acquire;
using std::memory_order_release;
}

#endif
