/* Minimal API surface for compiling the production RX watchdog on the host. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef uint64_t u64;
typedef int atomic_t;
#define AIROHA_XGPON_O5 5
#define AIROHA_XGPON_INT_ENABLE 0
#define AIROHA_XGPON_INT_FIFO_ERROR 1
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define lockdep_assert_held(lock) ((void)(lock))
#define dev_warn(dev, ...) ((void)(dev))

struct airoha_pon_datapath_stats {
	u64 rx_packets_delivered;
	u64 tx_packets_submitted;
};

struct airoha_xpon {
	int state_lock, pon_netdev, dev, onu_state;
	bool rx_active, mac_initialized, xgpon_irq_enabled;
	bool rx_mbi_overrun_storm;
	unsigned int rx_mbi_overrun_streak;
	unsigned long rx_mbi_overrun_masked;
	atomic_t rx_stall_pending;
	bool rx_stall_armed, rx_stall_sampled, rx_stall_overrun;
	unsigned long rx_stall_since, rx_stall_backoff_until;
	unsigned int rx_stall_restarts;
	u64 rx_stall_rx_base, rx_stall_tx_base;
	struct {
		unsigned int rx_mbi_header_overrun_irq_count;
		unsigned int rx_mbi_payload_overrun_irq_count;
	} stats;
};

static unsigned long jiffies;
static struct airoha_pon_datapath_stats host_stats;
static int stats_error;
static unsigned int irq_restores;

static int atomic_xchg(atomic_t *value, int replacement)
{
	int old = *value;
	*value = replacement;
	return old;
}

static int airoha_eth_pon_get_datapath_stats(
	int netdev, struct airoha_pon_datapath_stats *stats)
{
	(void)netdev;
	*stats = host_stats;
	return stats_error;
}

static void airoha_xgpon_update_bits(struct airoha_xpon *xpon,
				    int reg, int mask, int value)
{
	(void)xpon;
	(void)reg;
	assert(mask == AIROHA_XGPON_INT_FIFO_ERROR);
	assert(value == AIROHA_XGPON_INT_FIFO_ERROR);
	irq_restores++;
}
