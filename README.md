# openwrt-firmware

以**官方 OpenWrt**（目前 25.12.7）組裝的路由器韌體，用來取代 ImmortalWrt 版的 `ea0326gmp-firmware`。

| 機型 | 用途 | 官方 profile |
|---|---|---|
| Nokia EA0326GMP | AP，也可以當路由器 | `nokia_ea0326gmp` |
| JDCloud RE-CP-03 | 主路由器（PPPoE） | `jdcloud_re-cp-03` |

每個機型有兩份獨立的韌體，差別在 Wi-Fi 驅動。**預設使用 mtwifi**，mt76 是備案。

| 項目 | `mtwifi`（預設） | `mt76` |
|---|---|---|
| Wi-Fi 驅動 | 聯發科 mt_wifi | OpenWrt 內建的 mt76 |
| 核心 | 官方原始碼加上聯發科的 patch，自行編譯 | 官方原版，可直接安裝官方的 `kmod-*` |
| 多台 AP | EasyMesh（meshd） | 每台各自設定，usteer 引導裝置；沒有網路線時用 802.11s |
| 硬體加速 | 晶片的 HNAT（TurboACC） | 軟體 flow offloading |
| App 管制 | DNS 與連線的第一批封包（appguard） | DNS |
| Wi-Fi 中繼、自動辨識 WAN 孔 | EA0326GMP 有 | 沒有 |
| 頻道分析 | 自製頁面 | OpenWrt 內建頁面 |
| 限速 | eqos-mtk | 沒有 |

其他套件都來自官方 ImageBuilder。`mtwifi` 不能安裝官方的 `kmod-*`，因為核心不同。

## 更換驅動

刷入另一份韌體並保留設定即可。第一次開機時，兩個方向都會轉換 Wi-Fi 名稱、密碼、頻道和 VLAN 的 Wi-Fi，舊檔留在 `/etc/config-wireless.*`。無線回程和中繼不會轉換。EasyMesh 只能在 `mtwifi` 之間使用。

## 更新 OpenWrt

所有修改都在 `mtwifi/`，沒有另外維護一份 OpenWrt：

- `patches/`：修改 OpenWrt 原有的檔案
- `files/`：新增的檔案，包含核心 patch、驅動和工具
- `config/`：要編譯的模組、程式與驅動選項

改 `VERSION` 就會換版本；也可以在 Actions 手動輸入版本試試。`check` 會先列出套不上的 patch，全部通過才開始編譯。

## 目錄

- `packages/`：自製的頁面與服務，直接放進映像
- `common/`：共用的套件清單與預設值
- `devices/`：各機型的套件清單與檔案
- `variants/`：兩種驅動各自的套件清單與檔案
- `mtwifi/`：核心與驅動，見上面
- `tests/`：設定轉換測試，以及用 qemu 執行映像裡的程式

## 建置

推送到 `main` 會自動執行，也可以在 Actions 手動啟動。在 Linux 上：

```sh
sh build.sh ea0326gmp mt76 <ImageBuilder 目錄> out
```

`mtwifi` 要先編譯核心並放進 ImageBuilder，步驟見 `.github/workflows/firmware.yml`。

## 從 ImmortalWrt 版升級

分割區和開機程式相同，可以用 `sysupgrade` 並保留設定。
