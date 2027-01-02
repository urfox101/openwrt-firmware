# openwrt-firmware

以**官方 OpenWrt**（目前 25.12.7）組裝的路由器韌體，用來取代 ImmortalWrt 版的 `ea0326gmp-firmware`。

| 機型 | 用途 | 官方 profile |
|---|---|---|
| Nokia EA0326GMP | AP，也可以當路由器 | `nokia_ea0326gmp` |
| JDCloud RE-CP-03 | 主路由器（PPPoE） | `jdcloud_re-cp-03` |
| ASUS TX-AX6000（天選）、TUF-AX6000 | AP（尚未實機測試） | `asus_tuf-ax6000` |

每個機型有兩份獨立的韌體，差別在 Wi-Fi 驅動。**預設使用 mtwifi**，mt76 是備案。

| 項目 | `mtwifi`（預設） | `mt76` |
|---|---|---|
| Wi-Fi 驅動 | 聯發科 mt_wifi | OpenWrt 內建的 mt76 |
| 核心 | 官方原始碼加上聯發科的 patch，自行編譯 | 官方原版，可直接安裝官方的 `kmod-*` |
| 多台 AP | EasyMesh（meshd） | 每台各自設定，usteer 引導裝置；沒有網路線時用 802.11s |
| 硬體加速 | 晶片的 HNAT（TurboACC） | 軟體 flow offloading |
| App 管制 | DNS 與連線的第一批封包（appguard） | DNS |
| Wi-Fi 中繼 | EA0326GMP 有 | 沒有 |
| 自動辨識 WAN 孔 | 有，TX-AX6000 除外 | 沒有 |
| 頻道分析 | 自製頁面 | OpenWrt 內建頁面 |
| 限速 | eqos-mtk | 沒有 |

其他套件都來自官方 ImageBuilder。`mtwifi` 不能安裝官方的 `kmod-*`，因為核心不同。

## 更換驅動

刷入另一份韌體並保留設定即可。第一次開機時，兩個方向都會轉換 Wi-Fi 名稱、密碼、頻道和 VLAN 的 Wi-Fi，舊檔留在 `/etc/config-wireless.*`。無線回程和中繼不會轉換。EasyMesh 只能在 `mtwifi` 之間使用。

## NAT 類型

路由器首頁可以選擇，設定存在 `/etc/config/panelnat`，預設是連接埠限制型。只影響 IPv4。

| 選項 | 作用 |
|---|---|
| 全錐形 | 裝置連網時使用的 UDP 連接埠（1024 以上），任何外部位址都能連入；5 分鐘沒有使用就關閉。路由器自己開放的連接埠不受影響 |
| 連接埠限制型 | 只有裝置連過的位址和連接埠能回應 |
| 對稱型 | 每條連線使用隨機的對外連接埠 |

規則放在獨立的 `inet panel_nat` 表，不需要另外的核心模組。

## mtwifi 接收錯誤

在 AP 上執行 `iwpriv ra0 rx errors` 或 `iwpriv rax0 rx errors`，用兩次讀值的差額比較相同時間內的變化。查詢不會重設計數器。驅動依頻段和 OMAC 找到唯一啟用的 AP 介面，避免不同頻段使用相同 OMAC 時把錯誤記到第一個介面。

| 統計範圍 | 欄位與意義 |
|---|---|
| 計入該介面的 `rx_errors` | `no_peer` 找不到可用的用戶端或介面、`denied` 接收檢查拒絕、`data_8023` 和 `data_80211` 對應資料處理失敗、`cipher` 進入解密錯誤計數分支、`warp_err` 硬體加速回報的錯誤 |
| 另列的介面統計 | `warp_drop` 為硬體回報的丟棄數，不重複加進錯誤總數 |
| 頻段共用 | `band_unmapped` 無匹配介面、`band_ambiguous` 多個介面匹配、`band_icv` 與 `band_mic` 為接收檢查觀察到的完整性錯誤旗標 |
| 整張網卡 | `invalid_band` 接收描述元的頻段超出範圍 |

頻段和網卡統計僅供診斷，不能加總到介面的錯誤。各欄位為獨立累計，流量進行中查詢可能有時間差。無線 FCS 請看 `iwpriv ra0 stat` 或 `iwpriv rax0 stat` 的 `Rx with CRC`。本次修補同時變更 mt_wifi 與 mtk_warp_proxy 共用的資料結構，應使用同一版建置的模組。

`data_8023` 是 `dup_8023`（重複訊框）、`invalid_amsdu_8023`（無效 A-MSDU）和 `other_8023`（其他處理失敗）的合計。加總 `rx_errors` 時只計一次。通過前置檢查後的 Null、QoS Null 等無資料訊框另列為 `nodata_8023`，不增加接收錯誤或丟棄總數。這個計數不能直接當作省電事件數。

