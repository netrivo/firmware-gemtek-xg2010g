// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha AN7581/AN7583 xPON IGMP/MLD snooping driver.
 *
 * Ported from vendor SDK xpon_igmp_core.c (MediaTek/Airoha EN7581 BSP).
 * Hardware offload uses the AN7581 PPE multicast flow API
 * (airoha_ppe_mc_update / airoha_ppe_mc_clear) exported by the
 * upstream airoha_eth PPE driver, replacing the SDK's MTK HNAT foe
 * and RTL8372n external-switch DAL layers.
 *
 * Packet interception uses netfilter NF_INET_PRE_ROUTING hooks,
 * which catch IGMP (IP protocol 2) and MLD (ICMPv6 type 130–143)
 * control frames on both the PON (downstream) and LAN (upstream)
 * interfaces without requiring rx_handler registration on every
 * port netdev.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/slab.h>
#include <linux/rcupdate.h>
#include <linux/netdevice.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/igmp.h>
#include <linux/icmpv6.h>
#include <linux/if_vlan.h>
#include <linux/in.h>
#include <linux/in6.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/etherdevice.h>
#include <linux/jiffies.h>
#include <linux/workqueue.h>
#include <net/addrconf.h>
#include <net/mld.h>
#undef mld_type  /* avoid <net/mld.h> macro polluting local var name */
#include <net/genetlink.h>

#ifdef CONFIG_AIROHA_PON_COMPAT
#include <linux/airoha_ppe_compat.h>
#define XPON_IGMP_HAS_PPE_MC	1
#else
#define XPON_IGMP_HAS_PPE_MC	0
#endif

#include "airoha-xpon-igmp.h"
#include "airoha-xpon-netlink.h"
#include "airoha-xpon-private.h"

/* ---- Debug ---- */

#define IGMP_DBG_ERROR	BIT(0)
#define IGMP_DBG_TRACE	BIT(1)
#define IGMP_DBG_HW	BIT(2)

#define igmp_dbg(igmp, level, fmt, ...)				\
	do {							\
		if ((igmp)->debug_level & (level))		\
			dev_info((igmp)->xpon->dev,		\
				 "igmp: " fmt, ##__VA_ARGS__);	\
	} while (0)

#define igmp_err(igmp, fmt, ...)				\
	dev_err((igmp)->xpon->dev, "igmp: " fmt, ##__VA_ARGS__)

/* ---- Defaults (from SDK defaults + RFC 3376) ---- */

#define DEFAULT_QUERY_INTERVAL		125	/* seconds */
#define DEFAULT_QUERY_MAXRESP		100	/* tenths of second */
#define DEFAULT_ROBUSTNESS		2
#define DEFAULT_LAST_MEM_INTERVAL	1	/* seconds */
#define DEFAULT_AGE_TIME		260	/* query × robustness + buffer */
#define DEFAULT_MAX_GROUP		16
#define DEFAULT_PROTO_MASK		(IGMP_MASK_V2 | IGMP_MASK_V3 | \
					 MLD_MASK_V1 | MLD_MASK_V2)

/* IGMPv3/MLDv2 report structs come from <linux/igmp.h> and <net/mld.h>. */

/* ---- Forward declarations ---- */

static void igmp_fwd_expire(struct timer_list *timer);
static void igmp_hw_update_port_mask(struct airoha_xpon_igmp *igmp,
				     u8 proto, u16 vid,
				     const u8 *grp, const u8 *src);
static void igmp_hw_update_work(struct work_struct *work);
static unsigned int igmp_nf_hook(void *priv, struct sk_buff *skb,
				 const struct nf_hook_state *state);

/* ---- Address helpers (ported from SDK core.c) ---- */

static __maybe_unused bool igmp_is_multicast_addr(const u8 *addr, int len)
{
	if (len == 4) {
		/* IPv4 multicast: 224.0.0.0/4 (0xe0–0xef) */
		return (addr[0] & 0xf0) == 0xe0;
	}
	if (len == 16) {
		/* IPv6 multicast: ff00::/8 */
		return addr[0] == 0xff;
	}
	return false;
}

static __maybe_unused void igmp_ip4_to_mac(const u8 *ip4, u8 *mac)
{
	mac[0] = 0x01;
	mac[1] = 0x00;
	mac[2] = 0x5e;
	mac[3] = ip4[1] & 0x7f;
	mac[4] = ip4[2];
	mac[5] = ip4[3];
}

static __maybe_unused void igmp_ip6_to_mac(const u8 *ip6, u8 *mac)
{
	mac[0] = 0x33;
	mac[1] = 0x33;
	mac[2] = ip6[12];
	mac[3] = ip6[13];
	mac[4] = ip6[14];
	mac[5] = ip6[15];
}

static bool igmp_addr_equal(const u8 *a, const u8 *b, int len)
{
	return memcmp(a, b, len) == 0;
}

static __maybe_unused bool igmp_addr_zero(const u8 *addr, int len)
{
	int i;
	for (i = 0; i < len; i++)
		if (addr[i])
			return false;
	return true;
}

static int igmp_addr_cmp_range(const u8 *addr, const u8 *start,
			       const u8 *end, int len)
{
	/* IPv4: simple byte compare. IPv6: same (big-endian). */
	if (memcmp(addr, start, len) < 0)
		return -1;
	if (memcmp(addr, end, len) > 0)
		return 1;
	return 0;
}

/* ---- Forwarding table operations ---- */

static struct airoha_xpon_igmp_fwd *
igmp_fwd_find_locked(struct airoha_xpon_igmp *igmp, u8 proto, u8 port,
		     u16 vid, const u8 *grp, const u8 *src)
{
	struct airoha_xpon_igmp_fwd *fwd;
	int alen = (proto == 4) ? 4 : 16;

	list_for_each_entry(fwd, &igmp->fwd_table, list) {
		if (fwd->proto == proto && fwd->port == port &&
		    fwd->vid == vid &&
		    igmp_addr_equal(fwd->grp_addr, grp, alen) &&
		    igmp_addr_equal(fwd->src_addr, src, alen))
			return fwd;
	}
	return NULL;
}

static void igmp_fwd_del_locked(struct airoha_xpon_igmp *igmp,
				struct airoha_xpon_igmp_fwd *fwd)
{
	list_del_rcu(&fwd->list);
	igmp->fwd_count--;
	igmp_hw_update_port_mask(igmp, fwd->proto, fwd->vid,
				 fwd->grp_addr, fwd->src_addr);
	kfree_rcu(fwd, rcu);
}

static void igmp_fwd_flush_locked(struct airoha_xpon_igmp *igmp)
{
	struct airoha_xpon_igmp_fwd *fwd, *tmp;

	lockdep_assert_held(&igmp->fwd_lock);
	list_for_each_entry_safe(fwd, tmp, &igmp->fwd_table, list) {
		list_del_rcu(&fwd->list);
		kfree_rcu(fwd, rcu);
	}
	igmp->fwd_count = 0;
}

/*
 * MVLAN: restrict which VLANs may carry multicast.  When mvlan_enabled is
 * true, only VLANs listed in the mvlan[] table get forwarding entries.
 * An empty table means "no filter" (allow all), so enabling mvlan without
 * configuring any entries is safe.  Mirrors xpon_ani_pass_mvlan() in the
 * vendor SDK xpon_igmp_core.c.
 *
 * Callers must hold fwd_lock.  The public entry point is
 * igmp_mvlan_verdict(), which adds the link-local exemption and the
 * accounting on top of this locked core.
 */
static bool igmp_mvlan_has_entry_locked(struct airoha_xpon_igmp *igmp)
{
	int i;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++)
		if (igmp->mvlan[i].valid)
			return true;
	return false;
}

static unsigned int igmp_mvlan_count_locked(struct airoha_xpon_igmp *igmp)
{
	unsigned int n = 0;
	int i;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++)
		if (igmp->mvlan[i].valid)
			n++;
	return n;
}

