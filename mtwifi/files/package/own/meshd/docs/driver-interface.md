# mt_wifi 7.6.7.3 驅動程式介面：自製 EasyMesh daemon 用

日期：2026-12-25。對象：Nokia EA0326GMP（MT7981，kernel 6.12.122，mt_wifi 7.6.7.3，ra0/rax0/apcli0/apclix0）。

## 0. 來源、證據等級、授權

- 行號基準：`G:/hinetspeed/mtk-wifi-src/our-driver-patched/mt_wifi/`（tarball `mt79xx_20250408-705eb4.tar.xz`，SHA-256 與我們的 PKG_HASH 相同，再套上 repo 內全部 65 個 `patches-7673`）。本文路徑都省略這個前綴。
- `resolved/` 是依我們實際編譯旗標把未啟用的 `#if` 區塊清空的副本，行號相同。結論都以它為準。
- 結構大小與 offset：用標頭定義以 gcc 編譯實算（`scratch/sizes/`，64-bit、`-mno-ms-bitfields`），不是目測。little-endian。
- 標記：**[碼]** 讀原始碼得到；**[機]** 在實機唯讀確認；**[推]** 由程式碼推論，未實測。除了 2.8 節的 `SiteSurvey`，沒有任何一條「設定」類操作在實機上執行過。
- 沒有下載或開啟 mapd、wapp、1905daemon、libmapd。**需揭露**：驅動程式本身含 `embedded/wapp/wapp.c` 與 `embedded/include/wapp/wapp_cmm_type.h`，後者註明由驅動與 wapp 共用。它們是我們編譯的 kernel driver 的一部分，本文的 WAPP 結構來自這裡。
- repo 內另有 `ea0326gmp/mesh/`，我只列了檔名，沒有讀內容。
- 驅動授權標頭（原文）：

> Copyright (c) [2020], MediaTek Inc. All rights reserved. This software/firmware and related documentation ("MediaTek Software") are protected under relevant copyright laws. The information contained herein is confidential and proprietary to MediaTek Inc. and/or its licensors. Except as otherwise provided in the applicable licensing terms with MediaTek Inc. and/or its licensors, any reproduction, modification, use or disclosure of MediaTek Software, and information contained herein, in whole or in part, shall be strictly prohibited.

  文字同時限制「information contained herein」的揭露。要公開 daemon 原始碼或本文件前，應先做授權判斷。能走 iwpriv／標準介面的就別用私有結構，可減少這個風險。

### 公開來源中最新的版本

| 來源 | MT7981/7986 驅動版本 |
|---|---|
| hanwckf/immortalwrt-mt798x `openwrt-21.02` | 7.6.7.3，`mt79xx_20250408-705eb4`（另保留 7.6.6.1、7.6.7.2） |
| chasey-dev/immortalwrt-mt798x-rebase `25.12` | 7.6.7.3，同檔名、同 PKG_HASH；修補檔名單與我們相同（65 個，只比檔名）；預設 MT7981 韌體 20261117，與我們相同 |
| padavanonly/immortalwrt-mt798x-6.6 | 7.6.6.1（較舊） |
| chasey-dev `25.12-dev-wifi7` | `mt7993_20250613-415824`：日期較新，但只支援 MT7990/7992/7993 |
| MediaTek 官方 feed 的 GitHub 庫 `mediatek/mtk-openwrt-feeds`（分支 git01） | 檔案樹內沒有 mt_wifi 驅動原始碼 |
| git01.mediatek.com | 需登入（HTTP 401／登入頁），**無法查證** |

結論：公開可得、支援 MT7981 的最新版就是我們這一版，因此沒有建立 `latest/`。GitHub 搜尋 7.6.7.4 與 mt79xx_2026 無結果，但搜尋不保證完整。

## 1. 建置選項（問題 a）

依 `our-tree/defconfig/mt7981-ax3000.config:272-375` 與實際 build.config，用 `os/linux/Makefile.mt_wifi_ap` 求值；模組符號已在實機 kallsyms 對照 **[機]**。

| 功能 | 狀態 | Makefile 行 |
|---|---|---|
| MAP_SUPPORT，展開為 CONFIG_MAP_SUPPORT、A4_CONN、ROUTING_TAB_SUPPORT、WAPP_SUPPORT、MAP_BL_SUPPORT | 開 | 590-618 |
| MAP_R2、MAP_TS_TRAFFIC_SUPPORT（VLAN 流量分離） | 開 | 590-618 |
| MAP_R3、DPP_SUPPORT、DPP_R2_SUPPORT | 開 | 590-618 |
| WSC AP／STA／V2（WPS） | 開 | 391-418 |
| DOT11K_RRM_SUPPORT、CONFIG_DOT11V_WNM（BTM）、INTERWORKING | 開 | 510-512、548-576 |
| APCLI、MBSS、WDS、DOT11R_FT、AIR_MONITOR、OFFCHANNEL_SCAN、DBDC、WARP_V2、WHNAT | 開 | 1025-1036 等 |
| CFG80211（nl80211、hostapd 路徑） | **關**；實機 `iw` 回報沒有 nl80211 **[機]** | 825-870 |
| MWDS | **關**，不影響：A4_CONN 由 MAP_SUPPORT 帶入 | 1192-1209 |
| MBO、BAND_STEERING、PASSPOINT、MAC_REPEATER、EVENT_NOTIFIER、MAP_R4 | 關（.dat 的 MboSupport=1 沒有對應程式碼） | 583-588 |

