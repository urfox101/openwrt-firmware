"""Build the pinned driver's RX accounting and AP reporting code with mock hardware."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

here = Path(__file__).resolve().parent
package = here.parent / "mtwifi/files/package/mtk/drivers/mt_wifi"
archive = Path(sys.argv[1])
if hashlib.sha256(archive.read_bytes()).hexdigest() != "b029d7b43c498193092dc6a3c857361c8835ce34bb306561c550ac0539784a78":
    sys.exit("Unexpected mt_wifi 7.6.7.3 source archive")


def function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}", start) + 2]


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    with tarfile.open(archive) as tar:
        for entry in tar:
            if entry.isfile() and entry.name.startswith(("mt_wifi/", "mt_wifi_ap/", "warp_driver/", "wlan_service/")):
                tar.extract(entry, root, filter="data")
    for patch in sorted((package / "patches-7673").glob("*.patch")):
        subprocess.run(["patch", "--batch", "-s", "-p1"], input=patch.read_bytes(), cwd=root, check=True)

    def read(path):
        return (root / "mt_wifi/embedded" / path).read_text(encoding="latin1")

    header = read("include/rtmp.h")
    data = read("common/cmm_data.c")
    ap = read("ap/ap_cfg.c")
    warp = read("plug_in/warp_proxy/warp_proxy.c")
    assert "MBSSID[pRxBlk->bss_idx].Rx" not in data
    assert "mt_rx_account(pAd, pRxBlk, MT_RX_CIPHER)" in data
    assert "*denied = TRUE;" in function(data, "static MAC_TABLE_ENTRY *check_rx_pkt_allowed(")
    assert 'mt_rx_total(&pAd->ApCfg.MBSSID[index], MT_RX_WARP_ERR)' in read("common/cmm_cfg.c")
    assert '{"errors",        mt_show_rx_errors}' in ap
    assert "pStats = &net_dev->stats;" in read("../os/linux/rt_main_dev.c")
    assert "Status = RTMP_AP_IoctlHandle(pAd, wrq, CMD_RTPRIV_IOCTL_RX_STATISTICS," in read("../os/linux/ap_ioctl.c")
    definitions = header[header.index("enum mt_rx_reason {"):header.index("typedef struct _BSS_STRUCT {")]
    (root / "reasons.h").write_text(definitions)
    handler = function(read("ap/ap_data.c"), "INT ap_ieee_802_3_data_rx(")
    checks = handler[handler.index("if (rx_chk_duplicate_frame("):handler.index("if ((pRxBlk->FN == 0)")]
    assert handler.count("return ") == 5 and checks.count("return ") == 3
    fragments = [
        "static int ap_checks(RTMP_ADAPTER *pAd, struct wifi_dev *wdev, RX_BLK *pRxBlk, MAC_TABLE_ENTRY *peer) {",
        checks,
        "return TRUE;\n}",
        function(header, "static inline ULONG mt_rx_total("),
        function(data, "static void mt_rx_account("),
        function(data, "VOID dev_rx_802_3_data_frm("),
        function(data, "VOID dev_rx_802_11_data_frm("),
        function(ap, "static INT mt_show_rx_errors("),
        "static void warp_update(MAC_TABLE_ENTRY *pEntry, struct counters *r_cnt) {",
        warp[warp.index("if (r_cnt->rx_drop_cnt)"):warp.index("pEntry->pMbss->RxCountPerAC")],
        "}",
    ]
    (root / "driver.h").write_text("\n".join(fragments))
    profile = function(read("common/multi_profile.c"), "static INT multi_profile_write(")
    (root / "profile.h").write_text(profile)
    opts = ["-std=c11", "-pthread", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-O2"]
    if sys.platform == "linux":
        opts += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    for name in ("mtwifi-rx", "mtwifi-profile"):
        exe = root / (name + ".exe")
        subprocess.run(["gcc", *opts, "-I", tmp, str(here / (name + ".c")), "-o", str(exe)], check=True)
        subprocess.run([exe], cwd=root, check=True)