static enum airoha_xpon_igmp_mvlan_verdict
igmp_mvlan_lookup_locked(struct airoha_xpon_igmp *igmp, u16 vid)
{
	int i;

	if (!igmp->mvlan_enabled)
		return XPON_MVLAN_ALLOW_NOFILTER;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++) {
		if (!igmp->mvlan[i].valid)
			continue;
		if (igmp->mvlan[i].mvlan_id == vid)
			return XPON_MVLAN_ALLOW;
		/*
		 * A non-empty table was seen, so the fail-open default no
		 * longer applies; keep scanning for an exact match.
		 */
	}

	/*
	 * Empty table = fail-open.  mvlan_strict is the explicit branch that
	 * turns this into deny-all; it is off by default so the semantics in
	 * the comment above are unchanged unless an operator opts in.
	 */
	if (!igmp_mvlan_has_entry_locked(igmp))
		return igmp->mvlan_strict ? XPON_MVLAN_DENY
					  : XPON_MVLAN_ALLOW_NOFILTER;

	return XPON_MVLAN_DENY;
}

/*
 * 224.0.0.0/24 is the link-local block: IGMP queries (224.0.0.1), VRRP
 * (224.0.0.18), mDNS (224.0.0.251), SSDP and friends.  These are TTL=1
 * protocol traffic that never leaves the segment and is not part of any
 * IPTV service VLAN.  Denying them once the table becomes non-empty breaks
 * discovery protocols, which is a symptom operators report as "the whitelist
 * works but DLNA/AirPlay died".
 *
 * Note this exempts the *join*, i.e. the forwarding entry still gets created
 * for such a group.  Data frames never reach this hook (it only inspects
 * IGMP/MLD control messages), so there is nothing else to exempt.
 */
static bool igmp_mvlan_linklocal_exempt(__be32 daddr)
{
	return (ntohl(daddr) & 0xffffff00U) == 0xe0000000U;
}

/*
 * IPv6 counterpart: ff02::/16 is the link-local scope block (all-nodes
 * ff02::1, all-routers ff02::2, MLDv2 router alerts ff02::16).  Same
 * reasoning as the IPv4 case -- TTL=1 protocol traffic, not service
 * multicast.  ff01::/16 (interface-local) is included since it is likewise
 * never forwarded off the link.
 */
static bool igmp_mvlan_linklocal_exempt6(const struct in6_addr *daddr)
{
	return daddr->s6_addr[0] == 0xff &&
	       (daddr->s6_addr[1] & 0x0f) <= 0x02;
}

/*
 * Filter entry point used by the forwarding path.  Callers must hold
 * fwd_lock.  grp is the multicast destination in network order for IPv4
 * (4 bytes) and is ignored for IPv6, whose link-local exemption is handled
 * by the caller before calling in.
 */
static bool igmp_mvlan_allow_locked(struct airoha_xpon_igmp *igmp, u16 vid,
				    const u8 *grp, int alen)
{
	enum airoha_xpon_igmp_mvlan_verdict verdict;

	if (alen == 4 && grp && igmp_mvlan_linklocal_exempt(
			*(const __be32 *)grp)) {
		atomic64_inc(&igmp->mvlan_ll_exempt_cnt);
		return true;
	}
	/* IPv6 link-local scope: joined groups still get a forwarding entry. */
	if (alen == 16 && grp && igmp_mvlan_linklocal_exempt6(
			(const struct in6_addr *)grp)) {
		atomic64_inc(&igmp->mvlan_ll_exempt_cnt);
		return true;
	}

	verdict = igmp_mvlan_lookup_locked(igmp, vid);

	switch (verdict) {
	case XPON_MVLAN_ALLOW:
	case XPON_MVLAN_ALLOW_LINKLOCAL:
		atomic64_inc(&igmp->mvlan_allow_cnt);
		return true;
	case XPON_MVLAN_ALLOW_NOFILTER:
		/* Not a filter decision; leave the counters alone. */
		return true;
	case XPON_MVLAN_DENY:
	default:
		atomic64_inc(&igmp->mvlan_deny_cnt);
		dev_info_ratelimited(igmp->xpon->dev,
			"igmp: mvlan deny vid=%u enabled=%u strict=%u entries=%u\n",
			vid, igmp->mvlan_enabled, igmp->mvlan_strict,
			igmp_mvlan_count_locked(igmp));
		return false;
	}
}

static int igmp_mvlan_add(struct airoha_xpon_igmp *igmp, u16 vid)
{
	int i;

	if (vid > 4094)
		return -ERANGE;
	if (vid == 0 && !igmp->mvlan_allow_untagged)
		return -ERANGE;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++) {
		if (igmp->mvlan[i].valid && igmp->mvlan[i].mvlan_id == vid)
			return 0;  /* already exists */
	}

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++) {
		if (!igmp->mvlan[i].valid) {
			igmp->mvlan[i].valid = true;
			igmp->mvlan[i].mvlan_id = vid;
			igmp->mvlan[i].port_mask = 0;
			return 0;
		}
	}

	return -ENOSPC;
}

static int igmp_mvlan_del(struct airoha_xpon_igmp *igmp, u16 vid)
{
	int i;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++) {
		if (igmp->mvlan[i].valid && igmp->mvlan[i].mvlan_id == vid) {
			igmp->mvlan[i].valid = false;
			return 0;
		}
	}

	return -ENOENT;
}

static void igmp_mvlan_clear(struct airoha_xpon_igmp *igmp)
{
	int i;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++)
		igmp->mvlan[i].valid = false;
}

/*
 * Atomic programme: fill the table, and only once every entry is in place
 * raise mvlan_enabled.  Doing it in one step removes the flip window where
 * "enabled but table still empty" (fail-open) and "table filled but not yet
 * enabled" (no filter) both let every VLAN through.  A caller that did
 * "set --mvlan 1" and then "add 45" in two round trips exposed exactly that
 * gap, tens of milliseconds wide on a slow control plane.
 *
 * On failure nothing is applied and the previous table is restored, so a
 * partial commit never leaves a half-configured whitelist live.
 */
static int igmp_mvlan_commit(struct airoha_xpon_igmp *igmp,
			     const u16 *vids, int n, bool enable)
{
	struct airoha_xpon_igmp_mvlan saved[AIROHA_XPON_IGMP_MAX_MVLAN];
	unsigned int i;
	int ret = 0;

	if (n > AIROHA_XPON_IGMP_MAX_MVLAN)
		return -ENOSPC;

	memcpy(saved, igmp->mvlan, sizeof(saved));
	igmp_mvlan_clear(igmp);

	/*
	 * Validate every entry before touching the table so a bad vid in the
	 * middle of the list cannot leave a half-filled whitelist, which
	 * would silently deny the VLANs that were never reached.
	 */
	for (i = 0; i < n; i++) {
		if (vids[i] > 4094 ||
		    (vids[i] == 0 && !igmp->mvlan_allow_untagged)) {
			ret = -ERANGE;
			goto rollback;
		}
	}

	for (i = 0; i < n; i++) {
		ret = igmp_mvlan_add(igmp, vids[i]);
		if (ret)
			goto rollback;
	}

	igmp->mvlan_enabled = enable;
	atomic64_inc(&igmp->mvlan_commit_cnt);
	return 0;

rollback:
	memcpy(igmp->mvlan, saved, sizeof(saved));
	return ret;
}