實機目前 `MapMode=0`、`MapEnable=0`、`RRMEnable=1`、`WscConfMode=0`、`ApCliEnable=0`、`IEEE80211H`=0（2.4G）／1（5G）**[機]**。即功能已編入但未啟用。

## 2. 傳輸方式（問題 b）

### 2.1 ioctl
- `ioctl(AF_INET DGRAM socket, cmd, struct iwreq)`。基底 0x8BE0（`include/os/rt_os.h:43-142`，數值已由實機 iwpriv 清單確認 **[機]**）。

| cmd | 用途 |
|---|---|
| 0x8BE1 RT_PRIV_IOCTL | OID；`u.data.pointer`、`u.data.length`(u16)、`u.data.flags`=OID |
| 0x8BE2 | `iwpriv set KEY=VALUE` |
| 0x8BF1 | `iwpriv show` |
| 0x8BED | get_site_survey（見 2.8） |
| 0x8BEF／0x8BFF | 站台表 文字／二進位（iwinfo 用後者） |
| 0x8BFD | get_driverinfo |

- **寫入 OID = 編號 | 0x8000**（`embedded/include/oid.h:116`）。分派：`os/linux/ap_ioctl.c:876-890` → `embedded/ap/ap_cfg.c:25260`。
- 介面 down 時回 -ENETDOWN，例外是 BSS_START 與國碼（`ap_cfg.c:30323-30374`）。
- handler 多半不檢查長度，會讀超過 buffer；**一律送完整且清零的結構**。驅動內沒看到 `capable()` 檢查。

### 2.2 事件
- `wireless_send_event(IWEVCUSTOM)`（`os/linux/rt_linux.c:1417-1445`）→ rtnetlink 群組 RTMGRP_LINK，RTM_NEWLINK，屬性 IFLA_WIRELESS。
- 64-bit 串流格式（依 kernel wext 規則 **[推]**）：len u16、cmd u16=0x8C02、4 bytes 填充、length u16、flags u16=**OID**、4 bytes 填充、資料從 offset 16 開始。
- 單一事件上限 256 bytes；超過會被 kernel 丟掉。
- WAPP 事件一律掛在主介面 ra0（`pAd->net_dev`）發出，真正的 ifindex 在 payload 裡（`embedded/wapp/wapp.c:133-144`）。BTM 事件則掛在實際 BSS 上。
- **join、leave、query 回應的 event 變數在 stack 上未清零**，未填欄位是垃圾值（例 `wapp.c:970-994`：leave 只有 mac、is_APCLI、disassoc_reason 有效）。

### 2.3 WAPP 請求：OID 0x0647，寫入用 0x8647；回答以 0x0647 事件回來
`struct wapp_req`，packed，**420 bytes**（`wapp_cmm_type.h:1017-1038`）：

| offset | 型別 | 欄位 |
|---|---|---|
| 0 | u8 | req_id |
| 1 | u8 | data_len（驅動不用） |
| 2 | u32 | ifindex |
| 6 | u8[6] | mac |
| 12 | u32 | value |
| 16 | u8×2 | bssload 門檻 high、low |
| 18 | u8×3 | steer policy：policy、cu、rcpi |
| 21 | u8×3 | ap_config |
| 24 | 144 | WSC credential（§2.6） |
| 168 | 178 | scan_BH_ssids：u64 cookie、u8 頻道數、u8[32] 頻道、u8 ssid 數、4×{ssid,len}=34 bytes |
| 346 | — | SR 相關欄位，不需要 |

`struct wapp_event`，packed，**248 bytes**（:1040）：u8 len=246、u8 event_id、u32 ifindex、offset 6 起為 union。
沒有請求序號，請用 (event_id, ifindex, mac) 配對並設逾時。分派在 `wapp.c:3322-3520`。

常用請求 → 回應事件：

| req | 意義 | event |
|---|---|---|
| 1 | 裝置（**turnkey 模式下會把 apcli 停用**，`wapp.c:172-177`） | 1 |
| 2／3／5 | HT／VHT／misc 能力 | 2／3／5 |
| 4、8 | HE_CAP、CHN_LIST：沒有 handler | — |
| 21 | HECAP：handler 不回資料 | — |
| 6 | 單一站台（ifindex＋mac） | 6 |
| 7 | 全部站台，**不分介面** | 多個 6，最後一個 7 |
| 9 | operating class | 12 |
| 10 | BSS 資訊（含 PSK 明文） | 13 |
| 11 | AP metric | 14 |
| 12 | 頻道使用率 | 15 |
| 14／15 | BSS start／stop（`wapp.c:2078-2148`） | — |
| 16 | 功率百分比（value） | — |
| 18 | BSS load 門檻 | 越界時 24 |
| 20 | BSS load | 23 |
| 22／23 | STA／apcli RSSI | 29／33 |
| 24 | 掃描結果（每次最多 1 筆，重複呼叫） | 34 |
| 25 | 送 null frame 探測站台 | — |
| 26 | apcli WPS PBC | — |
| 27 | 設定要交給 backhaul STA 的 WPS credential | — |
| 28 | 限定 backhaul 掃描頻道／SSID | — |
| 30 | radio metric | 46 |

