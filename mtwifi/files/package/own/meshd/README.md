# meshd

自製的小型 EasyMesh Release 1 agent 與 controller，給使用 MediaTek mt_wifi 驅動程式的 Nokia EA0326GMP（MT7981）與 JDCloud RE-CP-03（MT7986）。一個程式取代原廠的 mapd、wapp 與 1905daemon。

狀態：開發中，預設停用。在三台實機上試過：主控交付設定給成員、無線回程、拔線與接回時的切換、還原。還沒有在實機上試過：漫遊引導、兩台成員同時走無線回程、用戶在主控與無線成員之間移動。

## 功能

- 主控把自己的 Wi-Fi 設定交給已核准的成員
- 顯示拓樸、每台的用戶與訊號
- 引導訊號弱的用戶換到較近的一台（預設只記錄，不執行）
- 沒有網路線時用 Wi-Fi 連到主控（4-address），並避免形成迴圈

## 使用

1. 每一台：`meshd-prepare enable`，然後重新開機。`meshd-prepare check` 可查看狀態。中繼模式使用中時會拒絕。
2. 主控：`uci set meshd.main.role=controller; uci set meshd.main.enabled=1; uci commit meshd; /etc/init.d/meshd start`
3. 成員：同上，`role=agent`。
4. 成員：`meshd ctl status` 的 `agent.controllers` 列出聽到的主控。確認 `al_mac` 是自己的主控後執行 `meshd ctl join <mac>`。在這之前，成員不會要求也不接受任何設定。
5. 主控：`meshd ctl status` 找到成員的 `al_mac`，確認是自己的機器後執行 `meshd ctl approve <mac>`。

第 4、5 步的順序不拘，兩邊都確認過才會交出設定。

| 指令 | 用途 |
|---|---|
| `meshd ctl status` | 完整狀態（JSON，不含密碼） |
| `meshd ctl approve <mac>`／`remove <mac>` | 核准或移除成員 |
| `meshd ctl steering on`／`dry-run`／`off` | 漫遊引導，可加 `band_steering=1`（同一台的 2.4 和 5 GHz 之間也切換）、`weak_dbm=`、`better_by_db=`、`weak_for=`、`quiet_time=` |
| `meshd ctl join <mac>` | 成員確認要加入的主控，會記住。已綁定別台時改為這一台 |
| `meshd ctl forget-controller` | 成員解除與主控的綁定，並停用無線回程，之後要再 `join` 才會加入。只靠 Wi-Fi 連線的成員之後要接網路線才連得到 |
| `meshd ctl restore` | 停用 Mesh，還原第一次變更前的 Wi-Fi 設定 |

每個指令都輸出一行 JSON。成功為 `{"ok":true}`，結束碼 0；失敗為 `{"ok":false,"error":"中文說明"}`，結束碼 1。指令寫錯時沒有 JSON，結束碼 2。meshd 沒有回答時，錯誤回覆多一個 `running`（`status` 的例外見下）。

主控開啟 `uplink.enabled` 時，會在 `uplink.band` 的頻段多開一個隱藏網路 `mesh-xxxxxx` 專供無線回程，密碼是亂數，存在 `/etc/meshd/backhaul`（停用後仍保留）。主要 Wi-Fi 不會變更，之後改它的名稱或密碼也不影響回程。

- 第一次開啟時，兩個頻段的 Wi-Fi 都會中斷一下。
- 該頻段要先設成固定頻道：5 GHz 用 36 到 48 或 149 以上，2.4 GHz 用任一固定頻道。否則不提供回程，原因在 `problems`。使用中改成自動頻道，只靠 Wi-Fi 的成員會斷線；改回固定頻道後，成員會自動再嘗試連線。
- 成員第一次加入時 Wi-Fi 會重新啟動兩次：先套用網路，知道要連哪個 AP 後再開啟回程。

無線回程只會連到主控本機的 AP，不會連到其他成員。對象（BSSID 與頻道）由主控告知，存在 `/etc/meshd/uplink`，重新開機後沿用。

設定在 `/etc/config/meshd`。`role` 為 `auto` 時：曾核准過成員就是主控，否則是成員。成員在 `join` 並被核准前不會改變任何設定。

兩個頻段的 Wi-Fi 名稱不同時，成員會在兩個頻段都廣播所有名稱。不想要的話，兩個頻段請用相同的名稱與密碼。

`uplink.enabled` 在成員是「使用無線回程」，在主控是「提供無線回程」。