static struct airoha_xpon_igmp_fwd *
igmp_fwd_add_locked(struct airoha_xpon_igmp *igmp, u8 proto, u8 igmp_ver,
		    u8 port, u16 vid, const u8 *grp, const u8 *src,
		    const u8 *client, bool static_entry)
{
	struct airoha_xpon_igmp_fwd *fwd;
	int alen = (proto == 4) ? 4 : 16;


	if (!igmp_mvlan_allow_locked(igmp, vid, grp, alen)) {
		igmp_dbg(igmp, IGMP_DBG_TRACE,
			 "mvlan: vid %u not in mvlan table, ignoring join\n", vid);
		return NULL;
	}

	if (igmp->fwd_count >= AIROHA_XPON_IGMP_MAX_FWD_ENTRIES) {
		igmp_err(igmp, "forwarding table full (%d entries)\n",
			 igmp->fwd_count);
		return NULL;
	}

	fwd = kzalloc(sizeof(*fwd), GFP_ATOMIC);
	if (!fwd)
		return NULL;

	fwd->proto = proto;
	fwd->igmp_ver = igmp_ver;
	fwd->port = port;
	fwd->vid = vid;
	fwd->static_entry = static_entry;
	fwd->expires = jiffies + DEFAULT_AGE_TIME * HZ;
	memcpy(fwd->grp_addr, grp, alen);
	memcpy(fwd->src_addr, src, alen);
	if (client)
		memcpy(fwd->client_addr, client, alen);

	list_add_tail_rcu(&fwd->list, &igmp->fwd_table);
	igmp->fwd_count++;
	timer_reduce(&igmp->age_timer, fwd->expires);
	return fwd;
}

/* ---- Hardware offload (AN7581 PPE mc API) ---- */

static void igmp_hw_update_port_mask(struct airoha_xpon_igmp *igmp,
				     u8 proto, u16 vid,
				     const u8 *grp, const u8 *src)
{
#if XPON_IGMP_HAS_PPE_MC
	struct airoha_ppe_mc_info info;
	struct airoha_xpon_igmp_fwd *fwd;
	int alen = (proto == 4) ? 4 : 16;
	u32 port_mask = 0;
	int ret;

	lockdep_assert_held(&igmp->fwd_lock);
	if (!READ_ONCE(igmp->enabled))
		return;

	/* Collect all ports subscribed to this (proto, vid, grp, src). */
	list_for_each_entry(fwd, &igmp->fwd_table, list) {
		if (fwd->proto == proto && fwd->vid == vid &&
		    igmp_addr_equal(fwd->grp_addr, grp, alen) &&
		    igmp_addr_equal(fwd->src_addr, src, alen))
			port_mask |= BIT(fwd->port);
	}

	memset(&info, 0, sizeof(info));
	info.proto = (proto == 4) ? AIROHA_PPE_MC_PROTO_IPV4 :
				    AIROHA_PPE_MC_PROTO_IPV6;
	info.vlan_tag_num = vid ? 1 : 0;
	info.outer_tci = vid;
	memcpy(info.grp_addr, grp, alen);
	if (!igmp_addr_zero(src, alen))
		memcpy(info.src_addr, src, alen);
	info.orig_dev = igmp->pon_netdev;
	info.br_vid = vid;

	/* op_type=0 means "update"; local=0. */
	ret = airoha_ppe_mc_update(&info, 0, 0, port_mask, 0);
	if (ret && ret != -ENOENT)
		dev_warn_ratelimited(igmp->xpon->dev,
				     "igmp: PPE update failed (vid=%u mask=%#x): %d\n",
				     vid, port_mask, ret);
	else if (ret)
		igmp_dbg(igmp, IGMP_DBG_HW,
			 "mc_update(vid=%u): no bound flow\n", vid);
	else
		igmp_dbg(igmp, IGMP_DBG_HW,
			 "mc_update(vid=%u) port_mask=0x%x applied\n",
			 vid, port_mask);
#else
	/* Without PPE compat, snooping runs in software-only mode. */
#endif
}

static void igmp_hw_clear_all(struct airoha_xpon_igmp *igmp)
{
#if XPON_IGMP_HAS_PPE_MC
	int ret = airoha_ppe_mc_clear();

	if (ret)
		igmp_err(igmp, "mc_clear failed: %d\n", ret);
	else
		igmp_dbg(igmp, IGMP_DBG_HW, "all multicast flows cleared\n");
#endif
}

/*
 * Read back the PPE flow that corresponds to a multicast group.  This is the
 * only way to tell "the join was filtered out" from "the join was accepted but
 * the packet was served by the CPU slow path", because a flow that was never
 * offloaded still delivers packets.  Without this probe the acceptance test
 * degenerates to "did the station see the stream", which passes even when the
 * filter is broken.
 *
 * The group-only probe uses the derived multicast MAC. It cannot establish
 * the VLAN or detect IP groups that map to the same MAC. Use the FOE dump
 * and actual egress traffic when validating an offload.
 *
 * Returns -ENODEV when the driver was built without the PPE compat provider.
 */
int airoha_xpon_igmp_get_ppe(struct airoha_xpon_igmp *igmp, u8 proto,
			     const u8 *grp, u32 *port_mask_out)
{
#if XPON_IGMP_HAS_PPE_MC
	struct airoha_ppe_mc_info info;
	int alen = (proto == 4) ? 4 : 16;
	int ret;

	if (!igmp || !grp || !port_mask_out)
		return -EINVAL;
	if (proto != 4 && proto != 6)
		return -EINVAL;

	memset(&info, 0, sizeof(info));
	info.proto = (proto == 4) ? AIROHA_PPE_MC_PROTO_IPV4 :
				    AIROHA_PPE_MC_PROTO_IPV6;
	memcpy(info.grp_addr, grp, alen);
	/*
	 * Leave orig_dev unset for the read-only group lookup. Updates always
	 * supply the device and VID so the provider can constrain the match.
	 */

	ret = airoha_ppe_mc_get_portmask(&info, 0xffff);
	if (ret < 0)
		return ret;

	*port_mask_out = (u32)ret;
	return 0;
#else
	return -ENODEV;
#endif
}

static void igmp_hw_update_work(struct work_struct *work)
{
	struct airoha_xpon_igmp *igmp =
		container_of(work, struct airoha_xpon_igmp, hw_update_work);

	/*
	 * Flush state on policy/topology changes. New reports rebuild
	 * membership; they can update an already bound PPE entry.
	 */
	spin_lock_bh(&igmp->fwd_lock);
	if (READ_ONCE(igmp->enabled)) {
		igmp_hw_clear_all(igmp);
		igmp_fwd_flush_locked(igmp);
	}
	igmp->hw_update_pending = false;
	spin_unlock_bh(&igmp->fwd_lock);
}

static void igmp_hw_schedule_flush(struct airoha_xpon_igmp *igmp)
{
	if (igmp->hw_update_pending)
		return;
	igmp->hw_update_pending = true;
	schedule_work(&igmp->hw_update_work);
}

/* ---- Membership aging and leave grace ---- */

static void igmp_fwd_refresh_locked(struct airoha_xpon_igmp *igmp,
				    struct airoha_xpon_igmp_fwd *fwd)
{
	lockdep_assert_held(&igmp->fwd_lock);
	fwd->leaving = false;
	fwd->expires = jiffies + DEFAULT_AGE_TIME * HZ;
	timer_reduce(&igmp->age_timer, fwd->expires);
}

static void igmp_fwd_leave_locked(struct airoha_xpon_igmp *igmp,
				  struct airoha_xpon_igmp_fwd *fwd)
{
	const struct airoha_xpon_igmp_port_conf *port = &igmp->ports[fwd->port];
	unsigned long grace;

	lockdep_assert_held(&igmp->fwd_lock);
	if (port->fast_leave || igmp->fast_leave) {
		igmp_fwd_del_locked(igmp, fwd);
		return;
	}
	if (fwd->leaving)
		return;

	/* Leave query processing belongs to the bridge or upstream querier.
	 * Keep the port during that grace period; a fresh report cancels leave.
	 */
	grace = max_t(unsigned int, 1, port->last_mem_interval) *
		max_t(unsigned int, 1, port->robust_var) * HZ;
	fwd->leaving = true;
	if (time_before(jiffies + grace, fwd->expires))
		fwd->expires = jiffies + grace;
	timer_reduce(&igmp->age_timer, fwd->expires);
}

