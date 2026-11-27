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


def reset_board(ser: serial.Serial) -> None:
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.1)
    ser.setRTS(False)


def wait_ready(stream: PortStream, token: str, timeout_ms: int = 8000) -> str:
    return stream.wait_until(lambda l: token in l, timeout=timeout_ms / 1000.0)


def sync_both(coproc: PortStream, peer: PortStream) -> None:
    coproc.lines.clear()
    peer.lines.clear()
    reset_board(coproc.ser)
    reset_board(peer.ser)
    wait_ready(coproc, "boot,spyscan-coproc", 8000)
    wait_ready(peer, "peer,ready", 8000)


def run_m11(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    coproc.send("testap start SpyScanTest spy12345 0")
    # testap now disables promiscuous + waits 500ms internally for beaconing
    ap_line = expect_record(coproc, "I", "testap,on,ssid=SpyScanTest", timeout=10.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    # Give extra time for AP beacons to propagate before peer connects
    time.sleep(1.0)
    peer.send("peer sta connect SpyScanTest spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=12.0)
    peer.send("peer assert M11 WAIT_DISCONNECT 8000")
    expect_record(peer, "PG", "assert,1,M11=WAIT_DISCONNECT", timeout=8.0)
    # Deauth from the coproc side — promiscuous is off, so re-enable briefly for TX
    coproc.send(f"atk deauth {bssid} all 6 0x07")
    res = expect_record(peer, "SE", "M11,PASS", timeout=10.0)
    coproc.send("testap stop")
    expect_record(coproc, "I", "testap,off", timeout=8.0)
    return res


def run_m12(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 6")
    coproc.send("atk beacon 100")
    time.sleep(0.2)
    peer.send("peer scan dump")
    expect_record(peer, "A", "Free Airport WiFi", timeout=10.0)
    expect_record(coproc, "X", "beacon,100,done", timeout=10.0)
    return "SE,M12,PASS,bait_beacons_seen"


def run_m13(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    coproc.send("testap start SpyHiddenTest spy12345 1")
    # testap now disables promiscuous + waits 500ms internally for beaconing
    ap_line = expect_record(coproc, "I", "testap,on,ssid=SpyHiddenTest", timeout=10.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    time.sleep(1.0)
    peer.send("peer sta connect SpyHiddenTest spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=12.0)
    coproc.send("hunt on")
    coproc.send(f"atk deauth {bssid} all 6 0x07")
    expect_record(peer, "PG", "sta,0,disconnected", timeout=8.0)
    # Simulate STA auto-reconnect after deauth: peer re-associates to the
    # hidden AP, transmitting an Assoc Request (0x00) carrying the SSID.
    peer.send("peer sta connect SpyHiddenTest spy12345")
    res = expect_record(coproc, "Z", "SpyHiddenTest", timeout=12.0)
    coproc.send("hunt off")
    coproc.send("testap stop")
    expect_record(coproc, "I", "testap,off", timeout=8.0)
    return f"SE,M13,PASS,{res}"


def run_m14(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 1")
    coproc.send("karma on")
    peer.send("peer probe SpyScanKarmaTest 2")
    res = expect_record(coproc, "Y", "SpyScanKarmaTest,answered", timeout=8.0)
    coproc.send("karma off")
    return f"SE,M14,PASS,{res}"


def run_m15(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanCSA spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanCSA", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    coproc.send(f"csa {bssid} 6 12")
    expect_record(coproc, "Y", "csa,6,12", timeout=8.0)
    return "SE,M15,PASS,csa_issued"


def run_m16(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanEAPOL spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanEAPOL", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    coproc.send("cap start")
    coproc.send("teststa connect SpyScanEAPOL spy12345")
    res = expect_record(coproc, "E", bssid, timeout=12.0)
    coproc.send("cap stop")
    coproc.send("teststa stop")
    return f"SE,M16,PASS,{res[:48]}"


def run_m17(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanPMKID spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanPMKID", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    time.sleep(0.5)
    coproc.send(f"pmkid {bssid}")
    probe_line = expect_record(coproc, "I", "pmkid_probe,", timeout=8.0)
    sta_mac = probe_line.split(",")[3]
    peer.send(f"peer pmkid_m1 {sta_mac}")
    res = expect_regex(coproc, r"^J,\d+,WPA\*01\*[0-9a-f]{32}\*", timeout=8.0)
    return f"SE,M17,PASS,{res[:48]}"


def run_m19(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanCSI spy12345")
    expect_record(peer, "PG", "ap,1,ssid=SpyScanCSI", timeout=8.0)
    peer.send("peer stream 200")
    expect_record(peer, "PG", "stream,200,ok", timeout=8.0)
    coproc.send("ch 1")
    coproc.send("csi on")
    line = expect_record(coproc, "C", "", timeout=10.0)
    coproc.send("csi off")
    peer.send("peer stream 0")
    return f"SE,M19,PASS,{line}"


def run_m21(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ftm responder on")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanFTM", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    # Give the FTM responder AP extra time to beacon so the scan inside
    # ftm_range() can discover it
    time.sleep(1.5)
    coproc.send(f"ftm {bssid} 1")
    # ftm_range now does a scan internally, needs longer timeout
    dist = expect_numeric_in_range(coproc, "R", 4, 0.0, 200.0, timeout=15.0)
    return f"SE,M21,PASS,dist_cm={dist}"


def run_m22(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 1")
    coproc.send("seqwatch on")
    expect_record(coproc, "I", "seqwatch,on", timeout=8.0)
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
    ap.add_argument("--tests", default="M11,M12,M13,M14,M15,M19,M21,M22")
    ap.add_argument("--out-dir", default="results")
    ap.add_argument("--retries", type=int, default=2)
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    sc = serial.Serial(args.coproc, 115200, timeout=0.05)
    sp = serial.Serial(args.peer, 115200, timeout=0.05)
    coproc = PortStream(sc, "coproc")
    peer = PortStream(sp, "peer")

    sync_both(coproc, peer)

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
            status, detail = "FAIL", ""
            for attempt in range(args.retries + 1):
                try:
                    detail = fn(coproc, peer)
                    status = "PASS"
                    break
                except AssertionFailure as e:
                    detail = str(e)
                    if attempt < args.retries:
                        sync_both(coproc, peer)
            if status == "FAIL":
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