主動事件：8 join、9 leave、10 probe request、18 BH STA WPS 完成、20/21 beacon report／完成、25 BSS 狀態、26 換頻道、28 apcli 連線狀態、31 CSA、32 連線被拒、37 WSC credential 已收到（無資料）、42 雷達、44 CAC 結束、45 disassoc 統計、50 CAC 期間、73 換頻道（R3）、76 WPS 改了 AP 設定。

### 2.4 事件 payload（offset 相對於 union 起點）

| 結構（bytes） | 欄位 |
|---|---|
| dev_info（39） | 0 u32 ifindex；4 名稱[16]；20 mac；26 u8 類型；27 u8 radio(band)；28 u16 wireless mode；30 u64 不透明；38 u8 active |
| ht_cap（5） | tx_nss、rx_nss、sgi20、sgi40、ht40 |
| vht_cap（12） | tx_mcs[2]、rx_mcs[2]、tx_nss、rx_nss、sgi80、sgi160、vht160、vht8080、su_bf、mu_bf |
| he_cap（25） | mcs_len、mcs[12]、tx_nss、rx_nss、he8080、he160、su_bf、mu_bf、ul_mumimo、ul_mumimo_ofdma、dl_mumimo_ofdma、ul_ofdma、dl_ofdma、gi |
| wf6_cap_roles（77） | u8 role 數；2×38 bytes（與 he_cap 的前 24 bytes 相同，再加 14 個 u8），OID 0x09AA |
| misc_cap（4） | 最大站台數、最大 BSS 數、BSS 數、最大黑名單數 |
| op_class（241） | u8 n；16×{u8 class、u8 頻道數、u8 ch[13]} |
| bss_info（122） | 0 if_addr；6 bssid；12 ssid[33]；45 len；46 u8 map_role；47 u32 AKM bitmap；51 u32 cipher bitmap；55 key_len；56 key[65]；121 hidden |
| ap_metric（43） | 0 bssid；6 u8 cu(0–255)；7 ESPI[4][3]；19 u32×6：uc_tx、uc_rx、mc_tx、mc_rx、bc_tx、bc_rx（KiB） |
| radio_metric（8） | u8 noise（恒為 0）、u8 tx、u8 rx、u8 other、u32 edcca；0–255 |
| ch_util（1） | u8，0–255，1 秒窗（`wapp.c:75-131`） |
| client_info（95） | 見下 |
| probe_info（209） | 0 mac；6 u8 頻道；7 s8 rssi；8 u8 len；9 IE[200] |
| bcn_rpt（209） | 0 mac；6 u8 最後一段；7 u16 len；9 data[200] |
| bss_state（8） | u32 ifindex、u32 state |
| ch_change（6） | u32 ifindex、u8 頻道、u8 op class |
| apcli_assoc（10） | u32 ifindex、u32 state（0 斷／1 連）、s8 rssi、s8 對方支援 MAP。rssi 在 `wapp.c:1989-2008` 沒有填，不可信 |
| bssload（5） | u16 站台數、u8 使用率、u16 AAC |
| bssload 越界（7） | u32 ifindex、u8 high、u8 low、u8 目前值 |
| conn_reject（23） | u32 ifindex；4 sta；10 bssid；16 原因(3)；19 u16 status；21 u16 reason |
| bhsta（13） | mac、bssid、u8 對方支援 MAP |
| scan_bss（121） | 0 bssid；6 ch；7 中心頻道；8 s8 rssi；9 s8 snr；10 privacy；11 ssid_len；12 ssid[32]；44 u16 auth；46 u16 cipher；48 ht；53 vht；65 he；90 廠商 MAP IE 資訊；115 QBSS load(6) |

client_info：0 mac、6 bssid、12 u8 狀態、13 u16 關聯時間、15 u16 下行 Mbps、17 u16 上行 Mbps、19 s8 RSSI、20 u32 tx bytes、24 u32 rx bytes、28 u32 tx pkts、32 u32 rx pkts、36 tx 錯誤、40 rx 錯誤、44 重傳、48 u16 link_avail、50 u16 assoc_req_len、52/53 u8 steering 禁止、54 u8、55 u32 tx_tp、59 u32 rx_tp、63 能力位元（bw:2、phy:3、nss:2、btm:1、rrm:1、mbo:1）、65 HE nss、66 u32×4 最後 UL 速率、最後 DL 速率、util_rx、util_tx、82 u16 離線原因、84 u8 reassoc、85 u8 **is_APCLI（=已是 4-address 的 backhaul）**、86 tid 數、87 4×{tid, qsize}。
**錯誤數與重傳數恒為 0，link_avail 恒為 50**（`wapp.c:781-784`）。byte 計數為 32-bit 會繞回，且只有 MAP 啟用時才累加（`embedded/ap/ap_data.c:216`、`4278`）。