static void igmp_fwd_expire(struct timer_list *timer)
{
	struct airoha_xpon_igmp *igmp = timer_container_of(igmp, timer, age_timer);
	struct airoha_xpon_igmp_fwd *fwd, *tmp;
	unsigned long now = jiffies;

	spin_lock_bh(&igmp->fwd_lock);
	list_for_each_entry_safe(fwd, tmp, &igmp->fwd_table, list) {
		if (fwd->static_entry && !fwd->leaving)
			continue;
		if (time_after_eq(now, fwd->expires))
			igmp_fwd_del_locked(igmp, fwd);
		else
			timer_reduce(&igmp->age_timer, fwd->expires);
	}
	spin_unlock_bh(&igmp->fwd_lock);
}

/* ---- Packet parsing helpers (ported from SDK core.c) ---- */

static int igmp_parse_vlan(struct sk_buff *skb, u16 *vid, u8 *tag_count)
{
	struct vlan_ethhdr *veth;
	__be16 proto;
	int tags = 0;
	u16 tci = 0;

	/* VLAN receive may already have removed the on-wire header. */
	if (is_vlan_dev(skb->dev)) {
		if (is_vlan_dev(vlan_dev_real_dev(skb->dev)) ||
		    skb_vlan_tag_present(skb))
			return -EOPNOTSUPP;
		*vid = vlan_dev_vlan_id(skb->dev);
		*tag_count = 1;
		return 1;
	}
	if (skb_vlan_tag_present(skb)) {
		*vid = skb_vlan_tag_get_id(skb);
		*tag_count = 1;
		return 1;
	}

	veth = (struct vlan_ethhdr *)skb_mac_header(skb);
	proto = veth->h_vlan_proto;

	/* Handle up to 2 VLAN tags (QinQ). */
	if (proto == htons(ETH_P_8021Q) || proto == htons(ETH_P_8021AD)) {
		tci = ntohs(veth->h_vlan_TCI);
		vid[0] = tci & VLAN_VID_MASK;
		tags = 1;

		/* Check inner tag */
		if (eth_type_vlan(veth->h_vlan_encapsulated_proto)) {
			/* A second tag cannot be represented by the member key. */
			tags = 2;
		}
	}

	*tag_count = tags;
	return tags;
}

static int igmp_get_unicast_port(struct net_device *dev)
{
	/*
	 * Map a LAN netdev to a UNI port index (0–3). On AN7581 reference
	 * designs, LAN ports are eth0–eth3 (or lan1–lan4). The pon_netdev
	 * (GDM2) maps to a special "ANI" (PON) port.
	 *
	 * This is a heuristic; userspace can override via netlink.
	 */
	if (!dev)
		return -1;
	if (is_vlan_dev(dev))
		dev = vlan_dev_real_dev(dev);
	if (strlen(dev->name) != 4)
		return -1;
	if (strncmp(dev->name, "eth", 3) == 0 && dev->name[3] >= '0' &&
	    dev->name[3] <= '3')
		return dev->name[3] - '0';
	if (strncmp(dev->name, "lan", 3) == 0 && dev->name[3] >= '1' &&
	    dev->name[3] <= '4')
		return dev->name[3] - '1';
	return -1;
}

static bool igmp_dev_is_pon(struct airoha_xpon_igmp *igmp,
			    struct net_device *dev)
{
	return dev == igmp->pon_netdev;
}

/* ---- IGMPv2/v3 report processing ---- */

static int igmp_handle_v2_report(struct airoha_xpon_igmp *igmp,
				 struct sk_buff *skb, u8 port,
				 u16 vid, enum airoha_xpon_igmp_dir dir)
{
	struct igmphdr *igh;
	struct airoha_xpon_igmp_fwd *fwd;
	u8 grp[4];
	u8 zero_src[4] = { 0 };
	struct iphdr *iph;
	__be32 gaddr;

	if (!pskb_may_pull(skb, sizeof(*igh)))
		return -EINVAL;

	iph = ip_hdr(skb);
	igh = (struct igmphdr *)skb_transport_header(skb);
	gaddr = igh->group;
	grp[0] = (ntohl(gaddr) >> 24) & 0xff;
	grp[1] = (ntohl(gaddr) >> 16) & 0xff;
	grp[2] = (ntohl(gaddr) >> 8) & 0xff;
	grp[3] = ntohl(gaddr) & 0xff;

	/* v2 report is an EXCLUDE (join) with no source filter. */
	spin_lock_bh(&igmp->fwd_lock);

	fwd = igmp_fwd_find_locked(igmp, 4, port, vid, grp, zero_src);
	if (!fwd) {
		fwd = igmp_fwd_add_locked(igmp, 4, 2, port, vid, grp, zero_src,
					  NULL, false);
		if (!fwd) {
			spin_unlock_bh(&igmp->fwd_lock);
			return -ENOMEM;
		}
		igmp->ports[port].join_msg_cnt++;
	}

	/* Refresh aging timer on join. */
	igmp_fwd_refresh_locked(igmp, fwd);

	/* Update hardware port mask. */
	igmp_hw_update_port_mask(igmp, 4, vid, grp, zero_src);

	spin_unlock_bh(&igmp->fwd_lock);

	igmp_dbg(igmp, IGMP_DBG_TRACE,
		 "v2 join port=%d vid=%u grp=%pI4\n",
		 port, vid, grp);
	return 0;
}

static int igmp_handle_v3_report(struct airoha_xpon_igmp *igmp,
				 struct sk_buff *skb, u8 port,
				 u16 vid, enum airoha_xpon_igmp_dir dir)
{
	struct igmpv3_report *rep;
	struct igmpv3_grec *grec;
	struct iphdr *iph;
	u8 src[4] = { 0 };
	int i, ngrp, offset;

	if (!pskb_may_pull(skb, sizeof(*rep)))
		return -EINVAL;

	rep = (struct igmpv3_report *)skb_transport_header(skb);
	ngrp = ntohs(rep->ngrec);

	iph = ip_hdr(skb);
	src[0] = (ntohl(iph->saddr) >> 24) & 0xff;
	src[1] = (ntohl(iph->saddr) >> 16) & 0xff;
	src[2] = (ntohl(iph->saddr) >> 8) & 0xff;
	src[3] = ntohl(iph->saddr) & 0xff;

	offset = sizeof(*rep);

	for (i = 0; i < ngrp; i++) {
		struct airoha_xpon_igmp_fwd *fwd;
		u8 grp[4];
		u8 zero_src[4] = { 0 };
		int mode = 0;
		bool is_join = false;

		if (!pskb_may_pull(skb, offset + sizeof(*grec)))
			break;

		grec = (struct igmpv3_grec *)(skb_transport_header(skb) +
		       offset);
		grp[0] = (ntohl(grec->grec_mca) >> 24) & 0xff;
		grp[1] = (ntohl(grec->grec_mca) >> 16) & 0xff;
		grp[2] = (ntohl(grec->grec_mca) >> 8) & 0xff;
		grp[3] = ntohl(grec->grec_mca) & 0xff;

		switch (grec->grec_type) {
		case IGMPV3_MODE_IS_INCLUDE:
		case IGMPV3_CHANGE_TO_INCLUDE:
			mode = IGMP_MODE_INCLUDE;
			is_join = (ntohs(grec->grec_nsrcs) > 0);
			break;
		case IGMPV3_MODE_IS_EXCLUDE:
		case IGMPV3_CHANGE_TO_EXCLUDE:
			mode = IGMP_MODE_EXCLUDE;
			is_join = true;
			break;
		case IGMPV3_ALLOW_NEW_SOURCES:
			is_join = true;
			break;
		case IGMPV3_BLOCK_OLD_SOURCES:
			is_join = false;
			break;
		}

		spin_lock_bh(&igmp->fwd_lock);

		fwd = igmp_fwd_find_locked(igmp, 4, port, vid, grp, zero_src);
		if (is_join) {
			if (!fwd) {
				fwd = igmp_fwd_add_locked(igmp, 4, 3, port,
							  vid, grp, zero_src,
							  src, false);
				if (fwd)
					igmp->ports[port].join_msg_cnt++;
			}
			if (fwd) {
				fwd->mode = mode;
				igmp_fwd_refresh_locked(igmp, fwd);
				igmp_hw_update_port_mask(igmp, 4, vid, grp,
							 zero_src);
			}
		} else {
			if (fwd)
				igmp_fwd_leave_locked(igmp, fwd);
		}

		spin_unlock_bh(&igmp->fwd_lock);

		/* Skip past this group record (header + sources). */
		offset += sizeof(*grec) +
			  ntohs(grec->grec_nsrcs) * 4 +
			  grec->grec_auxwords * 4;
	}

	igmp_dbg(igmp, IGMP_DBG_TRACE,
		 "v3 report port=%d vid=%u ngrp=%d\n", port, vid, ngrp);
	return 0;
}