成員的 `uplink.on_demand`（預設 `1`）：有網路線通到主控時收起無線回程，無線電用自己的頻道；拔線 5 秒後才啟用，Wi-Fi 會重新啟動，實測約 43 秒恢復。接回網路線並確認 60 秒後再收起。網路線有插但約 5 分鐘聽不到主控時也會啟用。收起時狀態是 `standby`，連線資料存在 `/etc/meshd/uplink` 與 `/etc/meshd/uplink-network`。設成 `0` 會一直保持連線，切換較快，但 5 GHz 要和主控同頻道。

## `meshd ctl status` 的 JSON

輸出是一行，以下為了閱讀才換行。所有欄位一定存在；沒有值時是 `null`、空字串或空陣列。不含任何 Wi-Fi 密碼。

```
{
  "ok": true,
  "running": true,
  "version": "0.1.0",
  "enabled": true,
  "role": "controller",
  "configured_role": "auto",
  "al_mac": "42:f8:e1:12:34:56",
  "driver": "ready",
  "repeater": false,
  "problems": ["..."],
  "ports": [
    {"name": "lan1", "mac": "...", "media_type": 1, "wireless": false},
    {"name": "rax0", "mac": "...", "media_type": 264, "wireless": true, "bssid": "...", "station": false, "channel": 36}
  ],
  "uplink": {
    "enabled": false, "band": "5g", "state": "off",
    "associated": false, "four_address": false, "bridged": false,
    "target": {"bssid": "...", "channel": 36}
  },
  "self": { 同 nodes 的一個元素 },
  "agent": {
    "state": "configured", "controller": "...", "bound_to": "...", "reachable": true, "problem": "",
    "controllers": [{"al_mac": "...", "name": "..."}],
    "uplinks": {"2g": {"bssid": "...", "channel": 6}, "5g": {"bssid": "...", "channel": 36}}
  },
  "networks": [{"ssid": "...", "security": "wpa2-wpa3", "fronthaul": true, "backhaul": false}],
  "approved": ["..."],
  "nodes": [
    {
      "al_mac": "...", "name": "...", "local": false, "approved": true, "online": true, "configured": true,
      "last_seen": 3, "uplink": "...", "wireless_uplink": false, "note": "",
      "radios": [{"ruid": "...", "band": "5g", "channel": 36, "utilization": 40}],
      "networks": [{"bssid": "...", "ssid": "..."}],
      "clients": [{"mac": "...", "bssid": "...", "signal": -60, "down_mbps": 866, "up_mbps": 650, "seconds": 120}]
    }
  ],
  "steering": {
    "enabled": false, "dry_run": true, "band_steering": false, "weak_dbm": -72, "better_by_db": 10, "weak_for": 20, "quiet_time": 300,
    "log": [{"seconds_ago": 5, "station": "...", "from": "...", "to": "...", "result": "..."}]
  }
}
```