### 2.5 802.11v／802.11k

外層：`wnm_command`、`rrm_command` 都是 packed {u8 id、u32 body_len、body}（`oid.h:2165-2456`）。

| 動作 | OID（寫入） | body |
|---|---|---|
| BTM，raw 內容 | 0x8928 | {u32 ifindex、mac[6]、u32 len、data}，14 bytes 標頭；data 從 token 之後的 request mode 開始 |
| BTM，raw，可給 token／timeout | 0x894A id 5 | {u32 ifindex、mac、u8 token、u32 timeout 秒、u32 len、data}，19 bytes；總長 ≤1000 |
| BTM，給參數由驅動組包 | 0x894A id 6 | 67 bytes + n×18，n≤5。0 mac；6 token；7 mode；8 u16 disassoc timer；10 validity；11 u32 timeout；15 u64 TSF；23 u16 duration；25 url_len；26 url[40]；66 n。**長度必須完全相等**（`common/wnm.c:2604-2611`） |
| 開／關 BTM 能力 | 0x894A id 2 | body[0]：BTM 位元 |
| beacon request，raw | 0x894C id 3 | {u32 ifindex、u8 token≠0、mac、u32 len、data}，15 bytes；長度要相等（`common/rrm.c:1287-1364`） |
| beacon request，參數 | 0x894C id 5 | 141 bytes，見下 |
| neighbor report raw／參數 | 0x894C id 6／7 | 15 bytes 標頭／8 bytes 標頭（末尾 u8 n）+ n×18 |
| 由 daemon 回 neighbor request | 0x894C id 8 | u8 1=由 daemon 回 |

候選 AP（18 bytes）：channel、phytype、op class、u16 capinfo、bssid[6]、preference、is_ht、is_vht、reachability、security、key_scope、mobility。
beacon request 參數：0 mac；6 u16 重複次數；8 op class；9 channel；10 u16 random ms；12 u16 duration；14 bssid；20 mode(1 passive/2 active/3 table)；21 ssid_len；22 ssid[33]；55 u32 timeout 秒；59 條件；60 ref；61 detail；62 op class 數；63 op class[16]；79 頻道數；80 頻道[30]；110 request 數；111 request[30]。

回應事件：
- **BTM response：OID 0x093A**，{u32 ifindex、mac、u32 len、data}；data 在本版本**從 status code 開始**（不含 token，`wnm.c:1816-1821`），接著是 termination delay 與選用的 target BSSID。只有驅動仍記得這個 peer 的請求時才會送出（`wnm.c:1786-1800`）。
- BTM query：OID 0x0929，data 從 token 開始。
- beacon report：WAPP event 20/21（分段，每段 200 bytes），以及 OID 0x094D 整包（event id 1，{u8 token、u32 ifindex、mac、u32 len、data}）。後者 ifindex 寫死為 1，且大包會超過 256 bytes。**用 WAPP event 20/21**。
- BTM 能力預設為開：`WNMCtrlInit`（`wnm.c:3065-3109`）在讀 profile 之後執行且初值為 TRUE，因此 .dat 沒有 `WNMEnable` 也會開 **[推]**，且 `WNMEnable=0` 關不掉。RRM 由 `RRMEnable` 控制，實機已為 1。

### 2.6 WPS credential（144 bytes，非 packed，`wapp_cmm_type.h:798`）
0 u32 ssid_len；4 ssid[33]；1 byte 填充；38 u16 auth；40 u16 cipher；42 key[64]；106 u16 key_len；108 mac[6]；114 key index；115 bFromUPnP；116 u8 bss_role；117 u8 peer role；118 u16；120 u32×3；132 u32[3]。
auth bitmap：1 open、2 WPA-PSK、0x20 WPA2-PSK。在 wapp_req 中 credential 從 offset 24 開始。

### 2.7 iwpriv 名稱（`embedded/ap/ap_cfg.c` 命令表）