static int igmp_handle_leave(struct airoha_xpon_igmp *igmp,
			     struct sk_buff *skb, u8 port, u16 vid)
{
	struct igmphdr *igh;
	struct airoha_xpon_igmp_fwd *fwd;
	u8 grp[4];
	u8 zero_src[4] = { 0 };
	__be32 gaddr;

	if (!pskb_may_pull(skb, sizeof(*igh)))
		return -EINVAL;

	igh = (struct igmphdr *)skb_transport_header(skb);
	gaddr = igh->group;
	grp[0] = (ntohl(gaddr) >> 24) & 0xff;
	grp[1] = (ntohl(gaddr) >> 16) & 0xff;
	grp[2] = (ntohl(gaddr) >> 8) & 0xff;
	grp[3] = ntohl(gaddr) & 0xff;

	spin_lock_bh(&igmp->fwd_lock);

	fwd = igmp_fwd_find_locked(igmp, 4, port, vid, grp, zero_src);
	if (fwd)
		igmp_fwd_leave_locked(igmp, fwd);

	spin_unlock_bh(&igmp->fwd_lock);

	igmp_dbg(igmp, IGMP_DBG_TRACE,
		 "leave port=%d vid=%u grp=%pI4\n",
		 port, vid, grp);
	return 0;
}

/* ---- MLDv1/v2 report processing ---- */

static int mld_handle_v1_report(struct airoha_xpon_igmp *igmp,
				struct sk_buff *skb, u8 port, u16 vid)
{
	struct mld_msg *mld;
	struct airoha_xpon_igmp_fwd *fwd;
	u8 grp[16];
	u8 zero_src[16] = { 0 };

	if (!pskb_may_pull(skb, sizeof(*mld)))
		return -EINVAL;

	mld = (struct mld_msg *)skb_transport_header(skb);
	memcpy(grp, &mld->mld_mca, sizeof(grp));

	spin_lock_bh(&igmp->fwd_lock);

	fwd = igmp_fwd_find_locked(igmp, 6, port, vid, grp, zero_src);
	if (!fwd) {
		fwd = igmp_fwd_add_locked(igmp, 6, 1, port, vid, grp, zero_src,
					  NULL, false);
		if (fwd)
			igmp->ports[port].join_msg_cnt++;
	}
	if (fwd) {
		igmp_fwd_refresh_locked(igmp, fwd);
		igmp_hw_update_port_mask(igmp, 6, vid, grp, zero_src);
	}

	spin_unlock_bh(&igmp->fwd_lock);
	return 0;
}

static int mld_handle_v2_report(struct airoha_xpon_igmp *igmp,
				struct sk_buff *skb, u8 port, u16 vid)
{
	struct mld2_report *rep;
	struct mld2_grec *grec;
	int i, ngrp, offset;

	if (!pskb_may_pull(skb, sizeof(*rep)))
		return -EINVAL;

	rep = (struct mld2_report *)skb_transport_header(skb);
	ngrp = ntohs(rep->mld2r_ngrec);
	offset = sizeof(*rep);

	for (i = 0; i < ngrp; i++) {
		struct airoha_xpon_igmp_fwd *fwd;
		u8 grp[16];
		u8 zero_src[16] = { 0 };
		bool is_join = false;

		if (!pskb_may_pull(skb, offset + sizeof(*grec)))
			break;

		grec = (struct mld2_grec *)(skb_transport_header(skb) +
		       offset);
		memcpy(grp, &grec->grec_mca, sizeof(grp));

		switch (grec->grec_type) {
		case IGMPV3_MODE_IS_INCLUDE:
		case IGMPV3_CHANGE_TO_INCLUDE:
			is_join = (ntohs(grec->grec_nsrcs) > 0);
			break;
		case IGMPV3_MODE_IS_EXCLUDE:
		case IGMPV3_CHANGE_TO_EXCLUDE:
		case IGMPV3_ALLOW_NEW_SOURCES:
			is_join = true;
			break;
		case IGMPV3_BLOCK_OLD_SOURCES:
			is_join = false;
			break;
		}

		spin_lock_bh(&igmp->fwd_lock);

		fwd = igmp_fwd_find_locked(igmp, 6, port, vid, grp, zero_src);
		if (is_join) {
			if (!fwd) {
				fwd = igmp_fwd_add_locked(igmp, 6, 2, port,
							  vid, grp, zero_src,
							  NULL, false);
				if (fwd)
					igmp->ports[port].join_msg_cnt++;
			}
			if (fwd) {
				igmp_fwd_refresh_locked(igmp, fwd);
				igmp_hw_update_port_mask(igmp, 6, vid, grp,
							 zero_src);
			}
		} else {
			if (fwd)
				igmp_fwd_leave_locked(igmp, fwd);
		}

		spin_unlock_bh(&igmp->fwd_lock);

		offset += sizeof(*grec) +
			  ntohs(grec->grec_nsrcs) * 16 +
			  grec->grec_auxwords * 4;
	}

	return 0;
}

static int mld_handle_done(struct airoha_xpon_igmp *igmp,
			   struct sk_buff *skb, u8 port, u16 vid)
{
	struct mld_msg *mld;
	struct airoha_xpon_igmp_fwd *fwd;
	u8 grp[16];
	u8 zero_src[16] = { 0 };

	if (!pskb_may_pull(skb, sizeof(*mld)))
		return -EINVAL;

	mld = (struct mld_msg *)skb_transport_header(skb);
	memcpy(grp, &mld->mld_mca, sizeof(grp));

	spin_lock_bh(&igmp->fwd_lock);

	fwd = igmp_fwd_find_locked(igmp, 6, port, vid, grp, zero_src);
	if (fwd)
		igmp_fwd_leave_locked(igmp, fwd);

	spin_unlock_bh(&igmp->fwd_lock);
	return 0;
}

/* ---- Netfilter hook: IGMP (IPv4) ---- */

static int igmp_nf_v4(struct airoha_xpon_igmp *igmp, struct sk_buff *skb,
		      struct net_device *dev, enum airoha_xpon_igmp_dir dir)
{
	struct iphdr *iph;
	struct igmphdr *igh;
	u16 vid = 0;
	u8 tag_count;
	int port;
	u8 igmp_type;

	if (!pskb_may_pull(skb, sizeof(struct iphdr)))
		return NF_ACCEPT;

	iph = ip_hdr(skb);
	if (iph->version != 4 || iph->ihl < 5 || ip_is_fragment(iph) ||
	    iph->protocol != IPPROTO_IGMP)
		return NF_ACCEPT;

	/* Must be destined to a multicast address. */
	if (!ipv4_is_multicast(iph->daddr))
		return NF_ACCEPT;

	if (!pskb_may_pull(skb, iph->ihl * 4 + sizeof(struct igmphdr)))
		return NF_ACCEPT;
	iph = ip_hdr(skb);

	igh = (struct igmphdr *)(skb_network_header(skb) + iph->ihl * 4);
	igmp_type = igh->type;

	/* Only process IGMP control messages. */
	if (igmp_type != IGMP_HOST_MEMBERSHIP_QUERY &&
	    igmp_type != IGMP_V1_MEMBERSHIP_REPORT &&
	    igmp_type != IGMP_V2_MEMBERSHIP_REPORT &&
	    igmp_type != IGMP_V3_MEMBERSHIP_REPORT &&
	    igmp_type != IGMP_LEAVE_GROUP)
		return NF_ACCEPT;

	if (igmp_parse_vlan(skb, &vid, &tag_count) < 0 || tag_count > 1)
		return NF_ACCEPT;

