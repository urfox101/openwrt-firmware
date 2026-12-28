# openwrt-firmware

以**官方 OpenWrt**（目前 25.12.7）組裝的路由器韌體，用來取代 ImmortalWrt 版的 `ea0326gmp-firmware`。

| 機型 | 用途 | 官方 profile |
|---|---|---|
| Nokia EA0326GMP | AP，也可以當路由器 | `nokia_ea0326gmp` |
| JDCloud RE-CP-03 | 主路由器（PPPoE） | `jdcloud_re-cp-03` |

映像由官方 ImageBuilder 組成，核心、驅動和套件都是官方編譯的，所以 `kmod-*` 可以直接從官方套件庫安裝。

## 和 ImmortalWrt 版的差別

| 項目 | ImmortalWrt 版 | 這一版 |
|---|---|---|
| Wi-Fi 驅動 | 聯發科 mt_wifi（封閉） | mt76（開源） |
| 多台 AP | EasyMesh（meshd）同步 Wi-Fi 設定 | 每台各自設定，usteer 引導裝置；沒有網路線時用 802.11s |
| Wi-Fi 中繼 | repeater-link | 沒有 |
| 頻道分析 | 自製頁面 | OpenWrt 內建頁面 |
| 硬體加速 | TurboACC（HNAT） | 預設關閉，可在防火牆開啟 flow offloading |
| 自動辨識 WAN 孔 | wan-detect | 還沒有 |
| 限速 | eqos-mtk | 沒有 |

## 目錄

- `packages/`：自製的頁面與服務，直接放進映像
- `common/`：兩台共用的套件清單與預設值
- `devices/`：各機型的套件清單與檔案
- `tests/`：設定轉換測試，以及用 qemu 執行映像裡的程式

## 建置

推送到 `main` 會自動執行，也可以在 Actions 手動啟動。在 Linux 上：

```sh
sh build.sh ea0326gmp <ImageBuilder 目錄> out
```

## 從 ImmortalWrt 版升級

分割區和開機程式相同，可以用 `sysupgrade` 並保留設定。第一次開機時會把 Wi-Fi 名稱、密碼、頻道和 VLAN 的 Wi-Fi 轉成新驅動的格式，舊檔留在 `/etc/config-wireless.mtwifi`。
