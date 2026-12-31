// SPDX-License-Identifier: GPL-2.0-only
#include <crypto/skcipher.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#include "airoha-xpon-private.h"

int airoha_xpon_crypto_init(struct airoha_xpon *xpon)
{
	xpon->crypto.aes = crypto_alloc_sync_skcipher("ecb(aes)", 0, 0);
	if (IS_ERR(xpon->crypto.aes))
		return PTR_ERR(xpon->crypto.aes);
	return 0;
}

void airoha_xpon_crypto_cleanup(void *data)
{
	struct airoha_xpon *xpon = data;

	if (!IS_ERR_OR_NULL(xpon->crypto.aes))
		crypto_free_sync_skcipher(xpon->crypto.aes);
	xpon->crypto.aes = NULL;
}

static int airoha_xpon_key_generate(struct airoha_xpon *xpon, u32 type)
{
	u32 status;
	int ret;

	/* INT_STATUS[20] is a W1C completion bit owned by this KEY_GEN transaction. */
	airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS,
	                   AIROHA_XGPON_INT_KEY_CAL_DONE);
	airoha_xgpon_write(xpon, AIROHA_XGPON_KEY_GEN, type);
	xpon->crypto.generation_runs++;
	ret = readl_poll_timeout_atomic(
		xpon->xgpon_base + AIROHA_XGPON_INT_STATUS, status,
		status & AIROHA_XGPON_INT_KEY_CAL_DONE, 1, 100);
	if (ret) {
		xpon->crypto.generation_failed_type = type;
		return ret;
	}

	airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS,
	                   AIROHA_XGPON_INT_KEY_CAL_DONE);
	return 0;
}

static void airoha_xpon_copy_key_words(struct airoha_xpon *xpon, u32 source,
                                       u32 destination)
{
	unsigned int i;

	/* Key banks use the raw 32-bit MAC register representation. */
	for (i = 0; i < 4; i++)
		airoha_xgpon_write(xpon, destination + i * sizeof(u32),
		                   airoha_xgpon_read(xpon,
		                                     source + i * sizeof(u32)));
}

int airoha_xpon_program_activation_keys(struct airoha_xpon *xpon)
{
	static const u32 default_msk[4] = {
		0xb5d432eb,
		0x538bb1b4,
		0xe95e6ee3,
		0x2437be54,
	};
	unsigned int i;
	int ret;

	/* Group 1 holds default MSK/PIK; group 0 derives from Registration-ID
	 * and the PON Tag already installed by the profile handler.
	 */
	xpon->crypto.default_ploam_ik_programmed = false;
	xpon->crypto.activation_keys_programmed = false;
	xpon->crypto.o4_key_switch_observed = false;
	xpon->crypto.generation_failed_type = 0;

	for (i = 0; i < ARRAY_SIZE(default_msk); i++)
		airoha_xgpon_write(xpon, AIROHA_XGPON_MSK_0 + i * 4,
		                   default_msk[i]);

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_SK);
	if (ret)
		goto fail;
	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_OMCI_IK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0,
	                           AIROHA_XGPON_OIK1_0);

	for (i = 0; i < 4; i++)
		airoha_xgpon_write(xpon, AIROHA_XGPON_PIK1_0 + i * 4,
		                   0x55555555);
	xpon->crypto.default_ploam_ik_programmed = true;

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_KEK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0,
	                           AIROHA_XGPON_KEK1_0);

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_REGMSK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_REGMSK_0,
	                           AIROHA_XGPON_MSK_0);
	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_SK);
	if (ret)
		goto fail;
	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_OMCI_IK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0,
	                           AIROHA_XGPON_OIK0_0);
	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_PLOAM_IK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0,
	                           AIROHA_XGPON_PIK0_0);
	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_KEK);
	if (ret)
		goto fail;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0,
	                           AIROHA_XGPON_KEK0_0);

	/* O2/O3 use group 1; the MAC selects group 0 at O4. */
	airoha_xgpon_write(xpon, AIROHA_XGPON_SW_SET_KIDX,
	                   AIROHA_XGPON_SW_SET_PIK_ENABLE |
	                           AIROHA_XGPON_SW_SET_PIK_INDEX |
	                           AIROHA_XGPON_SW_SET_OIK_ENABLE |
	                           AIROHA_XGPON_SW_SET_OIK_INDEX);
	xpon->crypto.activation_pon_tag0 =
		airoha_xgpon_read(xpon, AIROHA_XGPON_PON_TAG_0);
	xpon->crypto.activation_pon_tag1 =
		airoha_xgpon_read(xpon, AIROHA_XGPON_PON_TAG_1);
	xpon->crypto.activation_keys_programmed = true;
	dev_info(
		xpon->dev,
		"XG-PON activation key groups generated: PON-Tag=%08x%08x, group1 active; hardware switches to group0 in O4\n",
		xpon->crypto.activation_pon_tag1,
		xpon->crypto.activation_pon_tag0);
	return 0;