	if (dir == XPON_IGMP_DIR_DOWNSTREAM) {
		/* Query from OLT → flood to all LAN ports. */
		if (igmp_type == IGMP_HOST_MEMBERSHIP_QUERY)
			igmp_dbg(igmp, IGMP_DBG_TRACE,
				 "v4 query from OLT\n");
		return NF_ACCEPT;
	}

	/* Upstream (from LAN): identify the UNI port. */
	port = igmp_get_unicast_port(dev);
	if (port < 0 || port >= AIROHA_XPON_IGMP_MAX_PORTS)
		return NF_ACCEPT;

	/* Check protocol version mask. */
	if (igmp_type == IGMP_V1_MEMBERSHIP_REPORT &&
	    !(igmp->ports[port].proto_mask & IGMP_MASK_V1))
		return NF_ACCEPT;
	if (igmp_type == IGMP_V2_MEMBERSHIP_REPORT &&
	    !(igmp->ports[port].proto_mask & IGMP_MASK_V2))
		return NF_ACCEPT;
	if (igmp_type == IGMP_V3_MEMBERSHIP_REPORT &&
	    !(igmp->ports[port].proto_mask & IGMP_MASK_V3))
		return NF_ACCEPT;

	/* Advance skb to the IGMP payload. */
	skb_set_transport_header(skb, iph->ihl * 4);

	switch (igmp_type) {
	case IGMP_V1_MEMBERSHIP_REPORT:
	case IGMP_V2_MEMBERSHIP_REPORT:
		igmp_handle_v2_report(igmp, skb, port, vid, dir);
		break;
	case IGMP_V3_MEMBERSHIP_REPORT:
		igmp_handle_v3_report(igmp, skb, port, vid, dir);
		break;
	case IGMP_LEAVE_GROUP:
		igmp_handle_leave(igmp, skb, port, vid);
		break;
	}
	return NF_ACCEPT;
}

/* ---- Netfilter hook: MLD (IPv6) ---- */

static int igmp_nf_v6(struct airoha_xpon_igmp *igmp, struct sk_buff *skb,
		      struct net_device *dev, enum airoha_xpon_igmp_dir dir)
{
	struct ipv6hdr *ip6h;
	struct icmp6hdr *ic6h;
	u16 vid = 0;
	u8 tag_count;
	int port;
	u8 mld_type;

	if (!pskb_may_pull(skb, sizeof(struct ipv6hdr)))
		return NF_ACCEPT;

	ip6h = ipv6_hdr(skb);
	if (ip6h->nexthdr != IPPROTO_ICMPV6)
		return NF_ACCEPT;

	if (!ipv6_addr_is_multicast(&ip6h->daddr))
		return NF_ACCEPT;

	if (!pskb_may_pull(skb, sizeof(struct ipv6hdr) +
			  sizeof(struct icmp6hdr)))
		return NF_ACCEPT;

	ic6h = (struct icmp6hdr *)(skb_network_header(skb) +
				  sizeof(struct ipv6hdr));
	mld_type = ic6h->icmp6_type;

	if (mld_type != MLD_QUERY && mld_type != MLD_V1_REPORT &&
	    mld_type != MLD_V2_REPORT && mld_type != MLD_DONE)
		return NF_ACCEPT;

	if (!igmp->mld_snooping)
		return NF_ACCEPT;

	if (igmp_parse_vlan(skb, &vid, &tag_count) < 0 || tag_count > 1)
		return NF_ACCEPT;

	if (dir == XPON_IGMP_DIR_DOWNSTREAM) {
		if (mld_type == MLD_QUERY)
			igmp_dbg(igmp, IGMP_DBG_TRACE, "v6 query from OLT\n");
		return NF_ACCEPT;
	}

	port = igmp_get_unicast_port(dev);
	if (port < 0 || port >= AIROHA_XPON_IGMP_MAX_PORTS)
		return NF_ACCEPT;

	if (mld_type == MLD_V1_REPORT &&
	    !(igmp->ports[port].proto_mask & MLD_MASK_V1))
		return NF_ACCEPT;
	if (mld_type == MLD_V2_REPORT &&
	    !(igmp->ports[port].proto_mask & MLD_MASK_V2))
		return NF_ACCEPT;

	skb_set_transport_header(skb, sizeof(struct ipv6hdr));

	switch (mld_type) {
	case MLD_V1_REPORT:
		mld_handle_v1_report(igmp, skb, port, vid);
		break;
	case MLD_V2_REPORT:
		mld_handle_v2_report(igmp, skb, port, vid);
		break;
	case MLD_DONE:
		mld_handle_done(igmp, skb, port, vid);
		break;
	}
	return NF_ACCEPT;
}

/* ---- Combined netfilter hook ---- */

static unsigned int igmp_nf_hook(void *priv, struct sk_buff *skb,
				 const struct nf_hook_state *state)
{
	struct airoha_xpon_igmp *igmp = priv;
	struct net_device *dev = state->in;
	enum airoha_xpon_igmp_dir dir;
	u16 eth_type;

	if (!igmp || !READ_ONCE(igmp->enabled) || !dev)
		return NF_ACCEPT;

	if (!skb_mac_header_was_set(skb))
		return NF_ACCEPT;

	eth_type = skb->protocol;

	dir = igmp_dev_is_pon(igmp, dev) ? XPON_IGMP_DIR_DOWNSTREAM :
					   XPON_IGMP_DIR_UPSTREAM;

	if (eth_type == htons(ETH_P_IP))
		return igmp_nf_v4(igmp, skb, dev, dir);
	if (eth_type == htons(ETH_P_IPV6))
		return igmp_nf_v6(igmp, skb, dev, dir);

	return NF_ACCEPT;
}

/* ---- Whitelist access control (ported from SDK core.c) ---- */

static __maybe_unused bool igmp_whitelist_allows(struct airoha_xpon_igmp *igmp, u8 proto,
				  u8 port, u16 vid, const u8 *grp)
{
	struct airoha_xpon_igmp_wl *wl;
	int alen = (proto == 4) ? 4 : 16;
	bool found_dyn = false, found_sta = false;

	/* Check static whitelist first. */
	list_for_each_entry(wl, &igmp->ports[port].sta_wl, list) {
		if (wl->proto != proto)
			continue;
		if (wl->vid && wl->vid != vid)
			continue;
		if (igmp_addr_cmp_range(grp, wl->grp_start, wl->grp_end,
					alen) == 0) {
			found_sta = true;
			break;
		}
	}
	if (found_sta)
		return true;

	/* Check dynamic (preview) whitelist. */
	list_for_each_entry(wl, &igmp->ports[port].dyn_wl, list) {
		if (wl->proto != proto)
			continue;
		if (wl->vid && wl->vid != vid)
			continue;
		if (igmp_addr_cmp_range(grp, wl->grp_start, wl->grp_end,
					alen) == 0) {
			found_dyn = true;
			break;
		}
	}

	return found_dyn;
}

/* ---- Netlink config interface ---- */

int airoha_xpon_igmp_get_config(struct airoha_xpon_igmp *igmp,
				struct sk_buff *reply)
{
	if (!igmp)
		return -EINVAL;

	return nla_put_u8(reply, XPON_IGMP_CFG_ENABLED, igmp->enabled) ?:
	       nla_put_u8(reply, XPON_IGMP_CFG_SNOOPING, igmp->snooping) ?:
	       nla_put_u8(reply, XPON_IGMP_CFG_MLD, igmp->mld_snooping) ?:
	       nla_put_u8(reply, XPON_IGMP_CFG_FAST_LEAVE, igmp->fast_leave) ?:
	       nla_put_u8(reply, XPON_IGMP_CFG_MVLAN, igmp->mvlan_enabled) ?:
	       nla_put_u8(reply, XPON_IGMP_CFG_MVLAN_STRICT,
			  igmp->mvlan_strict) ?:
	       nla_put_u32(reply, XPON_IGMP_CFG_FWD_COUNT, igmp->fwd_count);
}

