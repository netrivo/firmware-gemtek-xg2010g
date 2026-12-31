// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha AN7581/AN7583 xPON IGMP/MLD snooping driver.
 *
 * Ported from vendor SDK xpon_igmp_core.c; hardware offload uses the
 * AN7581 PPE multicast flow API (airoha_ppe_mc_update) instead of the
 * SDK's MTK HNAT foe + RTL8372n DAL layer.
 */

#ifndef _AIROHA_XPON_IGMP_H_
#define _AIROHA_XPON_IGMP_H_

#include <linux/types.h>
#include <linux/list.h>
#include <linux/netfilter.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/netdevice.h>
#include <linux/workqueue.h>

struct airoha_xpon;
struct genl_info;

/* ---- Constants (from SDK xpon_igmp_core.h) ---- */

#define AIROHA_XPON_IGMP_MAX_PORTS	4
#define AIROHA_XPON_IGMP_MAX_MVLAN	16
#define AIROHA_XPON_IGMP_MAX_VLAN_PER_PORT 8
#define AIROHA_XPON_IGMP_MAX_FWD_ENTRIES	128
#define AIROHA_XPON_IGMP_MAX_WHITELIST	32

/* Protocol masks for per-port IGMP version control */
#define IGMP_MASK_V1	BIT(0)
#define IGMP_MASK_V2	BIT(1)
#define IGMP_MASK_V3	BIT(2)
#define MLD_MASK_V1	BIT(4)
#define MLD_MASK_V2	BIT(5)

#define IGMP_MODE_INCLUDE	0x100
#define IGMP_MODE_EXCLUDE	0x200

/* IGMP message types (RFC 3376) */
#define IGMP_HOST_MEMBERSHIP_QUERY	0x11
#define IGMP_V1_MEMBERSHIP_REPORT	0x12
#define IGMP_V2_MEMBERSHIP_REPORT	0x16
#define IGMP_V3_MEMBERSHIP_REPORT	0x22
#define IGMP_LEAVE_GROUP		0x17

/* MLD message types (RFC 3810, ICMPv6) */
#define MLD_QUERY			130
#define MLD_V1_REPORT			131
#define MLD_V2_REPORT			143
#define MLD_DONE				132

/* IGMPv3 record types */
#define IGMPV3_MODE_IS_INCLUDE		1
#define IGMPV3_MODE_IS_EXCLUDE		2
#define IGMPV3_CHANGE_TO_INCLUDE	3
#define IGMPV3_CHANGE_TO_EXCLUDE	4
#define IGMPV3_ALLOW_NEW_SOURCES	5
#define IGMPV3_BLOCK_OLD_SOURCES	6

/* Direction */
enum airoha_xpon_igmp_dir {
	XPON_IGMP_DIR_DOWNSTREAM = 0,
	XPON_IGMP_DIR_UPSTREAM,
};

/* Forwarding table entry (ported from SDK xPON_FwdEntry_t) */
struct airoha_xpon_igmp_fwd {
	struct list_head	list;
	struct rcu_head		rcu;

	u8	proto;		/* 4 = IPv4/IGMP, 6 = IPv6/MLD */
	u8	igmp_ver;	/* 1, 2, 3 for IGMP; 1, 2 for MLD */
	int	mode;		/* INCLUDE / EXCLUDE (IGMPv3 only), 0x100/0x200 */
	u8	port;		/* UNI port index */
	u16	vid;		/* VLAN ID */
	u8	grp_addr[16];	/* multicast group address */
	u8	src_addr[16];	/* source address (SSM / IGMPv3) */
	u8	client_addr[16];/* client address (leave timer) */

	unsigned long		expires;
	bool			leaving;
	bool			static_entry;
};

/* Whitelist entry (ported from SDK xPON_WhiteList_Entry_List_t) */
struct airoha_xpon_igmp_wl {
	struct list_head	list;

	u8	proto;		/* 4 or 6 */
	u8	port;		/* UNI port index */
	u16	vid;		/* VLAN ID (0 = any) */
	u8	grp_start[16];	/* group range start */
	u8	grp_end[16];	/* group range end */
	u8	src_addr[16];	/* source address (0 = any) */
	bool	dynamic;	/* dynamic (preview) vs static */
	/* Preview config */
	u16	preview_time;	/* preview duration in seconds */
	u16	preview_repeat;	/* max preview repeats */
	u16	preview_count;	/* remaining previews */
	struct timer_list	preview_timer;
};

/* Per-port configuration (ported from SDK xPON_PortConf_t) */
struct airoha_xpon_igmp_port_conf {
	u8	proto_mask;	/* allowed protocol versions */
	bool	fast_leave;
	u8	robust_var;
	u16	query_interval;	/* seconds */
	u16	query_max_resp;	/* seconds (coded as 1/10) */
	u16	last_mem_interval; /* seconds */
	u32	max_rate;	/* max multicast rate (kbps) */
	u16	max_group;	/* max concurrent groups */
	u32	max_bw;		/* max multicast bandwidth */
	bool	bw_enforce;

	/* VLAN manipulation */
	u16	up_vlan_tci;
	u8	up_vlan_mode;	/* 0=transparent, 1=tag, 2=strip */
	u16	down_vlan_tci;
	u8	down_vlan_mode;
	u8	tag_strip;

	/* Whitelists */
	struct list_head	dyn_wl;
	struct list_head	sta_wl;

