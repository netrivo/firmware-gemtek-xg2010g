static struct airoha_xpon fresh_epoch(void)
{
	jiffies = 100;
	host_stats = (struct airoha_pon_datapath_stats){100, 200};
	stats_error = 0;
	irq_restores = 0;
	return (struct airoha_xpon){
		.onu_state = AIROHA_XGPON_O5,
		.rx_active = true,
		.mac_initialized = true,
		.xgpon_irq_enabled = true,
	};
}

int main(void)
{
	struct airoha_xpon xpon = fresh_epoch();
	unsigned long started = jiffies;
	unsigned int i;
	bool reset = false;

	/* Continuous IRQs must not slide the deadline, even when TX also stops. */
	for (i = 0; i <= 31; i++) {
		jiffies = started + i * 1000;
		xpon.rx_stall_pending = 1;
		reset = airoha_xpon_xgpon_rx_stall(&xpon);
		if (reset)
			break;
	}
	assert(reset && i == 31 && xpon.rx_stall_restarts == 1);
	puts("PASS: repeated overrun IRQs recover after 30 seconds, with idle TX");

	/* A single overrun must also recover once the masked IRQ goes quiet. */
	xpon = fresh_epoch();
	xpon.rx_stall_pending = 1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 31000;
	assert(airoha_xpon_xgpon_rx_stall(&xpon));
	puts("PASS: one overrun is sufficient to detect a persistent RX stall");

	/* Real RX progress cancels an armed watchdog, including at the deadline. */
	xpon = fresh_epoch();
	xpon.rx_stall_pending = 1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 31000;
	host_stats.rx_packets_delivered++;
	xpon.rx_stall_pending = 1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	assert(!xpon.rx_stall_armed);
	puts("PASS: receive progress cancels recovery despite another overrun IRQ");

	xpon = fresh_epoch();
	jiffies += 60000;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	assert(!xpon.rx_stall_armed);
	puts("PASS: a healthy idle bridge without overruns is never armed");

	/* A failed stats read cannot count as 30 seconds of observed silence. */
	xpon = fresh_epoch();
	xpon.rx_stall_pending = 1;
	stats_error = -1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 60000;
	stats_error = 0;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 1000;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 30000;
	assert(airoha_xpon_xgpon_rx_stall(&xpon));
	puts("PASS: the deadline starts with the first valid RX statistics sample");

	xpon = fresh_epoch();
	xpon.rx_stall_pending = 1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	xpon.onu_state = 4;
	jiffies += 31000;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	assert(!xpon.rx_stall_armed);
	puts("PASS: leaving O5 cancels RX recovery");

	xpon = fresh_epoch();
	xpon.rx_stall_restarts = AIROHA_XPON_RX_STALL_MAX_RESTARTS - 1;
	xpon.rx_stall_pending = 1;
	xpon.rx_mbi_overrun_storm = true;
	xpon.rx_mbi_overrun_masked = jiffies;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 31000;
	assert(airoha_xpon_xgpon_rx_stall(&xpon));
	assert(irq_restores == 1);
	assert(xpon.rx_stall_restarts == 0);
	assert(time_after(xpon.rx_stall_backoff_until, jiffies));
	xpon.rx_stall_pending = 1;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	jiffies += 31000;
	assert(!airoha_xpon_xgpon_rx_stall(&xpon));
	puts("PASS: IRQ restore and restart budget/backoff remain effective");
	return 0;
}