| 目的 | 命令 | 行 |
|---|---|---|
| MAP 模式 | `mapEnable=N`、`mapR2Enable`、`mapR3Enable` | 1634-1645 |
| BSS 角色 | `bhbss=0/1`、`fhbss=0/1`（下在 raX/raxX） | 1632-1633 |
| 頻道 | `Channel=N`；`MapChannel=頻道:要不要CAC:role` | 1106、1635 |
| VLAN 分離 | `ts_bh_primary_vid`、`ts_bh_primary_pcp`、`ts_bh_vid`、`ts_fh_vid`、`transparent_vid`、`mapTSEnable` | 1638-1651 |
| 黑名單 | `BlAdd`、`BlDel`、`BlShow`；`ACLAddEntry` | 1654-1656、1255 |
| 踢站台 | `DisConnectSta=mac` | 1316 |
| apcli | `ApCliEnable`、`ApCliSsid`、`ApCliBssid`、`ApCliAuthMode`、`ApCliEncrypType`、`ApCliWPAPSK`、`ApCliAutoConnect` | 1586-1702 |
| WPS | `WscConfMode`、`WscMode`、`WscGetConf`、`WscStop` | 1712-1718 |
| BTM（固定內容，無候選清單） | `SendBTMReq=mac` | 1975、26792 |
| beacon request | `BcnReq=mac!時間!opclass!bssid!ssid!頻道!mode!opclass+…!頻道#…!detail!ie#…` | 1963、`common/rrm.c:219-411` |
| 4-address 代理表 | `APProxyStatus`、`APProxyRefresh`（都在 set 表） | 1074-1075 |
| 2.4G 換頻道用 CSA | `SeamlessCSA` | 1107 |

### 2.8 搜尋附近的 AP

`iwpriv ra0|rax0 set SiteSurvey=1`，等掃描結束後 `iwpriv ra0|rax0 get_site_survey [起始編號]`。

- 輸出 **[碼]**（`common/cmm_info.c:6506-7130`）：標題行 `Total=N` 與欄位名稱，之後每個 AP 一筆，依訊號由強到弱。欄寬以 byte 計：編號 4、頻道 4、SSID 33、BSSID 20（位址 17 加 3 個空格）、加密 23、RSSI 8（印出值減 256 是 dBm）。含不可列印字元的 SSID 印成 `0x` 加前 14 bytes 的十六進位；隱藏的 SSID 是空白。
- 驅動的表最多 64 筆，一次輸出上限是 `IW_SCAN_MAX_DATA`（4096 bytes），放不下的要帶起始編號再讀。
- 起始編號可以經由路由器上的 `iwpriv` 傳入 **[機]**：Total=11 時不帶參數從 0 開始，帶 5 從第 5 筆開始。超過最後一筆時只有 `rax0      get_site_survey:` 一行加一個空行，沒有 `Total`。
- 掃描還沒結束時，驅動讓 `get_site_survey` 的呼叫者等待：每次 3 秒，最多 20 次 **[碼]**。
- 時間 **[機]**（第二台，2026-12-25）：ra0 在 4 秒後結果已備妥；rax0 等 4 秒後再讀，又過了約 3 秒才回來，合計約 7 秒。daemon 因此 2.4 GHz 等 5 秒、5 GHz 等 8 秒。

### 2.9 同一個頻段的第二個 BSS（專用回程）

全部 **[碼]**，未在實機上試過。

- 角色與 4-address 都以 BSS 為單位：`bhbss`／`fhbss` 寫入命令所在介面的 `DevOwnRole`（`ap/ap_cfg.c:28690-28766`），`map_a4_peer_enable()` 看該站台所在 BSS 的角色（`common/map.c:896-921`），代理表也是每個 BSS 一份。因此 rax1、ra1 和 rax0 一樣可用；OID 0x099A 也讀得到它的角色。
- 每個 AP 介面啟動時角色都是 fronthaul（`common/map.c:25-47`）。只作回程的 BSS 要設 `bhbss=1` 再設 `fhbss=0`。
- 是否 4-address 只在站台連線時決定。角色晚於連線時，要用 `DisConnectAllSta=3` 讓站台重連：值 3 只對該 BSS 廣播 disassoc；1 會踢掉所有 BSS 的站台，2 會再刪除全部站台項目。
- 數量：晶片上限 32 個 beacon（`chips/mt7981.c:11912`），設定腳本每個頻段最多 16 個 AP。daemon 每個頻段最多接受 4 個。
- 設定腳本依 `wifi-iface` 的順序編號，停用的也算；`BssidNum` 改變時會重新載入整個驅動模組，兩個頻段都會中斷。daemon 因此只停用而不刪除自己的 AP 區段，並把它排在最後。
- .dat：`hidden` → `HideSSID`，`isolate` → `NoForwarding`（預設 0）。STA 只取該無線電的第一個 `sta` 區段，停用的也算。
- **MAC**（`hw_ctrl/cmm_chip_mt.c:372-419`，未啟用 802.11v MBSSID 時）：索引跨兩個頻段連續編號（先 2.4 GHz）。索引 0 用原本的位址；其他把第 1 個 byte 設 0x02 位元，第 4 個 byte 的高位元換成索引。清掉幾個位元由兩個頻段合計的 `BssidNum` 決定：1–2 個清 1 個，3–4 個清 2 個，5–8 個清 3 個，更多清 4 個。
  - 所以新增 BSS 時，**rax0 的 MAC（也就是 5 GHz 的 RUID 與 BSSID）可能改變**：合計數量跨過 2、4、8 時，或在 2.4 GHz 新增時（rax0 的索引往後移）。之後就固定。BSSID 要在 Wi-Fi 重新啟動後重新讀取。
  - 同一台的 BSS（索引 0 除外，編號 16 以下）因此只差第 4 個 byte 的高 4 位元，第 1 個 byte 都有 0x02 位元。上層開關訪客網路後，回程 BSS 可能換成其中另一個位址。daemon 找不到原位址時，只試符合這條規則、WPA2-PSK／AES、名稱隱藏或等於回程名稱的 AP，每次搜尋最多 3 個。