| 欄位 | 說明 |
|---|---|
| `running` | `false`：程式沒有執行，內容讀自設定檔（見下） |
| `enabled` | 設定檔的開關。執行 `restore` 之後會是 `running` 為 `true` 而 `enabled` 為 `false` |
| `role` | 實際的角色：`controller`、`agent` |
| `configured_role` | 設定的角色：`auto`、`controller`、`agent` |
| `al_mac` | 本機在 Mesh 裡的位址，核准時用。讀不到時是 `00:00:00:00:00:00` |
| `driver` | `ready`；`off`（未啟用，執行 `meshd-prepare enable`）；`restart-needed`（要重新開機）；`unknown` |
| `repeater` | 舊的中繼模式使用中，這時不會用無線回程 |
| `problems` | 要顯示給使用者的中文句子 |
| `ports[].media_type` | 1905 的數值：0 是 100 Mbit/s，1 是 1 Gbit/s 以上，256 到 264 是 Wi-Fi，65535 不明。`bssid`、`station`、`channel` 只有 `wireless` 為 `true` 時才有；`station` 為 `true` 是無線回程 |
| `uplink` | 成員的無線回程。在主控上 `enabled` 表示提供回程，`state` 一律是 `off` |
| `uplink.state` | `off`；`connecting`；`checking`（檢查會不會形成迴圈）；`standby`（網路線已連到同一個 LAN，不需要）；`active`（使用中）；`blocked`（偵測到迴圈，暫停一段時間） |
| `uplink.target` | 目前設定要連的 AP，沒有時為 `null` |
| `self` | 本機。沒有執行時為 `null` |
| `agent` | 本機的成員功能。主控也有，固定是已設定；要分辨角色請看 `role`。沒有執行或執行 `restore` 之後為 `null` |
| `agent.state` | `searching`；`waiting-for-confirmation`（聽到主控，等使用者執行 `join`）；`waiting-for-approval`；`waiting-for-settings`；`configured` |
| `agent.controller`、`agent.bound_to` | 已確認的主控；設定檔裡綁定的主控。可為 `null` |
| `agent.controllers` | 最近聽到的主控，最多 16 台。`name` 是對方自報的名稱，不可信任，可為空字串 |
| `agent.uplinks` | 主控可供無線回程的 AP。頻段不明時沒有該鍵，所以可能是 `{}` |
| `networks` | 主控分享的網路。`fronthaul` 為 `false` 的是無線回程專用的隱藏網路，成員不會廣播它。`security`：`wpa2`、`wpa2-wpa3`、`wpa3`。成員為 `[]` |
| `nodes` | 主控看到的所有機器，含本機（`local` 為 `true`）與等待核准的（`approved` 為 `false`）。成員為 `[]` |
| `nodes[].name` | 對方自報的名稱，不可信任，請當純文字顯示 |
| `nodes[].last_seen` | 幾秒前；`-1` 表示已核准，但這次啟動後還沒出現 |
| `nodes[].uplink` | 接在哪一台下面（`al_mac`），可為 `null` |
| `nodes[].note` | 不如預期之處的中文說明，正常時為空字串 |
| `nodes[].radios[].utilization` | 頻道忙碌程度，0 到 255 |
| `band` | `2g` 或 `5g` |
| `signal`、`weak_dbm` | dBm |
| `weak_for`、`quiet_time`、`seconds` | 秒 |
| `steering.log` | 最新的在前，最多 50 筆 |

SSID 與名稱中不合 UTF-8 的位元組會換成 U+FFFD。

程式沒有執行時，`status` 仍回傳同樣的結構，`ok` 為 `true`，`running` 為 `false`，結束碼 0。`enabled`、兩個角色、`al_mac`、`driver`、`repeater`、`problems`、`networks`、`approved`、`uplink.enabled`、`uplink.band` 與 `steering` 的數值讀自檔案；其他是空值。

程式在執行但沒有回應時（例如剛啟動，還在等 br-lan）：`{"ok":false,"running":true,"error":"meshd 沒有回應，可能正在啟動"}`，結束碼 1，稍後再問即可。

## 安全

1905 本身沒有驗證也沒有加密：

- **LAN 上的任何裝置只要偽造一台已核准成員的位址，就能向主控取得 Wi-Fi 密碼**，包括無線回程的密碼。核准只擋得住不認識的位址，擋不住刻意偽造。不信任的裝置請放在訪客網路。
- 同樣地，偽造主控位址的裝置可以向成員下達設定。
- `remove` 只表示之後不再給新設定。被移除的機器仍知道 Wi-Fi 密碼，也會繼續廣播同樣的網路。要真正排除它，請在那台執行 `restore`，並在主控換一個新的 Wi-Fi 密碼。曾提供無線回程時，它也知道回程的密碼：在主控刪除 `/etc/meshd/backhaul` 再重新啟動 meshd 會產生新的，但其他只靠 Wi-Fi 的成員要接一次網路線才能重新取得。

meshd 只在 br-lan 的介面上收送，不碰 WAN 與訪客網路。

## 編譯與測試

```
cmake -S . -B build -G Ninja -DMESHD_WERROR=ON && cmake --build build && ctest --test-dir build
```

- 在 Windows 只編譯並測試不依賴 Linux 的部分。`src/platform` 的 socket、`src/mtwifi` 的系統存取與 `src/app` 只在 Linux 編譯。
- 路由器版本加上 `-DCMAKE_TOOLCHAIN_FILE=cmake/zig-aarch64-musl.cmake -DMESHD_TESTS=OFF`。`-DMESHD_TESTS=ON` 會連測試一起交叉編譯，但不能在編譯的電腦上執行。
- 在 Linux 或交叉編譯時會連結出 `meshd` 程式，`-DMESHD_APP=OFF` 可略過。
- GitHub Actions 的 `meshd` 只能手動啟動，包含 sanitizer、clang-tidy 與 network namespace 測試。

協定與驅動程式的說明在 [docs/protocol.md](docs/protocol.md) 與 [docs/driver-interface.md](docs/driver-interface.md)。