int airoha_xpon_igmp_set_config(struct airoha_xpon_igmp *igmp,
				struct genl_info *info)
{
	static const struct nla_policy cfg_policy[XPON_IGMP_CFG_MAX + 1] = {
		[XPON_IGMP_CFG_ENABLED]		= { .type = NLA_U8 },
		[XPON_IGMP_CFG_SNOOPING]	= { .type = NLA_U8 },
		[XPON_IGMP_CFG_MLD]		= { .type = NLA_U8 },
		[XPON_IGMP_CFG_FAST_LEAVE]	= { .type = NLA_U8 },
		[XPON_IGMP_CFG_MVLAN]		= { .type = NLA_U8 },
		[XPON_IGMP_CFG_MVLAN_STRICT]	= { .type = NLA_U8 },
	};
	struct nlattr *na = info->attrs[AIROHA_XPON_ATTR_IGMP_CONFIG];
	struct nlattr *tb[XPON_IGMP_CFG_MAX + 1];
	int ret;

	if (!igmp)
		return -EINVAL;
	if (!na)
		return -EINVAL;

	ret = nla_parse_nested(tb, XPON_IGMP_CFG_MAX, na, cfg_policy, NULL);
	if (ret)
		return ret;

	if (tb[XPON_IGMP_CFG_ENABLED]) {
		bool new_en = nla_get_u8(tb[XPON_IGMP_CFG_ENABLED]);

		if (new_en != READ_ONCE(igmp->enabled)) {
			if (!new_en) {
				WRITE_ONCE(igmp->enabled, false);
				synchronize_net();
				cancel_work_sync(&igmp->hw_update_work);
			}
			spin_lock_bh(&igmp->fwd_lock);
			if (!new_en) {
				igmp_hw_clear_all(igmp);
				igmp_fwd_flush_locked(igmp);
				igmp->hw_update_pending = false;
			} else {
				WRITE_ONCE(igmp->enabled, true);
			}
			spin_unlock_bh(&igmp->fwd_lock);
		}
	}

	if (tb[XPON_IGMP_CFG_SNOOPING])
		igmp->snooping = nla_get_u8(tb[XPON_IGMP_CFG_SNOOPING]);

	if (tb[XPON_IGMP_CFG_MLD])
		igmp->mld_snooping = nla_get_u8(tb[XPON_IGMP_CFG_MLD]);

	if (tb[XPON_IGMP_CFG_FAST_LEAVE])
		igmp->fast_leave = nla_get_u8(tb[XPON_IGMP_CFG_FAST_LEAVE]);

	if (tb[XPON_IGMP_CFG_MVLAN])
		igmp->mvlan_enabled = nla_get_u8(tb[XPON_IGMP_CFG_MVLAN]);

	if (tb[XPON_IGMP_CFG_MVLAN_STRICT])
		igmp->mvlan_strict = nla_get_u8(tb[XPON_IGMP_CFG_MVLAN_STRICT]);

	return 0;
}

/* ---- Netlink MVLAN entry management ---- */

static const struct nla_policy airoha_xpon_mvlan_policy[XPON_IGMP_MVLAN_MAX + 1] = {
	[XPON_IGMP_MVLAN_OP]	= NLA_POLICY_RANGE(NLA_U8,
				AIROHA_XPON_IGMP_MVLAN_OP_ADD,
				AIROHA_XPON_IGMP_MVLAN_OP_COMMIT),
	[XPON_IGMP_MVLAN_VID]	= { .type = NLA_U16 },
	[XPON_IGMP_MVLAN_ENABLED] = { .type = NLA_U8 },
	[XPON_IGMP_MVLAN_STRICT] = { .type = NLA_U8 },
	[XPON_IGMP_MVLAN_ALLOW_UNTAGGED] = { .type = NLA_U8 },
	[XPON_IGMP_MVLAN_VIDS]	= { .type = NLA_BINARY,
				    .len = AIROHA_XPON_IGMP_MAX_MVLAN * sizeof(u16) },
	[XPON_IGMP_MVLAN_VIDS_LEN] = { .type = NLA_U16 },
};

/*
 * The vid=0 case is deliberately not range-checked here (unlike the plain
 * ADD/DEL path, which rejects it when !mvlan_allow_untagged) because the
 * accept/reject decision depends on runtime state.  igmp_mvlan_commit()
 * and igmp_mvlan_add() enforce it under the lock instead.
 */

int airoha_xpon_igmp_set_mvlan(struct airoha_xpon_igmp *igmp,
			       struct genl_info *info)
{
	struct nlattr *na = info->attrs[AIROHA_XPON_ATTR_IGMP_MVLAN];
	struct nlattr *tb[XPON_IGMP_MVLAN_MAX + 1];
	u8 op;
	int ret;

	if (!igmp)
		return -EINVAL;
	if (!na)
		return -EINVAL;

	ret = nla_parse_nested(tb, XPON_IGMP_MVLAN_MAX, na,
			       airoha_xpon_mvlan_policy, NULL);
	if (ret)
		return ret;

	if (!tb[XPON_IGMP_MVLAN_OP])
		return -EINVAL;
	op = nla_get_u8(tb[XPON_IGMP_MVLAN_OP]);

	if (op == AIROHA_XPON_IGMP_MVLAN_OP_COMMIT) {
		const u16 *vids = NULL;
		int n = 0;
		bool enable;

		if (!tb[XPON_IGMP_MVLAN_ENABLED])
			return -EINVAL;
		enable = nla_get_u8(tb[XPON_IGMP_MVLAN_ENABLED]) != 0;

		if (tb[XPON_IGMP_MVLAN_VIDS]) {
			const void *data = nla_data(tb[XPON_IGMP_MVLAN_VIDS]);
			int len = nla_len(tb[XPON_IGMP_MVLAN_VIDS]);

			if (len % sizeof(u16))
				return -EINVAL;
			vids = data;
			n = len / sizeof(u16);
		}

		spin_lock_bh(&igmp->fwd_lock);
		ret = igmp_mvlan_commit(igmp, vids, n, enable);
		spin_unlock_bh(&igmp->fwd_lock);

		if (!ret)
			igmp_hw_schedule_flush(igmp);
		return ret;
	}

	if (!tb[XPON_IGMP_MVLAN_VID])
		return -EINVAL;

	{
		u16 vid = nla_get_u16(tb[XPON_IGMP_MVLAN_VID]);

		spin_lock_bh(&igmp->fwd_lock);
		if (op == AIROHA_XPON_IGMP_MVLAN_OP_ADD)
			ret = igmp_mvlan_add(igmp, vid);
		else
			ret = igmp_mvlan_del(igmp, vid);
		spin_unlock_bh(&igmp->fwd_lock);
	}

	if (!ret)
		igmp_hw_schedule_flush(igmp);

	return ret;
}

int airoha_xpon_igmp_get_mvlan(struct airoha_xpon_igmp *igmp,
			       struct sk_buff *reply)
{
	int i;
	int ret;

	if (!igmp)
		return -EINVAL;

	spin_lock_bh(&igmp->fwd_lock);