- apcli 介面在 association 完成時就有 carrier，早於金鑰交換（`fsm/sta_mgmt_cntl.c:1645`、`3497`）；4-address 在 `MapMode=3` 時要到金鑰交換完成才啟用（`security/cmm_wpa.c:5735-5772`）。所以判斷密碼是否正確要看 4-address，不能看 carrier。
- **橋接回送（hairpin）會讓回程掉 unicast [機]**：netifd 預設對 Wi-Fi 橋接埠開啟 `hairpin_mode`，下層的廣播因此又從 rax1 送出。`wdev_tx_pkts()` 對每個送出的廣播以來源位址呼叫 `a4_proxy_delete()`（`ap/ap_data.c:313`、`572`），把下層裝置從代理表刪掉；之後送往它的 unicast 找不到 wcid 就被丟棄（`ap/ap_data.c:635-642`），直到它再送出 unicast 才重新學到（`ap/ap_data.c:3747`）。tcpdump 在 rax1 仍看得到這些封包，因為丟棄發生在驅動內。
  - 切到無線回程、PC 持續 ping：hairpin 開啟時約掉六成，關閉時無線期間三次都沒有遺失。daemon 只對自己建立的回程 BSS 關閉它，並在每次重新整理時檢查。在 `wifi-iface` 設 `multicast_to_unicast=0` 不可靠：`wifi reload` 後仍為 1，晚一次重新載入才變成 0；拿掉設定後也要 `wifi down`、`wifi up` 才恢復；`isolate=1` 會連帶設定驅動的 `NoForwarding`，不能用。
  - 同一回程 BSS 下的兩台由驅動自己轉送：廣播在 `StaCount > 1` 時送回空中並排除來源（`ap/ap_data.c:4226-4231`、`common/a4_conn.c:506`），unicast 查代理表（`ap/ap_data.c:4112`）**[碼]**，未實測。

## 3. 各項工作與較簡單的替代路徑（問題 b＋c）

| 工作 | 驅動介面 | 標準／簡單路徑 | 建議 |
|---|---|---|---|
| radio 能力 | req 2/3/5、OID 0x0996/0x0997/0x099D/0x09AA | iwinfo 只有模式與頻寬 | WAPP／OID；**HE 走 0x099D 或 0x09AA** |
| operating class | req 9（或 OID 0x0999） | iwinfo freqlist（OID 0x09C0）給頻道，自行查表 | 自行查表可行；不可用頻道看 0x099C |
| BSS 清單與設定 | req 10 | uci＋`wifi reload`；iwinfo info（SSID、BSSID、加密） | **uci**；不要用 req 10，會把 PSK 廣播給所有 netlink 監聽者 |
| fronthaul／backhaul | — | iwpriv `bhbss`、`fhbss` | iwpriv |
| 插入 Multi-AP IE | — | 不需要自己做：MAP 啟用後驅動自動放入 assoc req／resp | 只設 role |
| apcli backhaul＋4-address | §4 | uci mode=sta 會寫入 ApCli* 並觸發連線；MAP 部分仍需 iwpriv／.dat | 混用 |
| 站台上線／離線 | event 8、9 | 每秒輪詢 iwinfo assoclist | 事件，搭配輪詢校正 |
| 站台 link metric | req 6/7 | iwinfo assoclist：MAC、訊號、速率、連線時間；沒有 byte 計數 | 計數要用 WAPP |
| 頻道使用率 | req 12、30 | 沒看到結構化的標準介面 | WAPP |
| BTM request／response | 0x8928 或 0x894A；事件 0x093A | `SendBTMReq` 不能帶目標 BSS | **必須用 OID** |
| beacon request | 0x894C id 3/5 | iwpriv `BcnReq` 功能足夠；報告仍要收事件 | iwpriv 或 OID |
| 收 probe request | event 10 | 無 | WAPP；需 MapMode 2/3/4 |
| 設定頻道 | — | uci（會走 quick settings）或 iwpriv `Channel` | uci 持久化；controller 即時指令用 iwpriv |
| BSS 端 PBC | — | iwpriv | iwpriv |
| apcli 端 PBC | req 26 | iwpriv | iwpriv |

補充：
- `iwinfo scan` 在此機會讓驅動 crash（任務說明與 repo 內 `repeater-link` 註解皆如此記載）。`repeater-link` 目前改用 `iwpriv raX set SiteSurvey=1` 加 `get_site_survey`。
- probe event 條件：`fsm/ap_mgmt_sync.c:823-829`。模式 3 每個 probe 都送，量可能很大，rtnetlink buffer 要加大並處理 ENOBUFS。
- probe event 的 IE 只有前 200 bytes。
- 換頻道：5G 有 `IEEE80211H=1` 會用 CSA；目標是雷達頻道或 2.4G 未開 CSA 時會先踢掉站台（`common/cmm_info.c:1908-1947`）。apcli 自己主動換頻道會斷線；跟隨上游 CSA 不會（同檔 1955-1970）。`MapChannel` 第二欄設 0 會跳過 CAC，**法規上不可用於需要 CAC 的頻道**。