fail:
	dev_err(xpon->dev,
	        "XG-PON activation key generation timed out: type=0x%x ret=%d; upstream remains disabled\n",
	        xpon->crypto.generation_failed_type, ret);
	return ret;
}

static void airoha_xpon_read_key_bytes(struct airoha_xpon *xpon, u32 base,
                                       u8 key[16])
{
	unsigned int i;

	/* key0..key3 hold four logical big-endian words in reverse register order. */
	for (i = 0; i < 4; i++)
		put_unaligned_be32(airoha_xgpon_read(xpon, base + (3 - i) * 4),
		                   key + i * 4);
}

static void airoha_xpon_write_key_bytes(struct airoha_xpon *xpon, u32 base,
                                        const u8 key[16])
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		airoha_xgpon_write(xpon, base + i * 4,
		                   get_unaligned_be32(key + (3 - i) * 4));
}

int airoha_xpon_install_omci_msk(struct airoha_xpon *xpon, const u8 key[16])
{
	u32 key_index, destination, switch_value;
	bool next_oik1, next_pik1;
	int ret;

	lockdep_assert_held(&xpon->state_lock);
	lockdep_assert_held(&xpon->ploam_lock);

	/*
	 * The OLT uses the current integrity key for PLOAM after OMCI
	 * authentication. Switch OIK when MSK derivation completes, leaving the
	 * new PIK/KEK in the alternate group until PLOAM key activation.
	 */
	key_index = airoha_xgpon_read(xpon, AIROHA_XGPON_CUR_KIDX);
	next_oik1 = !(key_index & AIROHA_XGPON_CUR_OIK_INDEX);
	next_pik1 = !(key_index & AIROHA_XGPON_CUR_PIK_INDEX);
	airoha_xpon_write_key_bytes(xpon, AIROHA_XGPON_MSK_0, key);

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_SK);
	if (ret)
		return ret;

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_OMCI_IK);
	if (ret)
		return ret;
	destination = next_oik1 ? AIROHA_XGPON_OIK1_0 : AIROHA_XGPON_OIK0_0;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0, destination);

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_PLOAM_IK);
	if (ret)
		return ret;
	destination = next_pik1 ? AIROHA_XGPON_PIK1_0 : AIROHA_XGPON_PIK0_0;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0, destination);

	ret = airoha_xpon_key_generate(xpon, AIROHA_XGPON_KEY_GEN_KEK);
	if (ret)
		return ret;
	destination = next_pik1 ? AIROHA_XGPON_KEK1_0 : AIROHA_XGPON_KEK0_0;
	airoha_xpon_copy_key_words(xpon, AIROHA_XGPON_HW_GENK_0, destination);

	/* SW_SET_KIDX holds independent key-domain selectors; preserve the PIK
	 * and data-key selectors when changing the OIK index.
	 */
	switch_value = airoha_xgpon_read(xpon, AIROHA_XGPON_SW_SET_KIDX);
	switch_value &= ~(AIROHA_XGPON_SW_SET_OIK_INDEX |
	                  AIROHA_XGPON_SW_SET_OIK_ENABLE);
	if (next_oik1)
		switch_value |= AIROHA_XGPON_SW_SET_OIK_INDEX;
	switch_value |= AIROHA_XGPON_SW_SET_OIK_ENABLE;
	airoha_xgpon_write(xpon, AIROHA_XGPON_SW_SET_KIDX, switch_value);

	/* Raw OMCI TX descriptors carry the OIK index selected for this epoch. */
	airoha_xpon_update_omci_link(xpon);
	dev_info(
		xpon->dev,
		"OMCI enhanced-security MSK installed; OIK switched to group%u\n",
		next_oik1);
	return 0;
}