	ret = nla_put_u8(reply, XPON_IGMP_MVLAN_ENABLED,
			 igmp->mvlan_enabled) ?:
	      nla_put_u8(reply, XPON_IGMP_MVLAN_STRICT,
			 igmp->mvlan_strict) ?:
	      nla_put_u8(reply, XPON_IGMP_MVLAN_ALLOW_UNTAGGED,
			 igmp->mvlan_allow_untagged) ?:
	      nla_put_u32(reply, XPON_IGMP_MVLAN_COUNT,
			  igmp_mvlan_count_locked(igmp)) ?:
	      nla_put_u64_64bit(reply, XPON_IGMP_MVLAN_ALLOW_CNT,
				atomic64_read(&igmp->mvlan_allow_cnt),
				XPON_IGMP_MVLAN_UNSPEC) ?:
	      nla_put_u64_64bit(reply, XPON_IGMP_MVLAN_DENY_CNT,
				atomic64_read(&igmp->mvlan_deny_cnt),
				XPON_IGMP_MVLAN_UNSPEC) ?:
	      nla_put_u64_64bit(reply, XPON_IGMP_MVLAN_LL_EXEMPT_CNT,
				atomic64_read(&igmp->mvlan_ll_exempt_cnt),
				XPON_IGMP_MVLAN_UNSPEC) ?:
	      nla_put_u64_64bit(reply, XPON_IGMP_MVLAN_COMMIT_CNT,
				atomic64_read(&igmp->mvlan_commit_cnt),
				XPON_IGMP_MVLAN_UNSPEC);
	if (ret)
		goto out;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_MVLAN; i++) {
		struct nlattr *entry;

		if (!igmp->mvlan[i].valid)
			continue;

		entry = nla_nest_start(reply, XPON_IGMP_MVLAN_ENTRY);
		if (!entry) {
			ret = -EMSGSIZE;
			goto out;
		}
		ret = nla_put_u16(reply, XPON_IGMP_MVLAN_VID,
				  igmp->mvlan[i].mvlan_id) ?:
		      nla_put_u8(reply, XPON_IGMP_MVLAN_PORT_MASK,
				 igmp->mvlan[i].port_mask);
		if (ret)
			goto out;
		nla_nest_end(reply, entry);
	}
	spin_unlock_bh(&igmp->fwd_lock);
	return 0;

out:
	spin_unlock_bh(&igmp->fwd_lock);
	return ret;
}

int airoha_xpon_igmp_get_fwdtable(struct airoha_xpon_igmp *igmp,
				  struct sk_buff *reply)
{
	struct airoha_xpon_igmp_fwd *fwd;
	struct nlattr *entries;
	int ret;

	if (!igmp)
		return -EINVAL;

	entries = nla_nest_start(reply, XPON_IGMP_FWD_ENTRIES);
	if (!entries)
		return -EMSGSIZE;

	rcu_read_lock();
	list_for_each_entry_rcu(fwd, &igmp->fwd_table, list) {
		struct nlattr *entry;
		int alen = (fwd->proto == 4) ? 4 : 16;

		entry = nla_nest_start(reply, XPON_IGMP_FWD_ENTRY);
		if (!entry) {
			ret = -EMSGSIZE;
			goto out;
		}
		ret = nla_put_u8(reply, XPON_IGMP_FWD_PROTO, fwd->proto) ?:
		      nla_put_u8(reply, XPON_IGMP_FWD_PORT, fwd->port) ?:
		      nla_put_u16(reply, XPON_IGMP_FWD_VID, fwd->vid) ?:
		      nla_put_u8(reply, XPON_IGMP_FWD_VER, fwd->igmp_ver);
		if (ret)
			goto out;
		ret = nla_put(reply, XPON_IGMP_FWD_GRP, alen, fwd->grp_addr);
		if (ret)
			goto out;
		nla_nest_end(reply, entry);
	}
	rcu_read_unlock();

	nla_nest_end(reply, entries);
	return 0;

out:
	rcu_read_unlock();
	return ret;
}

/* ---- Lifecycle ---- */

int airoha_xpon_igmp_create(struct airoha_xpon *xpon,
			    struct net_device *pon_netdev,
			    struct airoha_xpon_igmp **out)
{
	struct airoha_xpon_igmp *igmp;
	int i, ret;

	igmp = kzalloc(sizeof(*igmp), GFP_KERNEL);
	if (!igmp)
		return -ENOMEM;

	igmp->xpon = xpon;
	igmp->pon_netdev = pon_netdev;
	igmp->enabled = false;
	igmp->snooping = false;
	igmp->mld_snooping = false;
	igmp->mvlan_enabled = false;
	/* Fail-open by default; see the mvlan_strict comment in igmp.h. */
	igmp->mvlan_strict = false;
	igmp->mvlan_allow_untagged = true;
	igmp_mvlan_clear(igmp);
	atomic64_set(&igmp->mvlan_allow_cnt, 0);
	atomic64_set(&igmp->mvlan_deny_cnt, 0);
	atomic64_set(&igmp->mvlan_ll_exempt_cnt, 0);
	atomic64_set(&igmp->mvlan_commit_cnt, 0);
	igmp->fast_leave = false;
	igmp->debug_level = IGMP_DBG_ERROR;

	INIT_LIST_HEAD(&igmp->fwd_table);
	spin_lock_init(&igmp->fwd_lock);
	igmp->fwd_count = 0;

	for (i = 0; i < AIROHA_XPON_IGMP_MAX_PORTS; i++) {
		igmp->ports[i].proto_mask = DEFAULT_PROTO_MASK;
		igmp->ports[i].fast_leave = false;
		igmp->ports[i].robust_var = DEFAULT_ROBUSTNESS;
		igmp->ports[i].query_interval = DEFAULT_QUERY_INTERVAL;
		igmp->ports[i].query_max_resp = DEFAULT_QUERY_MAXRESP;
		igmp->ports[i].last_mem_interval = DEFAULT_LAST_MEM_INTERVAL;
		igmp->ports[i].max_group = DEFAULT_MAX_GROUP;
		INIT_LIST_HEAD(&igmp->ports[i].dyn_wl);
		INIT_LIST_HEAD(&igmp->ports[i].sta_wl);
	}

	timer_setup(&igmp->age_timer, igmp_fwd_expire, 0);
	INIT_WORK(&igmp->hw_update_work, igmp_hw_update_work);

	/* Register netfilter hook for both IPv4 and IPv6. */
	igmp->nf_hook.hook = igmp_nf_hook;
	igmp->nf_hook.dev = NULL;	/* all interfaces */
	igmp->nf_hook.priv = igmp;
	igmp->nf_hook.pf = NFPROTO_INET;
	igmp->nf_hook.hooknum = NF_INET_PRE_ROUTING;
	igmp->nf_hook.priority = NF_IP_PRI_FIRST + 1;

	ret = nf_register_net_hook(dev_net(pon_netdev), &igmp->nf_hook);
	if (ret) {
		igmp_err(igmp, "nf_register_net_hook failed: %d\n", ret);
		kfree(igmp);
		return ret;
	}

	*out = igmp;

	igmp_dbg(igmp, IGMP_DBG_TRACE, "IGMP/MLD snooping module created\n");
	return 0;
}

void airoha_xpon_igmp_destroy(struct airoha_xpon_igmp *igmp)
{
	struct airoha_xpon_igmp_wl *wl, *wl_tmp;
	int i;

	if (!igmp)
		return;

	nf_unregister_net_hook(dev_net(igmp->pon_netdev), &igmp->nf_hook);
	cancel_work_sync(&igmp->hw_update_work);
	timer_shutdown_sync(&igmp->age_timer);

	if (igmp->enabled)
		igmp_hw_clear_all(igmp);

	/* Drain forwarding table. */
	spin_lock_bh(&igmp->fwd_lock);
	igmp_fwd_flush_locked(igmp);
	spin_unlock_bh(&igmp->fwd_lock);
	synchronize_rcu();

	/* Drain whitelists. */
	for (i = 0; i < AIROHA_XPON_IGMP_MAX_PORTS; i++) {
		list_for_each_entry_safe(wl, wl_tmp, &igmp->ports[i].dyn_wl,
					 list) {
			list_del(&wl->list);
			timer_delete_sync(&wl->preview_timer);
			kfree(wl);
		}
		list_for_each_entry_safe(wl, wl_tmp, &igmp->ports[i].sta_wl,
					 list) {
			list_del(&wl->list);
			kfree(wl);
		}
	}

	kfree(igmp);
}

void airoha_xpon_igpm_on_mode_change(struct airoha_xpon_igmp *igmp,
				     int xpon_mode)
{
	if (!igmp)
		return;

	/*
	 * On PON mode change, flush all snooping state and hardware
	 * flows. The new mode's traffic will repopulate the table as
	 * IGMP/MLD reports arrive.
	 */
	if (igmp->enabled) {
		igmp_hw_schedule_flush(igmp);
	}
}
