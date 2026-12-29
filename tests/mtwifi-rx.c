/* Host fixtures. driver.h is extracted from the patched vendor tree. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define CONFIG_AP_SUPPORT
#define TRUE 1
#define FALSE 0
#define READ_ONCE(x) (x)
#define VOID void
#define IFNAMSIZ 16
#define WDEV_TYPE_AP 1
#define DBDC_BAND_NUM 2
#define MAX_BEACON_NUM 32
#define atomic_long_inc(p) ((void)atomic_fetch_add(p, 1))
#define atomic_long_add(n, p) ((void)atomic_fetch_add(p, n))
#define atomic_long_read(p) atomic_load(p)
#define os_snprintf_error(size, n) ((n) < 0 || (size_t)(n) >= (size))
#define copy_to_user(to, from, n) (memcpy(to, from, n), 0)
static unsigned released, dropped;
#define RELEASE_NDIS_PACKET(...) ((void)++released)
#define TXRX_STAT_SUPPORT
#define IS_ENTRY_CLIENT(p) 1
#define SST_ASSOC 1
#define INC_COUNTER64(...) ((void)++dropped)
#define MTWF_DBG(...) ((void)0)
#define NDIS_STATUS_FAILURE 1
#define rx_chk_duplicate_frame(ad, rx, wdev) ((rx)->duplicate)
#define rx_chk_amsdu_invalid_frame(ad, rx, wdev) ((rx)->invalid_amsdu)

typedef int INT;
typedef unsigned char BOOLEAN;
typedef char RTMP_STRING;
typedef unsigned long ULONG;
typedef atomic_long atomic_long_t;
#include "reasons.h"

struct netdev { char name[IFNAMSIZ]; };
struct wifi_dev {
	unsigned wdev_type, OmacIdx;
	struct netdev *if_dev;
	struct { unsigned WdevActive, BandIdx, OwnMacIdx; } DevInfo;
	struct wifi_dev_ops *wdev_ops;
};
typedef struct {
	struct wifi_dev wdev;
	atomic_long_t rx_fail[MT_RX_REASONS];
} BSS_STRUCT;
typedef struct {
	struct {
		unsigned BssidNum;
		BSS_STRUCT MBSSID[MAX_BEACON_NUM];
		struct mt_rx_band_stats rx_band[DBDC_BAND_NUM];
		atomic_long_t rx_invalid_band;
	} ApCfg;
} RTMP_ADAPTER;
typedef struct {
	struct { char ifrn_name[IFNAMSIZ]; } ifr_ifrn;
	struct { struct { char *pointer; unsigned length; } data; } u;
} RTMP_IOCTL_INPUT_STRUCT;
typedef struct { unsigned FrDs, SubType; } FRAME_CONTROL;
typedef struct { unsigned U2M; } RXINFO_STRUC;
typedef struct { struct wifi_dev *wdev; BSS_STRUCT *pMbss; int Sst; } MAC_TABLE_ENTRY;
typedef struct {
	unsigned band, bss_idx;
	FRAME_CONTROL *FC;
	RXINFO_STRUC *pRxInfo;
	MAC_TABLE_ENTRY *peer;
	BOOLEAN denied, success, duplicate, invalid_amsdu;
} RX_BLK;
struct counters { unsigned rx_err_cnt, rx_drop_cnt; };

static MAC_TABLE_ENTRY *check_rx_pkt_allowed(RTMP_ADAPTER *ad, RX_BLK *rx, BOOLEAN *denied)
{
	*denied = rx->denied;
	return *denied ? NULL : rx->peer;
}

static int handle(RTMP_ADAPTER *ad, struct wifi_dev *wdev, RX_BLK *rx, MAC_TABLE_ENTRY *peer)
{
	return rx->success;
}

struct wifi_dev_ops {
	int (*ieee_802_3_data_rx)(RTMP_ADAPTER *, struct wifi_dev *, RX_BLK *, MAC_TABLE_ENTRY *);
	int (*ieee_802_11_data_rx)(RTMP_ADAPTER *, struct wifi_dev *, RX_BLK *, MAC_TABLE_ENTRY *);
};
#include "driver.h"

static RTMP_ADAPTER ad;
static BSS_STRUCT *slots = ad.ApCfg.MBSSID;
static struct wifi_dev_ops ops = {handle, handle};
static struct netdev devices[] = {{"ra0"}, {"ra1"}, {"rax0"}, {"rax1"}};

static void bind_ap(unsigned slot, unsigned band, unsigned omac)
{
	slots[slot].wdev = (struct wifi_dev){WDEV_TYPE_AP, omac, &devices[slot], {1, band, omac}, &ops};
}

static void *worker(void *opaque)
{
	RX_BLK rx = {.band = 1};
	for (int i = 0; i < 50000; i++)
		mt_rx_account(&ad, &rx, MT_RX_NO_PEER);
	return NULL;
}

int main(void)
{
	/* Two main APs share OMAC 0. Extended OMACs are not array indices. */
	ad.ApCfg.BssidNum = 4;
	bind_ap(0, 0, 0);
	bind_ap(1, 0, 17);
	bind_ap(2, 1, 0);
	bind_ap(3, 1, 17);
	FRAME_CONTROL fc = {0};
	RXINFO_STRUC info = {1};
	MAC_TABLE_ENTRY peer = {&slots[2].wdev, &slots[2], SST_ASSOC};
	RX_BLK rx = {.band = 1, .FC = &fc, .pRxInfo = &info};

	dev_rx_802_3_data_frm(&ad, &rx);
	rx.peer = &peer;
	rx.denied = 1;
	dev_rx_802_11_data_frm(&ad, &rx);
	rx.denied = 0;
	dev_rx_802_3_data_frm(&ad, &rx);
	dev_rx_802_11_data_frm(&ad, &rx);
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	warp_update(&peer, &(struct counters){7, 3});
	assert(mt_rx_total(&slots[2], MT_RX_WARP_ERR) == 12);
	assert(mt_rx_total(&slots[2], MT_RX_WARP_DROP) == 8);
	assert(mt_rx_total(&slots[0], MT_RX_WARP_ERR) == 0);

	char msg[1024];
	RTMP_IOCTL_INPUT_STRUCT req = {.ifr_ifrn = {"rax0"}, .u.data.pointer = msg};
	assert(!mt_show_rx_errors(&ad, "invalid", &req));
	assert(mt_show_rx_errors(&ad, NULL, &req));
	assert(req.u.data.length == strlen(msg) + 1);
	assert(strstr(msg, "band=1 omac=0 rx_errors=12\n"));
	assert(strstr(msg, "no_peer=1 denied=1 data_8023=1 data_80211=1 cipher=1 warp_err=7\n"));
	assert(strstr(msg, "warp_drop=3 "));
	strcpy(req.ifr_ifrn.ifrn_name, "ra0");
	assert(mt_show_rx_errors(&ad, NULL, &req) && strstr(msg, "rx_errors=0\n"));
	strcpy(req.ifr_ifrn.ifrn_name, "missing");
	assert(!mt_show_rx_errors(&ad, NULL, &req));

	rx.success = 1;
	dev_rx_802_3_data_frm(&ad, &rx);
	dev_rx_802_11_data_frm(&ad, &rx);
	rx.success = 0;
	fc.SubType = 4;
	dev_rx_802_11_data_frm(&ad, &rx);
	fc.SubType = 0;
	fc.FrDs = 1;
	dev_rx_802_3_data_frm(&ad, &rx);
	fc.FrDs = 0;
	info.U2M = 0;
	dev_rx_802_11_data_frm(&ad, &rx);
	assert(mt_rx_total(&slots[2], MT_RX_WARP_ERR) == 12);

	rx.bss_idx = 17;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	assert(mt_rx_total(&slots[3], MT_RX_WARP_ERR) == 1);
	rx.band = 0;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	assert(mt_rx_total(&slots[1], MT_RX_WARP_ERR) == 1);
	rx.bss_idx = 0;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	assert(mt_rx_total(&slots[0], MT_RX_WARP_ERR) == 1);

	rx.band = 1;
	bind_ap(3, 1, 0);
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	assert(ad.ApCfg.rx_band[1].ambiguous == 1);
	bind_ap(3, 1, 17);
	slots[2].wdev.DevInfo.WdevActive = 0;
	strcpy(req.ifr_ifrn.ifrn_name, "rax0");
	assert(!mt_show_rx_errors(&ad, NULL, &req));
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	bind_ap(2, 1, 0);
	rx.bss_idx = 15;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	rx.bss_idx = 63;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	rx.bss_idx = 0;
	ad.ApCfg.BssidNum = MAX_BEACON_NUM + 1;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	ad.ApCfg.BssidNum = 4;
	slots[2].wdev.DevInfo.OwnMacIdx = 1;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	bind_ap(2, 1, 0);
	slots[2].wdev.wdev_type = 2;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	bind_ap(2, 1, 0);
	slots[2].wdev.if_dev = NULL;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	bind_ap(2, 1, 0);
	assert(ad.ApCfg.rx_band[1].unmapped == 7);
	rx.band = 2;
	mt_rx_account(&ad, &rx, MT_RX_CIPHER);
	assert(ad.ApCfg.rx_invalid_band == 1);
	assert(mt_rx_total(&slots[2], MT_RX_WARP_ERR) == 12);

	assert(mt_show_rx_errors(&ad, NULL, &req));
	assert(strstr(msg, "band_unmapped=7 band_ambiguous=1"));
	assert(strstr(msg, "invalid_band=1"));
	pthread_t threads[4];
	for (int i = 0; i < 4; i++)
		assert(!pthread_create(&threads[i], NULL, worker, NULL));
	for (int i = 0; i < 4; i++)
		assert(!pthread_join(threads[i], NULL));
	assert(mt_rx_total(&slots[2], MT_RX_WARP_ERR) == 200012);
	assert(mt_rx_total(&slots[0], MT_RX_WARP_ERR) == 1);
	/* Exercise the real AP rejection branches, including their precedence.
	 * Both radios use OMAC zero. Every rejected packet is freed once. */
	ops.ieee_802_3_data_rx = ap_checks;
	info.U2M = 1;
	for (unsigned band = 0; band < 2; band++) {
		BSS_STRUCT *bss = &slots[2 * band];
		ULONG errors = mt_rx_total(bss, MT_RX_WARP_ERR);
		ULONG drops = mt_rx_total(bss, MT_RX_WARP_DROP);
		ULONG other = mt_rx_total(&slots[2 - 2 * band], MT_RX_WARP_ERR);
		peer.wdev = &bss->wdev;
		peer.pMbss = bss;
		rx.band = band;
		released = dropped = 0;
		for (unsigned subtype = 0; subtype < 16; subtype++) {
			fc.SubType = subtype;
			dev_rx_802_3_data_frm(&ad, &rx);
		}
		assert(released == 8 && dropped == 0);
		assert(bss->rx_fail[MT_RX_8023_NODATA] == 8);
		assert(mt_rx_total(bss, MT_RX_WARP_ERR) == errors);
		assert(mt_rx_total(bss, MT_RX_WARP_DROP) == drops);
		fc.SubType = 12;
		rx.duplicate = rx.invalid_amsdu = 1;
		dev_rx_802_3_data_frm(&ad, &rx);
		rx.duplicate = 0;
		dev_rx_802_3_data_frm(&ad, &rx);
		rx.invalid_amsdu = 0;
		assert(released == 10 && dropped == 2);
		assert(bss->rx_fail[MT_RX_8023_DUP] == 1);
		assert(bss->rx_fail[MT_RX_8023_AMSDU] == 1);
		assert(mt_rx_total(bss, MT_RX_WARP_ERR) == errors + 2);
		assert(mt_rx_total(bss, MT_RX_WARP_DROP) == drops + 2);
		assert(mt_rx_total(&slots[2 - 2 * band], MT_RX_WARP_ERR) == other);
		strcpy(req.ifr_ifrn.ifrn_name, bss->wdev.if_dev->name);
		assert(mt_show_rx_errors(&ad, NULL, &req));
		assert(strstr(msg, band ? "data_8023=3 " : "data_8023=2 "));
		assert(strstr(msg, "dup_8023=1 invalid_amsdu_8023=1 "));
		assert(strstr(msg, band ? "other_8023=1 nodata_8023=8" : "other_8023=0 nodata_8023=8"));
		rx.denied = 1;
		dev_rx_802_3_data_frm(&ad, &rx);
		rx.denied = 0;
		assert(mt_rx_total(bss, MT_RX_WARP_ERR) == errors + 3);
	}
	/* All counters must fit the private ioctl buffer even at ULONG_MAX. */
	for (int i = 0; i < MT_RX_REASONS; i++)
		atomic_store(&slots[2].rx_fail[i], -1);
	ad.ApCfg.rx_band[1].unmapped = ad.ApCfg.rx_band[1].ambiguous = -1;
	ad.ApCfg.rx_band[1].icv = ad.ApCfg.rx_band[1].mic = -1;
	ad.ApCfg.rx_invalid_band = -1;
	assert(mt_show_rx_errors(&ad, NULL, &req));
	assert(req.u.data.length == strlen(msg) + 1 && req.u.data.length <= sizeof(msg));
	assert(strstr(msg, "nodata_8023="));
	puts("PASS mtwifi RX attribution, reasons, filters, reporting and 200000 concurrent increments");
	return 0;
}
