# EasyMesh Release 1 協定與開源實作：自製 C++23 stack 用

日期：2026-12-25。目標：OpenWrt 25.12（MT7981、aarch64_cortex-a53、musl、約 57 MB 可用 RAM、77 MB 可用 flash）。驅動介面不在本文範圍，見 `driver-interface.md`。

## 0. 證據等級與限制

- **[碼]** 讀開源原始碼或 LICENSE 檔得到；**[抓]** 公開的真實封包擷取檔解碼確認；**[算]** 用腳本重算驗證；**[憶]** 依一般知識，未查證；**[搜]** 只看到搜尋結果。
- **沒有讀到任何規格原文。** EasyMesh、WSC 需登入，IEEE 1905.1 需付費。所以「必要 TLV」「1 秒內」等規則來自實作的驗證表與註解，不是規格條文。§3 有取得方式；定稿前應拿規格核對標「**核對**」的項目。
- 沒有下載、開啟或引用 MediaTek 的 mapd、wapp、1905daemon，也跳過包裝它們的專案（`luci-app-mtk-*` 等）。
- 本文沒有執行過任何對手程式、Docker、tshark 或交叉編譯；沒有量過 RAM。
- 除非註明，表內欄位來源為 prplMesh 的 `framework/tlvf/yaml/tlvf/`、iopsys ieee1905 的 `src/extensions/map/{r1.c,easymesh.h}` 與 `src/policy.c`（版本見 §1）。

## 1. 開源實作與授權

### 1.1 清單