int airoha_xpon_aes_encrypt_block(struct airoha_xpon *xpon, const u8 key[16],
                                  const u8 input[16], u8 output[16])
{
	SYNC_SKCIPHER_REQUEST_ON_STACK(request, xpon->crypto.aes);
	struct scatterlist block;
	int ret;

	/* The AES bounce block gives the synchronous skcipher a direct-mapped input
	 * when the caller uses VMAP_STACK.
	 */
	ret = crypto_sync_skcipher_setkey(xpon->crypto.aes, key, 16);
	if (ret)
		return ret;

	memcpy(xpon->crypto.aes_block, input, sizeof(xpon->crypto.aes_block));
	sg_init_one(&block, xpon->crypto.aes_block,
	            sizeof(xpon->crypto.aes_block));
	skcipher_request_set_sync_tfm(request, xpon->crypto.aes);
	skcipher_request_set_callback(request, 0, NULL, NULL);
	skcipher_request_set_crypt(request, &block, &block,
	                           sizeof(xpon->crypto.aes_block), NULL);
	ret = crypto_skcipher_encrypt(request);
	if (!ret)
		memcpy(output, xpon->crypto.aes_block,
		       sizeof(xpon->crypto.aes_block));
	memzero_explicit(xpon->crypto.aes_block,
	                 sizeof(xpon->crypto.aes_block));
	skcipher_request_zero(request);
	return ret;
}

static void airoha_xpon_cmac_double(u8 output[16], const u8 input[16])
{
	u8 carry = 0;
	int i;

	/* RFC 4493 shifts a GF(2^128) bit string starting at input[0]'s MSB. */
	for (i = 15; i >= 0; i--) {
		u8 next = !!(input[i] & BIT(7));

		output[i] = input[i] << 1 | carry;
		carry = next;
	}
	if (input[0] & BIT(7))
		output[15] ^= 0x87;
}

int airoha_xpon_aes_cmac_32(struct airoha_xpon *xpon, const u8 key[16],
                            const u8 message[32], u8 digest[16])
{
	u8 block[16] = {}, k1[16], l[16], x[16] = {};
	unsigned int i;
	int ret;

	/* Key Confirm CMAC covers the data key and a fixed block constant. */
	ret = airoha_xpon_aes_encrypt_block(xpon, key, block, l);
	if (ret)
		goto out;
	airoha_xpon_cmac_double(k1, l);

	for (i = 0; i < 16; i++)
		block[i] = x[i] ^ message[i];
	ret = airoha_xpon_aes_encrypt_block(xpon, key, block, x);
	if (ret)
		goto out;

	for (i = 0; i < 16; i++)
		block[i] = x[i] ^ message[16 + i] ^ k1[i];
	ret = airoha_xpon_aes_encrypt_block(xpon, key, block, digest);

out:
	memzero_explicit(block, sizeof(block));
	memzero_explicit(k1, sizeof(k1));
	memzero_explicit(l, sizeof(l));
	memzero_explicit(x, sizeof(x));
	return ret;
}

int airoha_xpon_get_active_kek(struct airoha_xpon *xpon, u8 kek[16])
{
	u32 key_index = airoha_xgpon_read(xpon, AIROHA_XGPON_CUR_KIDX);
	bool pik1 = !!(key_index & AIROHA_XGPON_CUR_PIK_INDEX);

	/*
	 * KEK and PIK share a hardware group selector for PLOAM Key_Control.
	 * OMCI authentication switches OIK earlier, so the PIK selector identifies
	 * the current KEK group.
	 */
	airoha_xpon_read_key_bytes(
		xpon, pik1 ? AIROHA_XGPON_KEK1_0 : AIROHA_XGPON_KEK0_0, kek);
	return 0;
}