### WPS
- BSS：`WscConfMode=7` → `WscMode=2` → `WscGetConf=1`，2 分鐘有效（`ap_cfg.c:21114-21395`）。apcli 只接受 `WscConfMode=1`（:20993-21002），其餘相同。
- 非 turnkey 模式下，若 WPS 對方帶 backhaul STA role，registrar 只交出 `WscBhProfiles[0]`；**沒先用 req 27 設定就直接讓 M8 失敗**（`common/wsc_tlv.c:2331-2346`）。req 27 要對「執行 PBC 的那個 BSS」下 ioctl。陣列沒有上限檢查，只放一筆；`fhbss=0` 會清空它（`ap_cfg.c:28754-28759`）。
- apcli 收到 credential 後會有 event 37；用 GET OID 0x0994 取回。內容含金鑰。
- `bhbss=1` 才會設定 `bh_bss_wdev`（:28724），部分 WPS 路徑依賴它（`common/wsc.c:13227-13241`）。
- **WPS 期間不會啟用 4-address**，見 §4。

## 4. 4-address backhaul（問題 d，最大風險）

**程式碼結論：不需要任何廠商 daemon。** 判斷、表格更新、proxy 學習、廣播複製都在 kernel。尚未實測。

### 啟用條件
AP 端（`common/map.c:896-912` → `common/a4_conn.c:605-665`），全部成立：
1. MapMode 不是 0 也不是 2。
2. 該 BSS role 有 bit 6（`bhbss=1`）。
3. 對方 association request 的 Multi-AP IE 有 bit 7（backhaul STA）。
4. 不在「該 BSS 的 WPS 已觸發，且對方支援 WPS」的狀態。

STA 端（`map.c:914-921` → `a4_conn.c:697-741`）：
1. 本機 MapMode 不是 0 也不是 2。
2. 上游 association response 的 IE 有 bit 6。
3. apcli 沒有正在執行 WPS。

觸發點是 port secured 之後：AP `fsm/ap_mgmt_assoc.c:3493`、`security/cmm_wpa.c:7008, 7321`；STA `fsm/sta_mgmt_cntl.c:2618`、`cmm_wpa.c:5766, 6079`。角色只在關聯時讀取，所以**改 role 後必須重新連線**。
4-way handshake 本身是 3-address，之後才切換。

IE：vendor 50:6F:9A type 0x1B，attribute 0x06 長度 1，值為 role 位元（bit7 backhaul STA、bit6 backhaul BSS、bit5 fronthaul BSS、bit4 teardown）。R2 開啟時加 0x07 profile，並可在 response 加 0x08 VLAN（`map.c:75-150`）。預設 role：AP=0x20、apcli=0x80。因此 apcli 端不必設 role。

### 啟動順序
- `map_a4_init` **只在介面 open 且當時 MAP 已啟用**時執行（AP `ap/ap.c:1058`；STA `sta/sta.c:633`）。它建立 lock、list、proxy 表，並對韌體下 A4 enable。
- `mapEnable` 只改變數，不做上述初始化（`ap_cfg.c:28787-28868`）。介面已 up 才設 `mapEnable=3`，之後若有 backhaul STA 連上，`a4_add_entry`（`a4_conn.c:255-280`）會操作未初始化的 list，**可能 kernel crash [推]**。反向：先設 0 再 down 會跳過 deinit。
- .dat 讀的 key 是 **`MapMode`**（`map.c:589-599`）；`MapEnable` 只被 profile 合併程式處理，沒有人使用它。合併時以第一個 profile（b0）的內容為底（`common/multi_profile.c:3958, 4200-4241`），而合併清單沒有 `MapMode`，所以有效的是 b0；b1 設成相同值以免混淆。
- `bhbss`／`fhbss` 沒有對應的 .dat key；驅動重新初始化會還原為 0x20（`common/rtmp_init.c:1295`）。每次 `wifi reload` 或模組重載後要重下。
- **用 MapMode 3。不要用 1（turnkey）**：會停用所有 apcli（`map.c:621-635`）、加 MediaTek vendor IE，且在驅動認為沒有 controller 時拒絕 backhaul STA（`ap_mgmt_assoc.c:2389-2400`）。

### 建議設定
兩端共同：
1. b0、b1 的 .dat 設 `MapMode=3`。uci 沒有這個選項；converter 只改自己認得的 key，未列出的 key 應會保留 **[推]**。
2. 讓驅動重新讀取：重載模組，或全部 mt_wifi 介面 down 後再 up。`MapMode` 不在 uci 工具的 REINSTALL_CFGS，單純改檔再 `wifi reload` 不一定會生效。