| 專案 | 版本（日期） | 授權 | 規模（行） | 內容 |
|---|---|---|---|---|
| [prplMesh](https://gitlab.com/prpl-foundation/prplmesh/prplMesh) | `3122dc18` (2026-12-22)，6.3.0 | BSD-2-Clause-Patent（`LICENSES/BSD-2-Clause-Patent.txt`；少數檔案為 MIT、BSD-3、ISC） | 401k；controller 93k、agent 72k、framework 40k、common 81k | C++，controller＋agent＋1905 |
| [iopsys ieee1905](https://dev.iopsys.eu/multi-ap/ieee1905) | `50e1c975` (2026-12-22)，8.10.20 | BSD-3-Clause | 43k | C，1905 daemon，UCI/ubus |
| [iopsys map-agent](https://dev.iopsys.eu/multi-ap/map-agent) | `1b58074d` (2026-12-18)，6.6.2.24 | BSD-3-Clause | 55k | C，agent |
| [iopsys map-controller](https://dev.iopsys.eu/multi-ap/map-controller) | `3b9b1f57` (2026-12-18)，6.5.1.29 | BSD-3-Clause | 42k | C，controller |
| [iopsys libeasy](https://dev.iopsys.eu/hal/libeasy) | `da04ef95` (2026-10-21)，7.5.2 | **矛盾**：LICENSE 與套件寫 LGPL-2.1，但 21 個 .c/.h 中有 7 個檔頭提到 GPL（`debug.c`、`event.c`、`if_utils.c` 等寫 GPL v2） | 5.5k | 上面三個都用到 |
| [iopsys libwifi](https://dev.iopsys.eu/hal/libwifi) | `26924697` (2026-12-18) | LGPL-2.1-only | 47.6k | 驅動抽象層 |
| [iopsys feed](https://dev.iopsys.eu/feed/iopsys) | `474548c4` (2026-12-24) | 各套件不同；wifimngr 為 GPL-2.0-only、hostmngr BSD-3 | | OpenWrt 套件配方 |
| [woziwrt/openwrt-easymesh-wifi7](https://github.com/woziwrt/openwrt-easymesh-wifi7) | `15cd030c` (2026-12-14) | 自有部分 BSD-3；luci-app-wifimgr GPL-2.0-or-later；patch 依原元件 | | **iopsys stack 跑在 OpenWrt 25.12**（MT7988＋MT7996、mt76） |
| [BroadbandForum/meshComms](https://github.com/BroadbandForum/meshComms) | `a5b0121d` (2019-05-30，已停更) | BSD-2-Clause＋專利條款 | 46k | 常說的「Broadcom 1905.1 參考實作」；只有 1905.1。`github.com/Broadcom/meshComms` 不存在 |
| [rdkcentral/unified-wifi-mesh](https://github.com/rdkcentral/unified-wifi-mesh) | `a9e41c14` (2026-12-24) | Apache-2.0（另有 NOTICE） | 265k，src+inc 142k | C++，需 OpenSSL、SQLite3、RDK 元件 |
| [rdkcentral/ieee1905-rs](https://github.com/rdkcentral/ieee1905-rs) | `9609e527` (2026-12-17)，0.7.0 | Apache-2.0 | 31k | Rust，1905 層 |
| [rdkcentral/RdkEasyMeshController](https://github.com/rdkcentral/RdkEasyMeshController) | `e927a70c` (2025-09-25) | BSD＋Patent | 64k | C，controller |
| [ossaidqadri/meshkeeper](https://github.com/ossaidqadri/meshkeeper) | `b93cd884` (2026-12-05)，0.2.4 | MIT | 4.7k | Zig，只有 controller；目標正是 OpenWrt 25.12 |
| [evanslai/pyieee1905](https://github.com/evanslai/pyieee1905) | `6e64856c` (2022-12-02) | MIT | | Scapy 封包層 |
| [hostapd](https://git.w1.fi/hostap.git) | `ca266cc2` (2025-08-26，OpenWrt 25.12.7 所用) | BSD-3-Clause | | Multi-AP IE、WPS |
| [Wireshark packet-ieee1905.c](https://gitlab.com/wireshark/wireshark/-/blob/master/epan/dissectors/packet-ieee1905.c) | `d4fc42d0` (2026-12-16) | GPL-2.0-or-later | 15.4k | 解碼器 |

只看過 LICENSE、沒看程式碼：TechnicolorEDGM/ieee1905（BSD 形式）、interpretica-io/ieee1905（iopsys 舊鏡像，BSD-3）、interpretica-io/map-agent-ts（Apache-2.0 測試套件）、CodeLinaro qca-ieee19051-dissector（GPL-2.0）。只在搜尋看到：interpretica-io/map-controller-ts、uwm-public-ts、dongtatra/IEEE1905.1（GPL-3.0）。

### 1.2 授權結論（工程判斷，不是法律意見）

| 用途 | 可以 | 不要 |
|---|---|---|
| 讀來理解格式與行為 | 全部。只取事實，不照抄結構與文字 | |
| 複製程式碼（保留版權與授權文字） | prplMesh、meshComms、RdkEasyMeshController、iopsys 三個 daemon、hostapd、meshkeeper、pyieee1905、Apache-2.0 專案（另保留 NOTICE） | Wireshark、wifimngr、libeasy、任何 GPL 專案 |
| 連結 | 上列寬鬆授權；libubox（ISC）；mbedTLS（上游為 Apache-2.0 OR GPL-2.0-or-later，選 Apache-2.0）；libubus、libnl-tiny（LGPL-2.1，**動態連結**） | libeasy：在作者釐清前以 GPL-2.0 看待 |
| 當獨立程序執行（測試對手） | 全部，含 Wireshark/tshark | |

- 私有 repo 不散布時，義務大多未觸發；**一旦發布韌體**，每份二進位要附 BSD/MIT/Apache 聲明，LGPL 函式庫要提供原始碼並允許替換。
- iopsys 三個 daemon 本身是 BSD-3，但 `easy/easy.h` 等標頭被大量引用並連結 libeasy，所以整組帶著 libeasy 的疑慮。採用前先請 iopsys 釐清。
- BSD-2-Clause-Patent 與 Apache-2.0 有專利授權，但只涵蓋該專案貢獻者。Wi-Fi Alliance 標章與「Wi-Fi EasyMesh」名稱另有規範，未認證不可宣稱認證。

### 1.3 OpenWrt 25.12 feeds

查了 25.12.7 [aarch64_cortex-a53 套件索引](https://downloads.openwrt.org/releases/25.12.7/packages/aarch64_cortex-a53/) 的 base、luci、packages、routing、telephony、video：**沒有** ieee1905、map-agent、map-controller、prplmesh、libeasy 或任何 easymesh 套件。有 usteer（34 KB）與 dawn（54 KB），但它們不是 EasyMesh，且依賴 hostapd 的 ubus 介面。iopsys 與 [prplOS feed](https://gitlab.com/prpl-foundation/prplos/feeds/feed-prplmesh) 是外部 feed。

### 1.4 在 x86_64 Linux 當互通對手（都未實跑）

| 對手 | 能測什麼 | 難度 | 做法與障礙 |
|---|---|---|---|
| ieee1905-rs | 1905 拓樸、LLDP、分段 | 低 | repo 內有兩節點 docker-compose 與 `ieee1905-test-node`；無 M1/M2 流程可驗 |
| pyieee1905／自寫 Scapy | 畸形封包、固定腳本 | 低 | 最適合 CI 負面測試 |
| **prplMesh（DUMMY BWL）** | 完整 controller＋agent、M1/M2 | 中 | `tools/docker/` 的 `image-build.sh`、`run.sh start-controller-agent`、`start-agent`；預設 `DUMMY` 模擬無線電。映像檔基底較舊，建置相依多 |
| meshkeeper | controller 端 | 中 | 有 x86_64 apk 與 `bench/fake-agent`；需要 ubus、uci、hostapd 環境 |
| iopsys | 完整 controller＋agent | 中高 | `map-controller/gitlab-ci/` 有 docker-compose 與 pytest 多節點；需 ubus、uci、libubox、libeasy、libwifi |
| unified-wifi-mesh | 完整 | 高 | `em_simulator.cpp`；需 SQLite3 與 RDK 元件 |

建議順序：自寫 Scapy → ieee1905-rs → prplMesh DUMMY。用 netns＋veth 連接，veth 所在的 bridge 要依 §4.2 擋住轉送。

## 2. 自己寫，還是採用再加 adapter

| 面向 | 自寫窄版 R1 | iopsys＋adapter | prplMesh＋adapter |
|---|---|---|---|
| 要寫的量 | 全部。參考點：meshkeeper 只做 controller 就 4.7k 行；加上 agent、1905、WSC 會更多 | libwifi 後端模組 | BWL 後端 |
| 不論哪條路都要寫 | 驅動 adapter、設定套用、換頻與掉線處理 | 同左 | 同左 |
| 完整度 | 只到 §5 的 v1 清單 | R1 到 R6 大部分訊息 | 最完整；repo 的 `ci/certification` 有 R1、R4、R6 認證測試設定，自稱 certifiable |
| OpenWrt 適配 | 自己掌控 | 最佳：C、UCI、ubus；woziwrt 已證明能跑在 25.12，但用的是 mt76，不是 mt_wifi | 較差：BPL/Ambiorix 整合較重 |
| RAM | 未量；應自設預算 | 未量 | `PORTING.md` 寫 controller＋agent 靜態編譯、閒置時可達 **20 MB**，占可用 57 MB 的三分之一以上 |
| flash | 本體小（meshkeeper aarch64 apk 126,863 bytes，僅 controller）；C++ 另加 libstdc++ 約 2.1 MB | 未量 | 未量；同樣需要 libstdc++ |
| 授權 | 乾淨 | libeasy 疑慮 | 乾淨 |
| 主要風險 | 互通細節自己踩；規格要自己讀 | 上游大、更新快 | 體積與複雜度 |

**結論**

- 目標若只是「兩台自家機器、複製憑證、看拓樸、引導弱訊號用戶」：自寫合理。v1 訊息少，兩端都由我們控制。
- 目標若是認證等級、混用各廠牌、R2 以上（VLAN 流量分離、DPP、CAC）或最快上線：**採用現成的明顯較好**。協定層以外的 adapter 工作量兩邊相同，自寫等於多做整個協定層。此時首選 iopsys（先解決 libeasy），RAM 充裕才選 prplMesh。
- 折衷：自寫，但把 adapter 切成獨立介面。日後若換 stack，adapter 可以留用。

## 3. 規格來源

| 規格 | 狀態（2026-12-25 查） | 取得 |
|---|---|---|
| Wi-Fi EasyMesh | [產品頁](https://www.wi-fi.org/file/wi-fi-easymesh-specification)存在；v5.0、v6.0 PDF 轉到登入頁；猜測的 v1.0、2.0、3.0、4.0、6.1 網址為 404。**沒有任何版本可匿名下載** | 註冊後下載。hostapd README 指 [v1.0](https://www.wi-fi.org/file/multi-ap-specification-v10) 也需註冊。是否免費、註冊後看得到哪些版本：未查證 |
| WSC / WPS 2.0.x | [產品頁](https://www.wi-fi.org/file/wi-fi-protected-setup-specification)；v2.0.8 PDF 轉到登入頁 | 同上 |
| IEEE 1905.1-2013、1905.1a-2014 | [IEEE 頁面](https://standards.ieee.org/ieee/1905.1/4995/)：2024-03-21 起 Inactive-Reserved | 付費；經銷商約 110 到 140 歐元 [搜]；看來不在免費的 GET Program 內 [搜] |
| RFC 3526（DH group 5） | [公開](https://www.rfc-editor.org/rfc/rfc3526) | 免費 |

公開的 Wireshark issue 附件中有第三方上傳的 EasyMesh PDF。原始來源需登入，所以沒有下載，也不建議用；請自行註冊。

## 4. 傳輸層

### 4.1 訊框

| 項目 | 值 |
|---|---|
| EtherType | `0x893A` |
| 1905 multicast | `01:80:C2:00:00:13` |
| LLDP | EtherType `0x88CC`，目的 `01:80:C2:00:00:0E` |
| 位元組序 | 一律 big-endian |

CMDU 標頭 8 bytes：

| offset | 大小 | 欄位 |
|---|---|---|
| 0 | 1 | version = 0 |
| 1 | 1 | reserved = 0 |
| 2 | 2 | message type |
| 4 | 2 | message id（MID） |
| 6 | 1 | fragment id，從 0 起 |
| 7 | 1 | flags：`0x80` last fragment，`0x40` relay indicator |

TLV：type u8、length u16（只算 value）、value。結尾為 End of Message：`00 00 00`。乙太網訊框補零到 60 bytes，所以解析遇到 EOM 就停，不可把補零當 TLV。

### 4.2 收送

- AL MAC：每台一個，固定不變的 locally administered 或裝置 MAC。乙太網來源位址的選擇各家不同，**識別對方要用 AL MAC TLV，不要用來源 MAC**。
- 每個 bridge 成員介面各開一個 `AF_PACKET` socket，才知道從哪個 port 收到、才能逐 port 送。
- **bridge 不可轉送 `01:80:C2:00:00:13`**，否則 relay 會重複、拓樸會算錯鄰居。prplMesh 用 ebtables 在 FORWARD 丟棄 EtherType 0x893A 且目的為該位址的訊框。硬體交換器與流量加速路徑也要確認；同一顆交換器的多個 LAN port 若在硬體內互轉，daemon 看不到。
- 單播 1905 可由 bridge 正常轉送。

### 4.3 Relay 與去重

| 規則 | 內容 |
|---|---|
| relayed multicast 的類型 | `0x0001`、`0x0007`、`0x000A`、`0x000B`、`0x000C` |
| 不 relay | `0x0000`（multicast，但只到直接鄰居），以及所有單播 |
| flags | `0x0000` 為 `0x80`；search 與 notification 為 `0xC0` [抓] |
| 轉送動作 | relay bit 為 1 且未處理過：從收到的介面**以外**的所有 1905 介面送出，MID 與內容不變 |
| 去重鍵 | 原始來源＋MID＋type＋fragment id |
| 去重表 | 建議保留 1 秒、上限 1024 筆（prplMesh 值）。iopsys 每介面只記最後 4 個 MID，較弱，不要照做 |
| reliable multicast | `0x0001`（R2 起還有 `0x8025`）：先送一次 relayed multicast，再對每個已知節點單播一次，**同 MID、relay bit 清零** [碼][抓]。接收端靠 MID 去重 |

MID：每送一則新訊息加 1，65535 後回繞；開機用亂數起始，避免被舊去重表吃掉。回應與 ACK 沿用請求的 MID。

### 4.4 分段

- 上限：CMDU 含標頭 1500 bytes 以內。prplMesh 內容上限 1492；iopsys 用 1460。
- 每段都有完整 CMDU 標頭、同 MID、fragment id 遞增，只有最後一段設 `0x80`，且 EOM 只在最後一段。
- **切點有兩種做法**：1905.1 §7.1.1 為 TLV 邊界；較新的 profile 用 octet 邊界（iopsys 預設，真實擷取檔也看得到）。單一 TLV 超過一段時，prplMesh 直接切原始 bytes；iopsys 的 TLV 模式會重複 TLV 標頭。兩者**不一致**。
- v1：**送**用 TLV 邊界，並避免單一 TLV 超長；**收**先依 fragment id 接起所有 payload 再解析 TLV，這樣同時接受兩種純切割。重複標頭的變體不處理，只記錄。
- 重組限制：逾時 1 秒、同時 16 組、每組 64 KB（prplMesh 值）。段號重複、缺段、超限就丟棄整組。
- 有些 R1 裝置不會重組，所以送出的訊息盡量維持單段。

### 4.5 LLDP bridge discovery

每次送 Topology Discovery 時，在同一介面送一個 LLDPDU：

| TLV | type | len | 值 |
|---|---|---|---|
| Chassis ID | 1 | 7 | subtype `04` ＋ AL MAC |
| Port ID | 2 | 7 | subtype `03` ＋ 送出介面的 MAC |
| TTL | 3 | 2 | `180` 秒 |
| End | 0 | 0 | |

LLDP 的 TLV 標頭是 type 7 bits＋length 9 bits，不同於 1905。判斷：同一介面、同一 AL MAC，若收得到 Topology Discovery 也收得到 LLDP，中間沒有 802.1D bridge；只收到前者則中間有 bridge。`0x07` TLV 的 bridge flag 由此而來。v1 只送、不判斷也可運作。

### 4.6 計時器

| 項目 | 值 | 來源 |
|---|---|---|
| Topology Discovery | 至少每 60 秒，另在介面變動時立即送 | [碼]；擷取檔中有裝置約 10 秒、約 53 秒 |
| 鄰居過期 | prplMesh 70 秒；iopsys 65 秒 | 建議 70 秒 |
| Topology Notification | 變動後 1 秒內；限速每秒 1 則 | [碼] 註解，**核對** |
| 查詢回應、ACK | 1 秒內 | [碼] 註解，**核對** |
| ACK 逾時重送 | 1 秒，重送 3 次 | 本文建議值 |
| Autoconfig Search 重試 | prplMesh 每頻段 3 秒 | 建議 3 秒起，逐步放慢到 60 秒 |
| 送 M1 後等 M2 | prplMesh 5 秒，逾時回到 search | [碼] |
| 已設定後的 search（心跳） | iopsys 約 70 秒 | v1 建議保留 |
| 等 BTM Response | 5 秒 | iopsys |
| 等 Beacon Report | 10 秒 | iopsys |
| WPS PBC 視窗 | 120 秒 | WSC |
| Backhaul steering 逾時 | prplMesh 10 秒；iopsys 20 秒 | 不一致 |
| 拓樸輪詢 | meshkeeper 每 5 分鐘，30 秒重試 | 建議 30 到 60 秒，另靠 notification |

## 5. 訊息表

數量：`1` 剛好一個；`?` 0 或 1；`+` 至少一個；`*` 任意。C=controller，A=agent。數量依 iopsys r1.c／policy.c。**v1** 欄：**必** 要實作送與收；**答** 只需正確回應外來 controller；**後** 可延後。

不認得的 TLV 一律略過，不可因此丟棄整則訊息。

### 5.1 IEEE 1905.1 訊息

| Type | 名稱 | 方向、傳送 | TLV | v1 |
|---|---|---|---|---|
| 0x0000 | Topology Discovery | 全部，multicast 不 relay | 0x01(1) 0x02(1，送出介面 MAC) | 必 |
| 0x0001 | Topology Notification | A 或任一，reliable multicast | 0x01(1) 0x92(?) | 必 |
| 0x0002 | Topology Query | 任一，單播 | 無（R2 起加 0xB3） | 必 |
| 0x0003 | Topology Response | 單播，同 MID | 0x03(1) 0x04(\*) 0x06(\*) 0x07(\*) 0x80(?) 0x83(1) 0x84(?)；電力 TLV 0x1B、0x1E 略過 | 必 |
| 0x0004 | Vendor Specific | 任一 | 0x0B 必須第一個 | 後 |
| 0x0005 | Link Metric Query | 單播 | 0x08(1) | 答 |
| 0x0006 | Link Metric Response | 單播，同 MID | 0x09(\*) 0x0A(\*)，或 0x0C | 答 |
| 0x0007 | AP-Autoconfig Search | A，relayed multicast，每頻段一則 | 0x01(1) 0x0D(1) 0x0E(1) 0x80(?) 0x81(?) | 必 |
| 0x0008 | AP-Autoconfig Response | C，單播，同 MID | 0x0F(1) 0x10(1) 0x80(?，須含 controller) | 必 |
| 0x0009 | AP-Autoconfig WSC（M1） | A→C，每 radio 一則 | 0x85(1) 0x11(1) | 必 |
| 0x0009 | AP-Autoconfig WSC（M2） | C→A | 0x82(1) 0x11(+，**每個 BSS 一個**) | 必 |
| 0x000A | AP-Autoconfig Renew | C，relayed multicast | 0x01(1) 0x0F(1) 0x10(1) | 必 |
| 0x000B | Push Button Event | relayed multicast | 0x01(1) 0x12(1) | 後 |
| 0x000C | Push Button Join | relayed multicast | 0x01(1) 0x13(1) | 後 |
| 0x000D | Higher Layer Query | 單播 | 無 | 後 |
| 0x000E | Higher Layer Response | 單播 | 0x01 0x1A 0x15 0x16? 0x17? 0x18? | 後 |

### 5.2 Multi-AP 訊息

| Type | 名稱 | 方向 | TLV | 回 ACK | v1 |
|---|---|---|---|---|---|
| 0x8000 | 1905 ACK | 雙向，同 MID | 0xA3(\*) | 否 | 必 |
| 0x8001 | AP Capability Query | C→A | 無 | 以 0x8002 回 | 必 |
| 0x8002 | AP Capability Report | A→C | 0xA1(1) 0x85(+) 0x86(\*) 0x87(\*) 0x88(\*) | 否 | 必 |
| 0x8003 | Multi-AP Policy Config Request | C→A | 0x89(?) 0x8A(?) | 是 | 必 |
| 0x8004 | Channel Preference Query | C→A | 無 | 以 0x8005 回 | 答 |
| 0x8005 | Channel Preference Report | A→C | 0x8B(\*) 0x8C(\*) | **不一致**，見下 | 答 |
| 0x8006 | Channel Selection Request | C→A | 0x8B(\*) 0x8D(\*) | 以 0x8007 回 | 答 |
| 0x8007 | Channel Selection Response | A→C | 0x8E(+) | 否 | 答 |
| 0x8008 | Operating Channel Report | A→C | 0x8F(+) | 是 | 必 |
| 0x8009 | Client Capability Query | C→A | 0x90(1) | 以 0x800A 回 | 答 |
| 0x800A | Client Capability Report | A→C | 0x90(1) 0x91(1) 0xA3(?) | 否 | 答 |
| 0x800B | AP Metrics Query | C→A | 0x93(1) | 以 0x800C 回 | 必 |
| 0x800C | AP Metrics Response | A→C，也可定期主動送 | 0x94(+) 0xA2(\*) 0x96(\*) | 否 | 必 |
| 0x800D | Associated STA Link Metrics Query | C→A | 0x95(1) | 以 0x800E 回 | 必 |
| 0x800E | Associated STA Link Metrics Response | A→C | 0x96(+) 0xA3(?) | 否 | 必 |
| 0x800F | Unassociated STA Link Metrics Query | C→A | 0x97(1) | 是 | 後 |
| 0x8010 | Unassociated STA Link Metrics Response | A→C | 0x98(1) | 是 | 後 |
| 0x8011 | Beacon Metrics Query | C→A | 0x99(1) | 是 | 必 |
| 0x8012 | Beacon Metrics Response | A→C | 0x9A(1) | 是 | 必 |
| 0x8013 | Combined Infrastructure Metrics | C→A | 0x94(\*) 0x09(\*) 0x0A(\*) | 是 | 後 |
| 0x8014 | Client Steering Request | C→A | 0x9B(1) | 是，未關聯的 STA 逐一附 0xA3 原因 0x02 | 必 |
| 0x8015 | Client Steering BTM Report | A→C | 0x9C(1) | 是 | 必 |
| 0x8016 | Client Association Control Request | C→A | 0x9D(+) | 是 | 必 |
| 0x8017 | Steering Completed | A→C | 無 | 是 | 後（只有 opportunity 模式才用） |
| 0x8018 | Higher Layer Data | 雙向 | 0xA0(1) | 是 | 後 |
| 0x8019 | Backhaul Steering Request | C→A | 0x9E(1) | 是 | 後 |
| 0x801A | Backhaul Steering Response | A→C | 0x9F(1) 0xA3(?) | 是 | 後 |

- 0x8005 的 ACK：真實擷取檔中 controller 以同 MID 回 ACK；iopsys controller 沒有。做法：我們當 controller 時一律回 ACK；當 agent 時不因沒收到而重送。
- 需要 ACK 的訊息要**先 ACK 再執行**，執行結果另以報告訊息送出。
- 對「答」類的最小回應：0x8005 對每個 radio 送零個 operating class 的 0x8B，代表沒有偏好限制；0x8007 若不打算換頻，仍要回 0x8E。

## 6. TLV value 版面

RUID、AL MAC、BSSID 都是 6 bytes。`n×{...}` 前面的 `n` 為 u8，除非註明。

### 6.1 IEEE 1905.1

| Type | 名稱 | value |
|---|---|---|
| 0x01 | AL MAC | MAC |
| 0x02 | MAC Address | MAC |
| 0x03 | Device Information | AL MAC, n×{介面 MAC, media type u16, k u8, info[k]} |
| 0x04 | Bridging Capability | n×{k u8, k×MAC} |
| 0x06 | Non-1905 Neighbor | 本地介面 MAC, MAC×剩餘長度/6 |
| 0x07 | 1905 Neighbor | 本地介面 MAC, {鄰居 AL MAC, flag u8（0x80=中間有 bridge）}×剩餘長度/7 |
| 0x08 | Link Metric Query | u8（0 全部、1 指定）, [AL MAC，僅指定時], u8（0 tx、1 rx、2 兩者） |
| 0x09 | Transmitter Link Metric | 自己 AL, 鄰居 AL, n 組 29 bytes（下表）；長度 12+29n，無計數欄 |
| 0x0A | Receiver Link Metric | 自己 AL, 鄰居 AL, n 組 23 bytes（下表）；長度 12+23n，無計數欄 |
| 0x0B | Vendor Specific | OUI 3, data |
| 0x0C | Link Metric Result Code | u8 |
| 0x0D | Searched Role | u8，0=registrar |
| 0x0E | Autoconfig Freq Band | u8：0=2.4 GHz、1=5 GHz、2=60 GHz（6 GHz 為後續版本的 3） |
| 0x0F | Supported Role | u8，0=registrar |
| 0x10 | Supported Freq Band | 同 0x0E |
| 0x11 | WSC | 原始 M1 或 M2，見 §7 |
| 0x12 | Push Button Event | n×{media type u16, k u8, info[k]} |
| 0x13 | Push Button Join | AL MAC, MID u16, 送出介面 MAC, 新裝置介面 MAC |
| 0x15 | Device Identification | 三個 64-byte 字串：friendly name、manufacturer、model |

0x08 的長度：指定鄰居為 8，全部為 2（無 MAC）。擷取檔中確實有長度 2 的寫法 [抓]，兩種都要收。

| 0x09 每組 | 大小 | | 0x0A 每組 | 大小 |
|---|---|---|---|---|
| 本地介面 MAC | 6 | | 本地介面 MAC | 6 |
| 鄰居介面 MAC | 6 | | 鄰居介面 MAC | 6 |
| media type | 2 | | media type | 2 |
| bridge flag | 1 | | 封包錯誤 | 4 |
| 封包錯誤 | 4 | | 收到封包 | 4 |
| 送出封包 | 4 | | RSSI dB（非 Wi-Fi 為 0xFF） | 1 |
| MAC throughput（Mb/s） | 2 | | | |
| link availability（%） | 2 | | | |
| PHY rate（Wi-Fi 為 0xFFFF） | 2 | | | |

Media type：

| 值 | 意義 | 值 | 意義 |
|---|---|---|---|
| 0x0000 | 802.3u Fast Ethernet | 0x0104 | 802.11n 5 GHz |
| 0x0001 | 802.3ab Gigabit | 0x0105 | 802.11ac |
| 0x0100 | 802.11b | 0x0106 | 802.11ad |
| 0x0101 | 802.11g | 0x0107 | 802.11af |
| 0x0102 | 802.11a | 0x0108 | 802.11ax |
| 0x0103 | 802.11n 2.4 GHz | 0xFFFF | 未知 |

802.11 介面的 info 固定 10 bytes：BSSID 6、role u8（0x00 AP、0x40 非 AP STA、0x80 P2P client、0x90 P2P GO）、頻寬 u8、中心頻道 index 1 u8、index 2 u8。乙太網 info 長度 0。

### 6.2 Multi-AP：能力、拓樸、政策

| Type | 名稱 | value |
|---|---|---|
| 0x80 | Supported Service | n×u8：0x00 controller、0x01 agent |
| 0x81 | Searched Service | n×u8：0x00 controller |
| 0x82 | AP Radio Identifier | RUID |
| 0x83 | AP Operational BSS | n×{RUID, m×{BSSID, SSID 長度 u8, SSID}} |
| 0x84 | Associated Clients | n×{BSSID, k **u16**, k×{STA MAC, 關聯後秒數 u16}} |
| 0x85 | AP Radio Basic Capabilities | RUID, 最多 BSS 數 u8, n×{operating class u8, 最大 EIRP dBm u8, k×不可用頻道 u8} |
| 0x86 | HT Capabilities | RUID, u8：b7-6 tx SS−1、b5-4 rx SS−1、b3 SGI20、b2 SGI40、b1 HT40 |
| 0x87 | VHT Capabilities | RUID, tx MCS u16, rx MCS u16, A u8, B u8 |
| 0x88 | HE Capabilities | RUID, MCS 長度 u8, MCS bytes, A u8, B u8 |
| 0x89 | Steering Policy | n×STA（禁止本地引導）, n×STA（禁止 BTM）, n×{RUID, policy u8, 頻道使用率門檻 u8, RCPI 門檻 u8} |
| 0x8A | Metric Reporting Policy | AP metrics 間隔秒 u8（0=關）, n×{RUID, STA RCPI 門檻 u8, 遲滯 u8, 使用率門檻 u8, flags u8} |
| 0x90 | Client Info | BSSID, STA MAC |
| 0x91 | Client Capability Report | result u8（0 成功、1 失敗）, (Re)Association Request frame body |
| 0x92 | Client Association Event | STA MAC, BSSID, u8：0x80 加入、0x00 離開 |
| 0xA1 | AP Capability | u8：b7 可量測目前頻道的未關聯 STA、b6 可量測其他頻道、b5 支援 agent 依 RCPI 主動引導 |
| 0xB3 | Multi-AP Profile（R2 起） | u8：1、2、3。R1 不帶；沒收到就當 Profile 1 |

- 0x87 A：b7-5 tx SS−1、b4-2 rx SS−1、b1 SGI80、b0 SGI160。B：b7 80+80、b6 160、b5 SU 波束成形、b4 MU。
- 0x88 A：b7-5 tx SS−1、b4-2 rx SS−1、b1 80+80、b0 160。B：b7 SU BF、b6 MU BF、b5 UL MU-MIMO、b4 UL MU-MIMO+OFDMA、b3 DL MU-MIMO+OFDMA、b2 UL OFDMA、b1 DL OFDMA。
- 0x89 policy：0 禁止 agent 主動引導、1 依 RCPI 必須引導、2 依 RCPI 可引導。v1 送 0，引導決策全部集中在 controller。
- 0x8A flags：b7 附 traffic stats（0xA2）、b6 附 link metrics（0x96）、b5 屬 R3。

### 6.3 Multi-AP：頻道

| Type | 名稱 | value |
|---|---|---|
| 0x8B | Channel Preference | RUID, n×{operating class u8, k×頻道 u8, flags u8}；k=0 代表整個 class |
| 0x8C | Radio Operation Restriction | RUID, n×{operating class u8, k×{頻道 u8, 最小間隔 ×10 MHz u8}} |
| 0x8D | Transmit Power Limit | RUID, dBm（有號 8-bit） |
| 0x8E | Channel Selection Response | RUID, u8：0 接受、1 違反目前偏好、2 違反先前回報的偏好、3 會中斷 backhaul |
| 0x8F | Operating Channel Report | RUID, n×{operating class u8, 頻道 u8}, 目前功率 dBm（有號 8-bit） |

0x8B flags：b7-4 偏好、b3-0 原因。偏好 0=不可用、1 到 14 越大越好；沒列出的頻道視為最偏好。值 15：prplMesh 標為保留，送出時不要用。原因 0 未指定、1 非 802.11 干擾、2 網內 OBSS、3 網外 OBSS、4 功率受限、5 頻寬受限、6 裝置內干擾、7 偵測到雷達、8 會妨礙共用 radio 的 backhaul。

### 6.4 Multi-AP：量測

| Type | 名稱 | value |
|---|---|---|
| 0x93 | AP Metric Query | n×BSSID |
| 0x94 | AP Metrics | BSSID, 頻道使用率 u8（0–255）, STA 數 u16, ESP flags u8（0x80 BE、0x40 BK、0x20 VO、0x10 VI）, BE 3 bytes（必有）, 其餘 AC 依旗標各 3 bytes |
| 0x95 | STA MAC Address | STA MAC |
| 0x96 | Associated STA Link Metrics | STA MAC, n×{BSSID, 量測距今 ms u32, 下行估計 Mb/s u32, 上行 u32, 上行 RCPI u8}，每組 19 |
| 0x97 | Unassociated STA Metrics Query | operating class u8, n×{頻道 u8, k×STA MAC} |
| 0x98 | Unassociated STA Metrics Response | operating class u8, n×{STA MAC, 頻道 u8, 距今 ms u32, RCPI u8} |
| 0x99 | Beacon Metrics Query | 見下 |
| 0x9A | Beacon Metrics Response | STA MAC, 狀態 u8, n×原始 Measurement Report element（ID 39、type 5） |
| 0xA2 | Associated STA Traffic Stats | STA MAC, 七個 u32：tx bytes、rx bytes、tx 封包、rx 封包、tx 錯誤、rx 錯誤、重傳 |

- RCPI = 2 ×（dBm + 110），範圍 0–220。例：−75 dBm = 70。
- 0x99：STA MAC, operating class u8, 頻道 u8（255 表示改用後面的 channel report）, BSSID（全 FF 為萬用）, reporting detail u8, SSID 長度 u8, SSID, h×{長度 u8, operating class u8, 頻道…}, k×element ID u8。
- 0x9A 狀態：R1 為 reserved。實作看到 0x00 成功、0x40 沒有回報、0x80 STA 不支援、0xC0 未指定。以報告數量判斷，不要只看狀態。
- 0xA2 的 bytes 單位：R1 為 byte；R2 起可能是 KiB 或 MiB，由 0xB4 TLV 宣告。

### 6.5 Multi-AP：引導與其他

| Type | 名稱 | value |
|---|---|---|
| 0x9B | Steering Request | 來源 BSSID, flags u8, opportunity 視窗秒 u16, disassociation timer TU u16, n×STA MAC, m×{目標 BSSID, operating class u8, 頻道 u8} |
| 0x9C | Steering BTM Report | 來源 BSSID, STA MAC, BTM status u8, 目標 BSSID（**只在 status=0 時存在**） |
| 0x9D | Client Association Control | BSSID, u8（0 封鎖、1 解除；2、3 為後續版本）, 有效秒數 u16, n×STA MAC |
| 0x9E | Backhaul Steering Request | backhaul STA MAC, 目標 BSSID, operating class u8, 頻道 u8 |
| 0x9F | Backhaul Steering Response | backhaul STA MAC, 目標 BSSID, result u8（0 成功） |
| 0xA0 | Higher Layer Data | protocol u8（1=TR-181）, payload |
| 0xA3 | Error Code | reason u8, STA MAC |

- 0x9B flags：0x80 mandate（0 為 opportunity）、0x40 disassociation imminent、0x20 abridged。STA 數與目標數的關係：各一，或目標一個套用到全部。mandate 模式忽略 opportunity 視窗。
- 0xA3 reason：1 STA 已關聯在本 agent 的 BSS、2 STA 未關聯、3 能力報告失敗、4 backhaul STA 無法在該頻道運作、5 目標訊號太弱或找不到、6 目標拒絕認證或關聯。

## 7. WSC M1/M2

以 meshkeeper 的兩組決定性向量用獨立 Python 腳本重算：公鑰、KWA、Authenticator 全部相符 [算]。

### 7.1 金鑰

1. DH group 5：RFC 3526 1536-bit MODP，g=2。私鑰用 CSPRNG。
2. 公鑰與共享值**左補零到 192 bytes**。
3. DHKey = SHA-256(共享值 192 bytes)。
4. KDK = HMAC-SHA-256(key=DHKey, N1 ‖ M1 的 MAC ‖ N2)。N1 為 M1 nonce，N2 為 M2 nonce。
5. 展開：第 i 塊 = HMAC-SHA-256(KDK, i u32 ‖ `"Wi-Fi Easy and Secure Key Derivation"`（36 bytes，無結尾 NUL）‖ 640 u32)，i 從 1 起，接成 80 bytes。
6. 切分：AuthKey 32、KeyWrapKey 16、EMSK 32（不用）。

驗證對方公鑰：拒絕 0、1、p−1 與 ≥p 的值。prplMesh 註解提到有裝置送短於 192 bytes 的公鑰；運算前補零，但 **Authenticator 要對收到的原始 bytes 計算**。

### 7.2 加密與驗證

| 項目 | 算法 |
|---|---|
| Key Wrap Authenticator `0x101E`（8 bytes） | HMAC-SHA-256(AuthKey, 它之前的全部 settings) 前 8 bytes；放在 settings 最後 |
| Encrypted Settings `0x1018` | IV 16 ‖ AES-128-CBC(KeyWrapKey, IV, settings ‖ KWA attribute ‖ PKCS#7 padding) |
| Authenticator `0x1005`（8 bytes） | HMAC-SHA-256(AuthKey, 完整 M1 ‖ M2 不含本 attribute) 前 8 bytes；M2 最後一個 attribute |

- M1 沒有 Authenticator。agent 必須保留送出的 M1 原始 bytes 與私鑰，直到收到 M2。
- 接收順序：先驗 Authenticator，再解密、驗 padding、驗 KWA，最後才解析 settings。用常數時間比較。
- 多個 BSS：同一 CMDU 內放多個 WSC TLV，每個都是獨立完整的 M2。任何一個驗證失敗就整則放棄，保留現有設定。

### 7.3 M1 attributes（type u16、length u16）

| ID | 名稱 | 值 |
|---|---|---|
| 0x104A | Version | `10` |
| 0x1022 | Message Type | `04` |
| 0x1047 | UUID-E | 16 |
| 0x1020 | MAC Address | **AL MAC**，6 |
| 0x101A | Enrollee Nonce | 16 亂數 |
| 0x1032 | Public Key | 192 |
| 0x1004 | Auth Type Flags | u16，支援的 0x0020、0x0040 |
| 0x1010 | Encr Type Flags | u16，0x0008 AES |
| 0x100D | Connection Type Flags | `01` ESS |
| 0x1008 | Config Methods | u16，0x0480｜0x0280（虛擬／實體 push button） |
| 0x1044 | WPS State | `01` 未設定 |
| 0x1021 / 0x1023 / 0x1024 / 0x1042 | Manufacturer / Model Name / Model Number / Serial | 字串 |
| 0x1054 | Primary Device Type | 8：`00 06 00 50 F2 04 00 01` |
| 0x1011 | Device Name | 字串 |
| 0x103C | RF Bands | `01` 2.4、`02` 5、`04` 60 GHz |
| 0x1002 | Association State | u16 0 |
| 0x1012 | Device Password ID | u16 0x0004 PBC |
| 0x1009 | Configuration Error | u16 0 |
| 0x102D | OS Version | u32，最高位為 1 |
| 0x1049 | Vendor Extension（WFA） | `00 37 2A` ＋ `00 01 20`（Version2 = 2.0） |

### 7.4 M2 attributes

依序：0x104A、0x1022=`05`、0x101A（抄 M1）、0x1039 Registrar Nonce 16、0x1048 UUID-R 16、0x1032、0x1004、0x1010、0x100D、0x1008、0x1021、0x1023、0x1024、0x1042、0x1054、0x1011、0x103C、0x1002=1、0x1009=0、0x1012=4、0x102D、0x1049、0x1018、0x1005。

接收端不要依賴順序，只要求 0x1005 是最後一個。必查：message type、Enrollee Nonce 與自己的 M1 相符。

### 7.5 解密後的 settings

| ID | 名稱 | 值 |
|---|---|---|
| 0x1045 | SSID | 0–32 |
| 0x1003 | Auth Type | u16：0x0020 WPA2-PSK、0x0040 SAE、0x0060 混合 |
| 0x100F | Encr Type | u16：0x0008 AES |
| 0x1027 | Network Key | 8–64 |
| 0x1020 | MAC Address | 6，**接收端忽略** |
| 0x1049 | Vendor Extension | `00 37 2A` ＋ subelements |
| 0x101E | Key Wrap Authenticator | 8 |

WFA subelement 格式為 ID u8、長度 u8、值。Multi-AP 為 ID `06`、長度 1：

| bit | 意義 |
|---|---|
| 0x80 | backhaul STA |
| 0x40 | backhaul BSS |
| 0x20 | fronthaul BSS |
| 0x10 | teardown |
| 0x08、0x04 | 不允許 Profile-1、Profile-2 backhaul STA（R2 起） |

fronthaul 為 `06 01 20`，backhaul 為 `06 01 40`，共用為 `06 01 60`。teardown：拆除該 radio 的所有 Multi-AP BSS，其他欄位不看。controller 不想在某 radio 提供 BSS 時，送一個 teardown M2。

### 7.6 各實作不一致處

| 點 | 差異 | 我們的做法 |
|---|---|---|
| settings 內的 MAC | 規格說法有 BSSID 與 enrollee MAC 兩種；prplMesh 送 RUID；meshkeeper 送 M1 MAC；meshComms 忽略 | 送 M1 的 MAC；接收忽略 |
| Vendor Extension | iopsys 先放 Version2 再放 `06`；meshkeeper 只放 `06` | 迴圈解析全部 subelement，也容許多個 0x1049 |
| Primary Device Type | iopsys M1 的 OUI 後一 byte 與常見值不同 | 不檢查 |
| auth type | 各家對 SAE 旗標支援不同 | 對方 M1 沒宣告 0x0040 時只給 WPA2-PSK |

## 8. 流程

### 8.1 Agent

| 狀態 | 動作 | 離開條件 |
|---|---|---|
| SEARCH | 每頻段送 0x0007（flags 0xC0） | 收到 0x0008：MID 相符、role 為 registrar、0x80 含 controller |
| WAIT_M2 | 每 radio 送一則 M1 給 controller 的 AL MAC | 收到有效 M2；5 秒逾時回 SEARCH |
| CONFIGURED | 套用、送 0x0001；之後定期 search 當心跳 | 收到 0x000A：對**所有** radio 重送 M1，不看頻段欄位；controller 失聯：**保留設定**並回 SEARCH |

- 對收到的 settings 算 hash，**相同就不重啟無線**。iopsys 與 meshkeeper 都這樣做；套用會中斷所有用戶，也可能弄斷正在使用的 backhaul。
- 先套用所有 radio 再一次重載。backhaul 所在的 radio 最後動。
- 發現兩個 controller 時不要換邊，只記錄。iopsys 在此情況拒絕 M2。

### 8.2 Controller

1. 收 0x0007：若自己支援該頻段，單播回 0x0008（同 MID）。
2. 收 M1：由 0x85 取得 RUID 與 BSS 上限，由 0x103C 取得頻段，回 M2。BSS 數不可超過上限。
3. 首次設定後依序送 0x0002、0x8001、0x8003。
4. 收 0x0001 就送 0x0002 更新拓樸；1 秒內多則合併。
5. 憑證變更時送 0x000A，等各 agent 重送 M1。

只從會說明自己是 agent 的訊息（0x0007 或含 0x80 的 0x0003）建立節點。meshkeeper 遇過內容全零的 0x893A 訊框。

### 8.3 引導弱用戶

1. 用 0x8A 設定回報間隔與 RCPI 門檻；agent 以 0x800C 定期回報，必要時用 0x800D 查單一 STA。
2. 用戶持續低於門檻時，用 0x8011 要它量測另一台的 BSSID。未關聯 STA 量測（0x800F）需驅動支援，留待後續。
3. 目標明顯較好時送 0x8014：mandate、abridged，附目標 BSSID、operating class、頻道。
4. 收 0x8015。status 0 且之後有 0x92 加入事件才算成功。
5. 拒絕時退避。必要時才用 0x8016 在原 BSS 短暫封鎖，並限制時間。

起始參數（meshkeeper 現場值，非規格）：agent 側低於 −65 dBm 且目標好 10 dB 以上；router 側低於 −75 dBm 持續 20 秒；引導後 5 分鐘不再動，每次失敗加倍，上限 80 分鐘；讀值 30 秒內有效；beacon 查詢每用戶最多 60 秒一次；agent 回報裝置不支援（狀態 0x80）時，同一基地台 60 分鐘內不再問。先做「只記錄不執行」模式。

### 8.4 Backhaul 上線

**乙太網**：接上即可。介面出現 → Topology Discovery＋LLDP → SEARCH。不需要 WPS。

**Wi-Fi（PBC）**：

1. 兩邊按鈕。controller 端**只在 fronthaul BSS** 廣播 WPS PBC，視窗 120 秒。
2. 新裝置的 backhaul STA 做 WPS，其 M1 的 WFA 擴充帶 `06 01 80`。
3. AP 端見到此 bit，在 M8 給 **backhaul** 的 SSID 與金鑰，不是 fronthaul 的。
4. STA 用新憑證連 backhaul BSS，(Re)Association Request 帶 Multi-AP IE，之後用 4-address。
5. 介面加入 bridge，走 §8.1。

這裡的 WPS 是空中的 EAP-WSC（M1 到 M8），與 1905 內只有 M1、M2 的流程不同。

Multi-AP IE：`DD len 50 6F 9A 1B` ＋ subelements。`06 01 <bits>` 同 §7.5；`07` 為 profile，`08` 為 VLAN（R2 起）。backhaul STA 填 0x80；AP 在 Association Response 填 0x40 和／或 0x20，只回給帶 IE 的 STA。

若用 hostapd／wpa_supplicant（[README-MULTI-AP](https://git.w1.fi/cgit/hostap/plain/hostapd/README-MULTI-AP)）：`multi_ap=1` backhaul、`2` fronthaul、`3` 兩者；`multi_ap_backhaul_ssid`、`multi_ap_backhaul_wpa_passphrase`；STA 端 `multi_ap_backhaul_sta=1`、`WPS_PBC multi_ap=1`。OpenWrt 預設的 wpad-basic-mbedtls **沒有** WPS 與 WNM，wpad-mbedtls 才有。我們使用 mt_wifi 驅動時，由驅動端的 WPS 處理，見 `driver-interface.md`。

meshkeeper 記錄：25.12 的 hostapd 不會用 WPS 交付剛好 8 字元的 backhaul 金鑰（上游 `6ac9cf15c965` 已修）。backhaul 金鑰請用 63 字元以內的長亂數。

## 9. v1 範圍

**要做**：0x0000–0x0003、0x0007–0x000A、0x8000–0x8003、0x8008、0x800B–0x800E、0x8011、0x8012、0x8014–0x8016、LLDP 送出、relay、去重、收分段、WSC M1/M2。
**只回應**：0x0005、0x8004、0x8006、0x8009。
**延後**：0x000B、0x000C、0x000D、0x800F、0x8010、0x8013、0x8017–0x801A、全部 R2 以上。

只做自家兩台互通時，「只回應」類可再延後；接其他廠牌的 controller 前必須補齊。

安全：1905 R1 **沒有驗證也沒有加密**。同一 L2 上的任何裝置都能冒充 controller 或 agent 並取得 Wi-Fi 密碼。所以：

- 只在 LAN bridge 成員與 backhaul 介面收送，絕不在 WAN 或訪客網路。
- controller 只對已核准的 AL MAC 發 M2；新 agent 需按鈕或在 UI 核准。AL MAC 可偽造，這只降低風險。
- agent 只接受使用者確認過的 controller AL MAC（`meshd ctl join`），在那之前不送 M1；更換也要人工確認。
- 所有長度欄位都視為惡意輸入。用 `std::span` 讀取器、集中邊界檢查，並做 fuzz。
- 用獨立使用者，只給 `CAP_NET_RAW`；金鑰與密碼不進 log。

## 10. 測試資料與工具

### 10.1 Wireshark／tshark

解碼器會驗 CMDU、TLV 與 WSC 內容，適合當第三方檢查：

`tshark -r out.pcap -Y ieee1905 -V`；找問題：`tshark -r out.pcap -Y "ieee1905 && (_ws.malformed || _ws.expert.severity >= 0x600000)"`。

請用最新的 5.0.x 或自編 master。2026-10 到 12 月間仍有修正：分段 hash 溢位（release-5.0 `7b2e9796`）、MIC 溢位與長度錯誤（`c72e96cf`）、802.11 內容處理（`1475bea0`）；master 另有 TLV 長度處理 `86fbfef8`。沒有確認各修正進了哪個發行版。解碼器與自己結果不同時，不要直接認定是自己錯。

### 10.2 公開擷取檔（Wireshark issue 附件）

| Issue | 內容 |
|---|---|
| [19737](https://gitlab.com/wireshark/wireshark/-/issues/19737) | 商用 agent 完整流程，524 個 1905 訊框：search、M1/M2、metrics。包在 TZSP（UDP 0x9090）內 |
| [18042](https://gitlab.com/wireshark/wireshark/-/issues/18042) | 0x8005 與 ACK、CAC |
| [16660](https://gitlab.com/wireshark/wireshark/-/issues/16660) | 分段的 0x0003，適合測重組 |
| [16044](https://gitlab.com/wireshark/wireshark/-/issues/16044) | 未關聯 STA 查詢 |

附件沒有另附授權，且可能含真實 MAC 與 SSID：只在本機使用，**不要放進會公開的 repo**。

### 10.3 向量

| 來源 | 內容 |
|---|---|
| meshkeeper `src/testdata/wsc_vectors.zig`（MIT） | 兩組完整、固定亂數的 M1/M2，**最有用**；保留 MIT 聲明即可收入測試 |
| hostapd `tests/hwsim/test_ap_wps.py`（BSD） | 獨立的 Python WSC 實作，可自行產生向量；沒有現成的 M1/M2 位元組 |
| hostapd `tests/hwsim/test_multi_ap.py` | 15 個 Multi-AP onboarding 測試，需 mac80211_hwsim |
| hostapd `tests/test-sha256.c` | HMAC、SHA-256 已知答案 |
| prplMesh `framework/common/test/encryption_test.cpp` | DH、AES、KWA 測試 |

### 10.4 建議驗收順序

1. 單元：meshkeeper 向量重現 M2；自己產生的 M1/M2 互解。
2. 解析器：餵 10.2 擷取檔，與 tshark 結果比對；用 libFuzzer＋ASan/UBSan。
3. netns：我們的 controller 對我們的 agent，含三節點 relay 與封包遺失。
4. 我們的 agent 對 prplMesh controller，再反過來；假驅動後端。
5. 兩台實機乙太網 backhaul，再做 Wi-Fi backhaul。

## 11. 平台函式庫（OpenWrt 25.12.7）

| 套件 | 版本 | apk → 解開 | 授權 | 說明 |
|---|---|---|---|---|
| GCC | 14.3.0 | | | 預設工具鏈，musl 1.2.5；專案使用 `-std=c++23` |
| **libstdcpp6** | 14.3.0-r5 | **643,416 bytes → 約 2.10 MB** | GPL-3.0＋Runtime Library Exception [憶] | 預設韌體沒有，要加進映像 |
| libmbedtls21 | 3.6.8 | 345 KB → 728 KB | Apache-2.0 OR GPL-2.0-or-later | 預設已有 |
| libubox | 2026-11-02 `ff13b89e` | 33 KB → 67 KB | ISC | 預設已有 |
| libubus | 2026-06-28 `24864e78` | 13 KB → 30 KB | LGPL-2.1 | 預設已有 |
| libnl-tiny1 | 2025-12-02 `40493a65` | 17 KB → 39 KB | LGPL-2.1 | 預設已有 |
| libopenssl3 | 3.5.10 | 2.03 MB → 5.0 MB | Apache-2.0 [憶] | 太大，不建議 |

- **加密用 mbedTLS**：查過 25.12.7 的 libmbedtls21 二進位，含 `mbedtls_dhm_calc_secret`、`mbedtls_mpi_exp_mod`、`mbedtls_md_hmac`、`mbedtls_aes_crypt_cbc`、`mbedtls_sha256`、`mbedtls_ctr_drbg_random`，足夠做 §7，不需另加函式庫。DHM 屬舊式 API；包一層自己的介面，日後換版較容易。
- **C++20 支援**（[GCC 14.3 libstdc++ 狀態](https://gcc.gnu.org/onlinedocs/gcc-14.3.0/libstdc++/manual/manual/status.html)）：concepts、ranges、span、coroutines、jthread、source_location、`std::format` 都有。專案已改用 C++23，`std::expected` 也可以用。`std::format` 與 iostream 會增加體積，可用 `snprintf`。
- **事件迴圈**：libubox 的 uloop，單執行緒，可直接接 ubus。`utils.h` 與 `libubus.h` 有 C++ 保護，但 `uloop.h`、`blob.h`、`list.h` 沒有 `__cplusplus` 區塊。把 uloop／ubus 包在小型 C 檔內，或自己加 `extern "C"`；另一個選擇是自寫 epoll＋timerfd，只讓 ubus 的 fd 掛進來。
- **體積**：動態 libstdc++ 約多 2.1 MB，相對 77 MB 可用 flash 沒問題。若只有一支 daemon，可比較 `-static-libstdc++ -static-libgcc -Wl,--gc-sections`。建議旗標 `-Os -flto`，視需要 `-fno-rtti`。未實際量測。
- **程序劃分**：建議單一程序、三個模組（1905、agent、controller），省一份執行期記憶體；模組間仍用訊息介面，方便在主機上單獨測試。

## 12. 未能查證

1. 所有規格條文，尤其：必要 TLV 數量、1 秒規則、0x8005 是否需 ACK、0x9A 狀態值、超長 TLV 的分段方式。
2. 規格註冊後是否免費、可取得哪些版本；IEEE 1905.1 的實際價格。
3. libeasy 的真正授權（需問 iopsys）。
4. 對手程式能否在目前的 Docker 上順利建置：沒有試過。
5. prplMesh 20 MB 是專案文件的說法，沒有量測；iopsys 與自寫版的 RAM 沒有數字。
6. mt_wifi 驅動環境下，硬體交換器與加速路徑是否會轉送 1905 multicast：需實機測試。
7. 各 Wireshark 修正進了哪個發行版。