驅動重新產生 `DBDC_card0.dat` 時會先驗證合併內容，再截斷舊檔並完成短寫入。若寫入失敗，核心會記錄錯誤，雙頻仍使用記憶體中的合併設定。

## 更新 OpenWrt

所有修改都在 `mtwifi/`，沒有另外維護一份 OpenWrt：

- `patches/`：修改 OpenWrt 原有的檔案
- `files/`：新增的檔案，包含核心 patch、驅動和工具
- `config/`：要編譯的模組、程式與驅動選項

改 `VERSION` 就會換版本；也可以在 Actions 手動輸入版本試試。`check` 會先列出套不上的 patch，全部通過才開始編譯。

## ASUS TX-AX6000

使用 TUF-AX6000 的官方 profile。預設是有線 AP：六個網路孔都屬於區網，位址由主路由器分配。

USB 孔可以接：

| 裝置 | 用法 |
|---|---|
| 硬碟、隨身碟 | 插上就會掛載在 `/mnt/usb/<名稱>`，支援 FAT32、exFAT、NTFS、ext4。沒有正常關閉的 NTFS 只能讀取 |
| 電腦存取 | 網路分享 `\\TX-AX6000\usb`，帳號 `usb`。密碼在「Time Machine」頁設定，在那之前沒有人能進入 |
| 電視播放（DLNA） | 預設關閉，在「服務」的 miniDLNA 開啟。沒有密碼，同一個區網的裝置都看得到 |
| 印表機 | 預設關閉，在「服務」的 p910nd 開啟，電腦用 RAW 連接埠 9100 連線 |

下面四項是自己寫的獨立模組，都預設關閉，各有程式、服務、設定檔和管理頁。只在 `mtwifi` 版：

| 模組 | 功能 | 限制 |
|---|---|---|
| `downloads` | 下載到硬碟，支援 HTTP、HTTPS、FTP、種子檔和磁力連結。網址由 `curl` 傳輸，BT 引擎是自己寫的。中斷後會續傳 | 沒有 DHT 和加密連線，磁力連結要附 tracker。只主動連出，不接受連入。完成後不做種。只用 IPv4 |
| `ftp-share` | FTP 伺服器，一個帳號，可設為只能讀取 | 沒有加密，只有區網連得到。只支援被動模式 |
| `time-machine` | 讓 Mac 自動找到備份磁碟，並限制容量 | 檔案傳輸仍由 Samba 處理，這個模組負責廣播和設定。硬碟要用 ext4 |
| `mobile-net` | 4G/5G 網卡與 Android 手機 | 支援自己撥號的網卡（CDC、RNDIS、NCM）和 MBIM。不支援 QMI 網卡和 iPhone。只用 IPv4 |

要拿掉其中一個，從 `variants/mtwifi/tuf-ax6000.packages` 刪除程式和它的 `luci-app-*`。

行動網路不會改變這台自己的路由，只轉送區網裝置交給它的流量。寬頻斷線時要自動切換，必須在主路由器把這台設為備援閘道。

拔除硬碟前，先在「系統」的掛載點頁面卸載。

檔案是 `*-sysupgrade.bin`，只能從已經在執行的 OpenWrt 刷入，不能在華碩的管理頁上傳。請先依 [OpenWrt 的說明](https://openwrt.org/toh/asus/tuf-ax6000)裝好官方版，確認網路孔和 Wi-Fi 正常，並備份 `Factory`（無線校正資料，每台不同，遺失無法復原）。

## 目錄

- `packages/`：自製的頁面與服務，直接放進映像
- `common/`：共用的套件清單與預設值
- `devices/`：各機型的套件清單與檔案
- `variants/`：兩種驅動各自的套件清單與檔案
- `mtwifi/`：核心與驅動，見上面
- `tests/`：設定轉換測試，以及用 qemu 執行映像裡的程式

## 建置

推送到 `main` 會自動執行，也可以在 Actions 手動啟動。只改了套件時，在 `packages` 填入目錄（例如 `own/meshd mtk/drivers/mt_wifi`，可用的列在 `mtwifi/config/directories`），就只編譯這些套件，不產生韌體。在 Linux 上：

```sh
sh build.sh ea0326gmp mt76 <ImageBuilder 目錄> out
```

`mtwifi` 要先編譯核心並放進 ImageBuilder，步驟見 `.github/workflows/firmware.yml`。

## 從 ImmortalWrt 版升級

分割區和開機程式相同，可以用 `sysupgrade` 並保留設定。