int airoha_xpon_program_data_key(struct airoha_xpon *xpon, u8 index,
                                 const u8 key[16])
{
	u32 base;

	if (index == 1)
		base = AIROHA_XGPON_AES_UC_IDX0_KEY0;
	else if (index == 2)
		base = AIROHA_XGPON_AES_UC_IDX1_KEY0;
	else
		return -EINVAL;

	airoha_xpon_write_key_bytes(xpon, base, key);
	return 0;
}

int airoha_xpon_set_data_key_rx_valid(struct airoha_xpon *xpon, u8 index)
{
	u32 valid;

	if (index == 1)
		valid = AIROHA_XGPON_DS_AES_UC_IDX0_VALID;
	else if (index == 2)
		valid = AIROHA_XGPON_DS_AES_UC_IDX1_VALID;
	else
		return -EINVAL;

	airoha_xgpon_update_bits(xpon, AIROHA_XGPON_DS_AES_KEY_VLD, valid,
	                         valid);
	return 0;
}

/**
 * airoha_xpon_get_active_kek_slot - return the active KEK group index (0 or 1)
 *
 * The vendor (EcoNet) uses this to select between GPON_CMAC_KEK_IDX0 and
 * GPON_CMAC_KEK_IDX1 when programming the CMAC0 hardware engine for the
 * Key_Control confirm path. It mirrors airoha_xpon_get_active_kek() but
 * returns only the slot number so callers can route hardware CMAC requests.
 */
u8 airoha_xpon_get_active_kek_slot(struct airoha_xpon *xpon)
{
	u32 key_index = airoha_xgpon_read(xpon, AIROHA_XGPON_CUR_KIDX);

	return (key_index & AIROHA_XGPON_CUR_PIK_INDEX) ? 1 : 0;
}

/**
 * cmac_hw_regs - per-engine register map for CMAC0 / CMAC1
 *
 * CMAC0 lives at SW0 (xgpon_base+0x0400..0x0414, vendor 0x5400-0x5000)
 * CMAC1 lives at SW1 (xgpon_base+0x0420..0x0434, vendor 0x5420-0x5000)
 * The register layout is identical; only the base offset and INT bit differ.
 */
struct cmac_hw_regs {
	u32 encstart, maddr, raddr, kaddr, enclen, encinfo;
	u32 int_mic_done;
};

static const struct cmac_hw_regs cmac_hw_regmap[2] = {
	[0] = {
		.encstart   = AIROHA_XGPON_SW0_ENCSTART,
		.maddr      = AIROHA_XGPON_SW0_MADDR,
		.raddr      = AIROHA_XGPON_SW0_RADDR,
		.kaddr      = AIROHA_XGPON_SW0_KADDR,
		.enclen     = AIROHA_XGPON_SW0_ENCLEN,
		.encinfo    = AIROHA_XGPON_SW0_ENCINFO,
		.int_mic_done = AIROHA_XGPON_INT_SW0_MIC_DONE,
	},
	[1] = {
		.encstart   = AIROHA_XGPON_SW1_ENCSTART,
		.maddr      = AIROHA_XGPON_SW1_MADDR,
		.raddr      = AIROHA_XGPON_SW1_RADDR,
		.kaddr      = AIROHA_XGPON_SW1_KADDR,
		.enclen     = AIROHA_XGPON_SW1_ENCLEN,
		.encinfo    = AIROHA_XGPON_SW1_ENCINFO,
		.int_mic_done = AIROHA_XGPON_INT_SW1_MIC_DONE,
	},
};

