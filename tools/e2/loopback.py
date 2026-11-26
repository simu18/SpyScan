#!/usr/bin/env python3
"""SpyScan L2 hardware loopback runner (coproc + peer)."""
import argparse
import json
import os
import sys
import time
import xml.etree.ElementTree as ET

import serial
from assert_lib import AssertionFailure, PortStream, expect_numeric_in_range, expect_record, expect_regex


def run_m11(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=3.0)
    peer.send("peer ap start SpyScanTest spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanTest", timeout=5.0)
    bssid = ""
    for tok in ap_line.split(","):
        if tok.startswith("bssid="):
            bssid = tok.split("=", 1)[1]
    peer.send("peer sta connect SpyScanTest spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=10.0)
    peer.send("peer assert M11 WAIT_DISCONNECT 5000")
    expect_record(peer, "PG", "assert,1,M11=WAIT_DISCONNECT", timeout=3.0)
    coproc.send("ch 1")
    coproc.send(f"atk deauth {bssid} all 6 0x07")
    res = expect_record(peer, "SE", "M11,PASS", timeout=6.0)
    return res


def run_m12(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 6")
    coproc.send("atk beacon 10")
    peer.send("peer scan dump")
    expect_record(peer, "A", "Free Airport WiFi", timeout=10.0)
    return "SE,M12,PASS,bait_beacons_seen"


def run_m15(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer ap start SpyScanCSA spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanCSA", timeout=5.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    coproc.send(f"csa {bssid} 6 12")
    expect_record(coproc, "Y", "csa,6,12", timeout=5.0)
    return "SE,M15,PASS,csa_issued"


def run_m13(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer hidden start SpyHiddenTest spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyHiddenTest", timeout=5.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    peer.send("peer sta connect SpyHiddenTest spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=10.0)
    coproc.send("ch 1")
    coproc.send("hunt on")
    coproc.send(f"atk deauth {bssid} all 4 0x07")
    res = expect_record(coproc, "Z", "SpyHiddenTest", timeout=10.0)
    coproc.send("hunt off")
    return f"SE,M13,PASS,{res}"


def run_m14(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 1")
    coproc.send("karma on")
    peer.send("peer probe SpyScanKarmaTest 2")
    res = expect_record(coproc, "Y", "SpyScanKarmaTest,answered", timeout=8.0)
    coproc.send("karma off")
    return f"SE,M14,PASS,{res}"


def run_m16(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer ap start SpyScanEAPOL spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanEAPOL", timeout=5.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    coproc.send("cap start")
    peer.send("peer sta connect SpyScanEAPOL spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=10.0)
    coproc.send(f"atk deauth {bssid} all 4 0x07")
    res = expect_record(coproc, "E", bssid, timeout=10.0)
    coproc.send("cap stop")
    return f"SE,M16,PASS,{res[:48]}"


def run_m17(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer ap start SpyScanPMKID spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanPMKID", timeout=5.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    time.sleep(0.5)
    coproc.send(f"pmkid {bssid}")
    res = expect_regex(coproc, r"^J,\d+,WPA\*01\*[0-9a-f]{32}\*", timeout=8.0)
    return f"SE,M17,PASS,{res[:48]}"


def run_m19(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer ap start SpyScanCSI spy12345")
    expect_record(peer, "PG", "ap,1,ssid=SpyScanCSI", timeout=5.0)
    coproc.send("ch 1")
    coproc.send("csi on")
    line = expect_record(coproc, "C", "", timeout=10.0)
    coproc.send("csi off")
    return f"SE,M19,PASS,{line}"


def run_m21(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    peer.send("peer ftm responder on")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanFTM", timeout=5.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send(f"ftm {bssid} 1")
    dist = expect_numeric_in_range(coproc, "R", 4, 0.0, 200.0, timeout=10.0)
    return f"SE,M21,PASS,dist_cm={dist}"


def run_m22(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 1")
    coproc.send("seqwatch on")
    expect_record(coproc, "I", "seqwatch,on", timeout=3.0)
    coproc.send("seqwatch off")
    return "SE,M22,PASS,seqwatch_armed"


TESTS = {
    "M11": run_m11,
    "M12": run_m12,
    "M13": run_m13,
    "M14": run_m14,
    "M15": run_m15,
    "M16": run_m16,
    "M17": run_m17,
    "M19": run_m19,
    "M21": run_m21,
    "M22": run_m22,
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--coproc", required=True)
    ap.add_argument("--peer", required=True)
    ap.add_argument("--tests", default="M11,M12,M15")
    ap.add_argument("--out-dir", default="results")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    sc = serial.Serial(args.coproc, 115200, timeout=0.05)
    sp = serial.Serial(args.peer, 115200, timeout=0.05)
    coproc = PortStream(sc, "coproc")
    peer = PortStream(sp, "peer")

    suite = ET.Element("testsuite", name="spyscan_l2")
    fails = 0
    for tid in [t.strip() for t in args.tests.split(",") if t.strip()]:
        fn = TESTS.get(tid)
        tc = ET.SubElement(suite, "testcase", name=tid)
        t0 = time.monotonic()
        if not fn:
            ET.SubElement(tc, "skipped", message="NOT_IMPLEMENTED")
            status, detail = "SKIP", "not implemented"
        else:
            try:
                detail = fn(coproc, peer)
                status = "PASS"
            except AssertionFailure as e:
                status = "FAIL"
                detail = str(e)
                fails += 1
                ET.SubElement(tc, "failure", message=detail)
        tc.set("time", f"{time.monotonic() - t0:.3f}")
        with open(os.path.join(args.out_dir, f"{tid}.json"), "w") as f:
            json.dump({"test_id": tid, "status": status, "detail": detail}, f, indent=2)
        print(f"{tid}: {status} ({detail})")

    ET.ElementTree(suite).write(os.path.join(args.out_dir, "junit.xml"))
    sc.close()
    sp.close()
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