	/* Port VLAN mapping */
	u8	vlan_num;
	u16	vlan_id[AIROHA_XPON_IGMP_MAX_VLAN_PER_PORT];
	u16	vlan_trans[AIROHA_XPON_IGMP_MAX_VLAN_PER_PORT];

	/* PMC counters (G.988 9.3.29) */
	u32	curr_mcast_bw;
	u32	join_msg_cnt;
	u32	bw_exceeded_cnt;
	u32	subscriber_cnt;
};

/* MVLAN entry */
struct airoha_xpon_igmp_mvlan {
	bool	valid;
	u16	mvlan_id;
	u8	port_mask;	/* bitmap of bound ports */
};

/*
 * MVLAN filter verdict, returned by igmp_mvlan_verdict().  The tri-state is
 * what lets the caller account an explicit deny separately from the
 * "empty table" fail-open pass, which is otherwise indistinguishable from an
 * ordinary allow when only a bool is returned.
 */
enum airoha_xpon_igmp_mvlan_verdict {
	XPON_MVLAN_ALLOW = 0,		/* vid listed in a non-empty table */
	XPON_MVLAN_ALLOW_NOFILTER,	/* mvlan off, or table empty (fail-open) */
	XPON_MVLAN_ALLOW_LINKLOCAL,	/* 224.0.0.0/24 protocol exemption */
	XPON_MVLAN_DENY,		/* vid not listed in a non-empty table */
};

/* IGMP snooping module state */
struct airoha_xpon_igmp {
	struct airoha_xpon	*xpon;
	struct net_device	*pon_netdev;

	/* Global flags (SDK igmp_conf.flag) */
	bool	enabled;
	bool	snooping;
	bool	mld_snooping;
	bool	mvlan_enabled;
	bool	fast_leave;
	bool	igmpv1_discard;
	u8	debug_level;

	/*
	 * MVLAN strict mode.  Default false keeps the historical fail-open
	 * semantics ("empty table = no filter").  Setting it true flips the
	 * empty-table case to deny-all, which is what a production IPTV
	 * deployment wants but which would brick multicast on an upgrade if
	 * the control plane happened to start after the first join.
	 */
	bool	mvlan_strict;
	/*
	 * Accept vid 0 (untagged) as a filterable value.  On this platform
	 * vid 0 is not an error: a fully-routed ONU with an IGMP proxy hands
	 * multicast to the LAN untagged, and igmp_parse_vlan() reports 0 for
	 * it.  Rejecting 0 would make that topology impossible to whitelist,
	 * so the default is to accept it.
	 */
	bool	mvlan_allow_untagged;

	/* MVLAN accounting (atomic: written from the RX softirq path) */
	atomic64_t	mvlan_allow_cnt;
	atomic64_t	mvlan_deny_cnt;
	atomic64_t	mvlan_ll_exempt_cnt;
	atomic64_t	mvlan_commit_cnt;

	/* Forwarding table */
	struct list_head	fwd_table;
	spinlock_t		fwd_lock;	/* protects fwd_table */
	u32			fwd_count;

	/* Per-port config */
	struct airoha_xpon_igmp_port_conf
				ports[AIROHA_XPON_IGMP_MAX_PORTS];

	/* MVLAN */
	struct airoha_xpon_igmp_mvlan
				mvlan[AIROHA_XPON_IGMP_MAX_MVLAN];

	/* Netfilter hook */
	struct nf_hook_ops	nf_hook;

	/* Work queue for deferred hardware updates */
	struct work_struct	hw_update_work;
	bool			hw_update_pending;

	/* Aging timer for table sweep */
	struct timer_list	age_timer;
};

/* ---- Public API ---- */

int airoha_xpon_igmp_create(struct airoha_xpon *xpon,
			    struct net_device *pon_netdev,
			    struct airoha_xpon_igmp **out);
void airoha_xpon_igmp_destroy(struct airoha_xpon_igmp *igmp);

/* Called from mode.c when the active PON mode changes. */
void airoha_xpon_igpm_on_mode_change(struct airoha_xpon_igmp *igmp,
				     int xpon_mode);

/* Netlink query helpers (called from airoha-xpon-netlink.c) */
int airoha_xpon_igmp_get_config(struct airoha_xpon_igmp *igmp,
				struct sk_buff *reply);
int airoha_xpon_igmp_set_config(struct airoha_xpon_igmp *igmp,
				struct genl_info *info);
int airoha_xpon_igmp_set_mvlan(struct airoha_xpon_igmp *igmp,
			       struct genl_info *info);
int airoha_xpon_igmp_get_mvlan(struct airoha_xpon_igmp *igmp,
			       struct sk_buff *reply);
int airoha_xpon_igmp_get_fwdtable(struct airoha_xpon_igmp *igmp,
				  struct sk_buff *reply);

/*
 * Read back the hardware multicast flow for a group address.
 *
 * The PPE provider matches flows on the derived multicast MAC only, so the
 * caller needs just proto + group; the programmed VLAN is deliberately not
 * part of the key.  Returns 0 and stores the PPE port mask in
 * @port_mask_out, -ENOENT when no flow is installed, -ENODEV when the
 * platform has no PPE provider.
 */
int airoha_xpon_igmp_get_ppe(struct airoha_xpon_igmp *igmp, u8 proto,
			     const u8 *grp, u32 *port_mask_out);

#endif /* _AIROHA_XPON_IGMP_H_ */