/**
 * airoha_xpon_cmac_hw - hardware AES-CMAC via CMAC0 or CMAC1 engine
 *
 * @engine:       0 = CMAC0, 1 = CMAC1
 * @xpon:         driver context
 * @result:       16-byte digest (OUT)
 * @msg:          input message (IN)
 * @msg_len:      message length in bytes
 * @result_len:   expected digest length (vendor convention uses 16 or 5)
 * @key_idx:      CMAC key-index enum (KEK/PIK/OMCI slot, or NORMAL_ENCRYPT=7)
 * @pad_dir:      CMAC pad direction (NORMAL/UPSTREAM/DOWNSTREAM)
 * @key_phys:     physical address of key buffer for NORMAL_ENCRYPT mode,
 *                0 if key is pre-programmed in a CMAC bank
 *
 * Uses coherent-DMA physical addresses for both @msg and @result.
 * On completion, hardware writes @result_len bytes and sets
 * result[result_len-1] == 1 as its done flag.
 */
static int airoha_xpon_cmac_hw(int engine, struct airoha_xpon *xpon,
			       u8 *result, const u8 *msg, size_t msg_len,
			       size_t result_len, u8 key_idx, u8 pad_dir,
			       dma_addr_t key_phys)
{
	dma_addr_t msg_phys = 0, res_phys = 0;
	u8 *msg_dma = NULL, *res_dma = NULL;
	const struct cmac_hw_regs *r;
	u32 v;
	int ret, i;

	if (engine > 1 || msg_len == 0 || !result || !msg ||
	    result_len == 0 || result_len > 16 || key_idx > 7 || pad_dir > 2)
		return -EINVAL;

	r = &cmac_hw_regmap[engine];

	msg_dma = dma_alloc_coherent(xpon->dev, msg_len, &msg_phys, GFP_ATOMIC);
	res_dma = dma_alloc_coherent(xpon->dev, result_len, &res_phys, GFP_ATOMIC);
	if (!msg_dma || !res_dma) {
		ret = -ENOMEM;
		goto out_free;
	}

	memcpy(msg_dma, msg, msg_len);
	memset(res_dma, 0, result_len);

	/* Program CMAC engine. */
	v = airoha_xgpon_read(xpon, r->encinfo);
	v &= ~(AIROHA_XGPON_SW0_ENCKIDX_MASK | AIROHA_XGPON_SW0_ENCDIC_MASK);
	v |= ((u32)key_idx << AIROHA_XGPON_SW0_ENCKIDX_SHIFT) |
	     ((u32)pad_dir & AIROHA_XGPON_SW0_ENCDIC_MASK);
	airoha_xgpon_write(xpon, r->encinfo, v);

	airoha_xgpon_write(xpon, r->enclen,
			   ((u32)result_len << AIROHA_XGPON_SW0_RDTLEN_SHIFT) |
			   ((u32)msg_len & AIROHA_XGPON_SW0_MDTLEN_MASK));
	airoha_xgpon_write(xpon, r->maddr, msg_phys);
	airoha_xgpon_write(xpon, r->raddr, res_phys);
	if (key_phys)
		airoha_xgpon_write(xpon, r->kaddr, key_phys);

	/* Clear any stale completion, then trigger. */
	airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS, r->int_mic_done);
	airoha_xgpon_write(xpon, r->encstart, BIT(0));

	ret = readl_poll_timeout_atomic(
		xpon->xgpon_base + AIROHA_XGPON_INT_STATUS, v,
		v & r->int_mic_done, 1, 3000);
	if (ret) {
		dev_warn(xpon->dev, "CMAC%d: INT done timeout\n", engine);
		goto out_free;
	}
	airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS, r->int_mic_done);

	/* Wait for DMA writeback. */
	for (i = 0; i < 3000; i++) {
		if (res_dma[result_len - 1] == 1) {
			memcpy(result, res_dma, result_len);
			ret = 0;
			goto out_free;
		}
		udelay(1);
	}
	ret = -ETIMEDOUT;
	dev_warn(xpon->dev, "CMAC%d: result DMA writeback timeout\n", engine);

out_free:
	if (msg_dma)
		dma_free_coherent(xpon->dev, msg_len, msg_dma, msg_phys);
	if (res_dma)
		dma_free_coherent(xpon->dev, result_len, res_dma, res_phys);
	return ret;
}