上游（backhaul AP）：
1. BSS 已 up 後：`iwpriv rax0 set bhbss=1`。可與 fronthaul 共用同一 BSS（role 0x60），或另開 rax1 並設 `fhbss=0`。
2. 安全性用 WPA2PSK/AES 先驗證。該介面在 br-lan。
3. 平時 `WscConfMode=0`；WPS 完成後讓 STA 重新連線。

下游（agent）：
1. uci `mode=sta`（寫入 ApCli* 並觸發 `ApCliAutoConnect=3`）。SSID、金鑰與上游一致；同一 band 必須同頻道，由掃描連線處理。
2. `apclix0` 加入 br-lan。A4 成功後驅動繞過 MAT 位址轉換（`sta/sta.c:1615-1626`、`common/cmm_mat.c:324`）。
3. `ApCliAutoConnect=3` 需要重試；現有 `repeater-link` 註解記載「每次要求只連一次」。

### 成功判斷
- AP dmesg 有 `SET_A4_ENTRY type:2 OK!`；STA 有 `SET_A4_ENTRY OK!`。
- event 8 或 req 6 的 `is_APCLI`=1；上游執行 `iwpriv rax0 set APProxyStatus=1`（名稱在 set 表，實際只印出代理表到 dmesg，不使用參數值；`a4_conn.c:768`）應出現下游主機的 MAC。
- 上游 bridge／ARP 看到下游主機**真正的 MAC**，不是 apcli 的 MAC。

### 已知資料路徑特性
- 群播逐一複製給每個 A4 peer（`a4_conn.c:506-602`）；兩端都丟棄 3-address 群播，1905 群播 MAC 01:80:C2:00:00:13 例外，因此 **1905 可能收到重複封包，daemon 要去重**（`ap/ap_data.c:3905-3913`、`common/cmm_data.c:6119-6122`）。
- 未學到的 unicast 目的 MAC 查不到就不送給 peer（`ap_data.c:398-458`）；依賴先前流量或 ARP 學習。
- 我們的 patch 051 拒收「來源 MAC 是本機仍關聯站台」的 4-address 封包。**站台漫遊到下游 agent 時，舊關聯清掉前會被擋**。漫遊後可能要由 daemon 主動 `DisConnectSta`。
- group rekey 會略過 A4 peer（`ap/ap_sec.c:672`）；群播以 unicast 送出，推測無礙。
- WARP／WHNAT／HNAT 硬體加速有 A4 處理碼，正確性未驗證。先在 `WHNAT=0` 測通再開。
- 迴圈：apcli 與有線 backhaul 同時在 br-lan 會形成環。現有 `repeater-link` 已會避免，新 daemon 不可與它同時管理 apcli。

## 5. 是否需要 daemon 註冊（問題 e）

**沒有註冊機制**：不登記 PID，不需 handshake。`bWappSupportDisabled` 在無 cfg80211 的版本固定為 FALSE（`common/cmm_profile.c:8923`），所以事件本來就會廣播。真正的開關如下：

| 功能 | 開關 |
|---|---|
| probe request 事件 | MapMode 2/3/4 |
| 站台 byte 計數、A4、Multi-AP IE | MapMode 1/3/4 |
| AP uc/mc/bc 計數、profile 2 IE | 另加 `mapR2Enable=1`（只能 iwpriv，無 .dat key） |
| BSS load 越界事件 | 先送 req 18 |
| neighbor report 由 daemon 回覆 | 0x894C id 8 |
| BH STA 的 WPS credential | 先送 req 27 |
| 廠商 vendor IE、controller 狀態 | 只有 turnkey 模式才由廠商 daemon 提供；我們不使用 |

## 6. 建議的最小介面
uci／.dat（MapMode、BSS、apcli）＋ iwpriv（bhbss、fhbss、WPS、頻道、踢站台）＋ rtnetlink 事件（8、9、10、20、21、28、0x093A）＋ 少量 OID（0x8647 的 req 6/9/12/27/30、0x8928 或 0x894A、0x894C）。把 OID 集中在一個 HAL 檔，附 `static_assert(sizeof==…)`：wapp_req 420、wapp_event 248、client_info 95、credential 144。

## 7. 必須實機驗證（建議用非使用中的機器，備好序列埠或還原方式）
1. MapMode=3 開機後一般手機能否正常連線、上網、速度不變。
2. 兩台機器 4-address 是否真的成立：兩個 band 分別測；下游接有線主機，雙向 ping、DHCP、ARP、IPv6 ND、群播。
3. WHNAT／WARP／HNAT 開啟後同樣測試，含長時間吞吐與記憶體。
4. 站台在 AP 與 agent 間來回漫遊，觀察 patch 051 與 PPE 快取是否造成中斷。
5. `wifi reload`、頻道切換、DFS、上游重開後能否自動恢復，role 是否要重下。
6. netlink 事件位元組格式、probe request 的量。
7. BTM 開關預設值、BTM response data 的起點、beacon report 分段。
8. PBC 全流程與 WPS 後切到 4-address。
9. 與其他廠牌 EasyMesh 的互通。
10. WPA3-SAE backhaul。