/** CMAC0 wrapper: pre-programmed KEK bank for Key_Control confirm path. */
int airoha_xpon_cmac0_hw(struct airoha_xpon *xpon, u8 *result,
			 const u8 *msg, size_t msg_len, u8 kek_slot)
{
	u8 key_idx = kek_slot ?
		     AIROHA_XGPON_CMAC_KEK_IDX1 :
		     AIROHA_XGPON_CMAC_KEK_IDX0;
	return airoha_xpon_cmac_hw(0, xpon, result, msg, msg_len, 16,
				   key_idx, AIROHA_XGPON_CMAC_NORMAL, 0);
}

/** CMAC1 wrapper: generic.  Caller picks engine, key, direction. */
int airoha_xpon_cmac1_hw(struct airoha_xpon *xpon, u8 *result,
			 const u8 *msg, size_t msg_len,
			 u8 result_len, u8 key_idx, u8 pad_dir)
{
	return airoha_xpon_cmac_hw(1, xpon, result, msg, msg_len,
				   result_len, key_idx, pad_dir, 0);
}

int airoha_xpon_activate_data_key(struct airoha_xpon *xpon, u8 index)
{
	bool upstream_enabled;
	u32 status, value;
	int ret;

	if (index != 1 && index != 2)
		return -EINVAL;

	value = airoha_xgpon_read(xpon, AIROHA_XGPON_US_AES_KEY_CTRL);
	upstream_enabled = value & AIROHA_XGPON_US_AES_KEY_VALID;
	if (upstream_enabled)
		airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS,
		                   AIROHA_XGPON_INT_AES_KEY_SWITCH_DONE);

	value &= ~AIROHA_XGPON_US_AES_KEY_INDEX;
	if (index == 2)
		value |= AIROHA_XGPON_US_AES_KEY_INDEX;
	airoha_xgpon_write(xpon, AIROHA_XGPON_US_AES_KEY_CTRL, value);

	/* An inactive upstream cipher need not signal a switch. The downstream
	 * key is already valid, so its PLOAM confirmation can proceed.
	 */
	if (!upstream_enabled)
		return 0;

	ret = readl_poll_timeout_atomic(
		xpon->xgpon_base + AIROHA_XGPON_INT_STATUS, status,
		status & AIROHA_XGPON_INT_AES_KEY_SWITCH_DONE, 1, 3000);
	if (ret)
		return ret;

	airoha_xgpon_write(xpon, AIROHA_XGPON_INT_STATUS,
	                   AIROHA_XGPON_INT_AES_KEY_SWITCH_DONE);
	return 0;
}

void airoha_xpon_reset_data_key_exchange(struct airoha_xpon *xpon)
{
	unsigned int i;

	/* An invalid ONU-ID or EqD invalidates the active data key. */
	airoha_xgpon_update_bits(xpon, AIROHA_XGPON_US_AES_KEY_CTRL,
	                         AIROHA_XGPON_US_AES_KEY_VALID, 0);
	airoha_xgpon_update_bits(xpon, AIROHA_XGPON_DS_AES_KEY_VLD,
	                         AIROHA_XGPON_DS_AES_UC_VALID_MASK, 0);
	for (i = 0; i < 4; i++) {
		airoha_xgpon_write(xpon, AIROHA_XGPON_AES_UC_IDX0_KEY0 + i * 4,
		                   0);
		airoha_xgpon_write(xpon, AIROHA_XGPON_AES_UC_IDX1_KEY0 + i * 4,
		                   0);
	}
	memzero_explicit(xpon->crypto.data_keys,
	                 sizeof(xpon->crypto.data_keys));
	memzero_explicit(xpon->crypto.encrypted_data_key,
	                 sizeof(xpon->crypto.encrypted_data_key));
	memzero_explicit(xpon->crypto.key_confirm_digest,
	                 sizeof(xpon->crypto.key_confirm_digest));
	xpon->crypto.pending_data_key_index = 0;
	xpon->crypto.active_data_key_index = 0;
	xpon->crypto.exchange_state = AIROHA_XGPON_KEY_IDLE;
}
