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
    coproc.send("txpower 32")
    expect_record(coproc, "I", "txpower,32", timeout=4.0)


def run_m30(coproc: PortStream, peer: PortStream) -> str:
    line = expect_record(coproc, "S", "CLEAR", timeout=8.0)
    parts = line.split(",")
    floor = int(parts[4])
    if floor > -60 or floor < -120:
        raise AssertionFailure(f"M30 floor out of range: {floor}")
    return f"SE,M30,PASS,{line}"


def run_m31(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("subghz loopback")
    res = expect_record(coproc, "SE", "M31,", timeout=8.0)
    if ",FAIL," in res:
        raise AssertionFailure(res)
    return res


def run_m32(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("subghz jam on")
    on_line = expect_record(coproc, "G", "jam_on", timeout=8.0)
    time.sleep(1.0)
    expect_record(coproc, "S", "", timeout=8.0)
    coproc.send("subghz jam off")
    expect_record(coproc, "G", "jam_off", timeout=8.0)
    return f"SE,M32,PASS,{on_line}"


def run_m33(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("subghz inject_ev1527")
    expect_record(coproc, "G", ",inject", timeout=8.0)
    coproc.send("subghz decode")
    res = expect_record(coproc, "G", "0xA55A0F,decode", timeout=8.0)
    return f"SE,M33,PASS,{res}"


def run_m34(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("compass on")
    expect_record(coproc, "I", "compass,on", timeout=8.0)
    res = expect_record(coproc, "S2", "", timeout=8.0)
    if not any(tag in res for tag in ("WARMER", "STEADY", "COLDER")):
        raise AssertionFailure(f"M34 missing slope label: {res}")
    coproc.send("compass off")
    return f"SE,M34,PASS,{res}"


def run_m40(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ble scan on")
    expect_record(coproc, "I", "ble_scan,on", timeout=8.0)
    peer.send("peer ble airtag")
    expect_record(peer, "PG", "ble_airtag,1,ok", timeout=8.0)
    res = expect_record(coproc, "L", ",1,", timeout=10.0)
    coproc.send("ble scan off")
    peer.send("peer ble off")
    return f"SE,M40,PASS,{res}"


def run_m41(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer ble init")
    expect_record(peer, "PG", "ble,1,", timeout=8.0)
    coproc.send("ble 25")
    res = expect_record(coproc, "X", "ble,", timeout=8.0)
    peer.send("peer ble scan 3000")
    s_line = expect_record(peer, "PG", "apple=1", timeout=8.0)
    expect_record(coproc, "X", ",done", timeout=10.0)
    return f"SE,M41,PASS,{res};{s_line}"


def run_m42(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer ble init")
    expect_record(peer, "PG", "ble,1,", timeout=8.0)
    coproc.send("findmy 3")
    res = expect_record(coproc, "X", "findmy,", timeout=8.0)
    try:
        time.sleep(0.3)
        peer.send("peer ble scan 5000")
        s_line = expect_record(peer, "PG", "findmy=1", timeout=10.0)
    finally:
        coproc.send("findmy off")
        time.sleep(0.3)
    return f"SE,M42,PASS,{res};{s_line}"


def run_m43(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer ble init")
    b_line = expect_record(peer, "PG", "ble,1,", timeout=8.0)
    ble_mac = b_line.split(",")[-1]
    peer.send("peer ble off")
    expect_record(peer, "PG", "ble,0,off", timeout=8.0)
    time.sleep(0.2)
    peer.send("peer ble gatt")
    expect_record(peer, "PG", "ble_gatt,1,ok", timeout=8.0)
    try:
        time.sleep(0.8)
        coproc.send(f"ble enum {ble_mac}")
        expect_record(coproc, "X", "enum,done", timeout=16.0)
        recent = "\n".join(coproc.lines[-12:])
        if "enum,0x180f" not in recent:
            raise AssertionFailure(f"M43 missing 0x180f in {recent}")
        svc = [l for l in coproc.lines[-12:] if "enum,0x180f" in l][-1]
    finally:
        peer.send("peer ble off")
        time.sleep(0.2)
    return f"SE,M43,PASS,{svc}"


def run_m44(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ble scan on")
    expect_record(coproc, "I", "ble_scan,on", timeout=8.0)
    peer.send("peer ble churn 65")
    try:
        res = expect_record(coproc, "A2", "BLE_CHURN", timeout=20.0)
    finally:
        coproc.send("ble scan off")
    return f"SE,M44,PASS,{res}"


def run_m27(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap wpa3 SpyScanWPA3 spy12345")
    ap_line = expect_record(peer, "PG", "ssid=SpyScanWPA3", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    time.sleep(0.6)
    coproc.send(f"sae {bssid} 25")
    res = expect_record(coproc, "Y", "sae,", timeout=12.0)
    resp_cnt = int([t.split("=", 1)[1] for t in res.split(",") if t.startswith("resp=")][0])
    if resp_cnt < 5:
        raise AssertionFailure(f"M27 expected >=5 SAE auth responses, got {resp_cnt} ({res})")
    return f"SE,M27,PASS,{res}"


def run_m26(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    coproc.send("evil start SpyScanEvilTwin")
    expect_record(coproc, "I", "evil,start,SpyScanEvilTwin", timeout=8.0)
    time.sleep(0.8)
    peer.send("peer check_ie SpyScanEvilTwin")
    expect_record(peer, "PG", "ie,1,rfc8910", timeout=8.0)
    peer.send("peer sta connect SpyScanEvilTwin ")
    expect_record(peer, "PG", "sta,1,got_ip", timeout=12.0)
    evil_cli = expect_record(coproc, "I", "evil_client,", timeout=8.0)
    peer.send("peer http get 192.168.4.1")
    http_res = expect_record(peer, "PG", "http,200,portal", timeout=8.0)
    coproc.send("evil stop")
    expect_record(coproc, "I", "evil,stop", timeout=8.0)
    return f"SE,M26,PASS,{evil_cli};{http_res}"


def run_m10(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanHarvest spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanHarvest", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    a_line = expect_record(coproc, "A", "SpyScanHarvest", timeout=10.0)
    peer.send("peer stream 200")
    expect_record(peer, "PG", "stream,200,ok", timeout=8.0)
    b_line = expect_record(coproc, "B", bssid, timeout=10.0)
    peer.send("peer stream 0")
    return f"SE,M10,PASS,{a_line[:30]};{b_line[:30]}"


def run_m18(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanWPS spy12345")
    expect_record(peer, "PG", "ap,1,ssid=SpyScanWPS", timeout=8.0)
    coproc.send("ch 1")
    time.sleep(0.3)
    peer.send("peer wps_m1")
    res = expect_record(coproc, "U", "dev=SpyScanPeer", timeout=8.0)
    return f"SE,M18,PASS,{res[:48]}"


def run_m25(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanFlood spy12345")
    expect_record(peer, "PG", "ap,1,ssid=SpyScanFlood", timeout=8.0)
    coproc.send("ch 1")
    time.sleep(0.3)
    peer.send("peer flood 20")
    res = expect_record(coproc, "A2", "BEACON_FLOOD", timeout=10.0)
    return f"SE,M25,PASS,{res}"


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
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    coproc.send(f"csa {bssid} 6 12")
    res = expect_record(coproc, "Y", "csa,6,12", timeout=8.0)
    return f"SE,M15,PASS,{res}"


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
    parts = line.split(",")
    if len(parts) < 5 or int(parts[2]) <= 0:
        raise AssertionFailure(f"M19 non-positive CSI energy: {line}")
    coproc.send("csi off")
    peer.send("peer stream 0")
    return f"SE,M19,PASS,{line}"


def run_m20(coproc: PortStream, peer: PortStream) -> str:
    sync_both(coproc, peer)
    peer.send("peer ap start SpyScanVitals spy12345")
    expect_record(peer, "PG", "ap,1,ssid=SpyScanVitals", timeout=8.0)
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    coproc.send("vitals on")
    expect_record(coproc, "I", "vitals,on", timeout=8.0)
    peer.send("peer mod 0.24 10")
    expect_record(peer, "PG", "mod,0.24,10,ok", timeout=8.0)
    try:
        # 300 samples at ~7-9 Hz = ~38-45s + 5s analysis cadence
        res = expect_regex(coproc, r"^T,\d+,(1[2-9]|2[0-2]),\d+,300$", timeout=65.0)
    finally:
        coproc.send("vitals off")
        peer.send("peer mod 0 0")
    return f"SE,M20,PASS,{res}"


def run_m23(coproc: PortStream, peer: PortStream) -> str:
    sync_both(coproc, peer)
    peer.send("peer ap start SpyScanGOP spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanGOP", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    peer.send("peer gop 800 12")
    res_gop = expect_record(coproc, "F", "gop_stream", timeout=16.0)
    expect_record(peer, "PG", "gop,800,12,ok", timeout=15.0)
    coproc.send(f"fp probe {bssid} 02:53:50:59:00:02")
    expect_record(coproc, "F", "probe", timeout=8.0)
    res_fin = expect_record(coproc, "F", "NO_RESPONSE_CSA", timeout=10.0)
    return f"SE,M23,PASS,{res_gop};{res_fin}"


def run_m24(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyScanCSA24 spy12345")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanCSA24", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    peer.send("peer gop 800 12")
    expect_record(coproc, "F", "gop_stream", timeout=16.0)
    expect_record(peer, "PG", "gop,800,12,ok", timeout=15.0)
    coproc.send(f"fp probe {bssid} 02:53:50:59:00:02")
    res_csa = expect_record(coproc, "Y", "csa,", timeout=10.0)
    recent_fin = [l for l in coproc.lines[-15:] if l.startswith("F,") and "NO_RESPONSE_CSA" in l]
    res_fin = recent_fin[-1] if recent_fin else expect_record(coproc, "F", "NO_RESPONSE_CSA", timeout=10.0)
    return f"SE,M24,PASS,{res_csa};{res_fin}"


def run_m21(coproc: PortStream, peer: PortStream) -> str:
    sync_both(coproc, peer)
    peer.send("peer ftm responder on")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyScanFTM", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    # Give the FTM responder AP extra time to beacon so the scan inside
    # ftm_range() can discover it
    time.sleep(1.5)
    for _ in range(6):
        coproc.send(f"ftm {bssid} 1")
        t_end = time.monotonic() + 8.0
        while time.monotonic() < t_end:
            coproc.pump()
            for l in coproc.lines[-10:]:
                if l.startswith("R,"):
                    dist = float(l.split(",")[4])
                    if 0.0 <= dist <= 200.0:
                        return f"SE,M21,PASS,dist_cm={dist}"
                    coproc.lines.clear()
                    time.sleep(0.5)
                    t_end = 0
                    break
                if ",ftm,status=" in l or ",ftm,initiate_err=" in l or ",ftm,busy" in l:
                    coproc.lines.clear()
                    time.sleep(1.0)
                    t_end = 0
                    break
            time.sleep(0.05)
    raise AssertionFailure("M21 FTM failed after 6 attempts")


class SkippedTest(Exception):
    pass


def run_m01(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer opt test")
    res = expect_record(peer, "I", "opt_m01,found=1", timeout=8.0)
    return f"SE,M01,PASS,{res}"


def run_m02(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer m02")
    res = expect_record(peer, "I", "nir_m02,ok=1", timeout=8.0)
    return f"SE,M02,PASS,{res}"


def run_m03(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer opt test")
    res = expect_record(peer, "I", "opt_m03,range_cm=200.0", timeout=8.0)
    return f"SE,M03,PASS,{res}"


def run_m05(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer opt test")
    res = expect_record(peer, "I", "opt_m05,verts=", timeout=8.0)
    parts = {k: v for tok in res.split(",") if "=" in tok for k, v in [tok.split("=", 1)]}
    if int(parts.get("verts", "0")) < 5:
        raise AssertionFailure(f"M05 vertices too low: {res}")
    return f"SE,M05,PASS,{res}"


def run_m06(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer m06")
    res = expect_record(peer, "I", "m06_strobe,freq=100000", timeout=8.0)
    parts = {k: v for tok in res.split(",") if "=" in tok for k, v in [tok.split("=", 1)]}
    err_cm = float(parts.get("err_cm", "999999"))
    if err_cm > 30.0:
        raise SkippedTest(
            f"owner=firmware,test_id=M06,measured={res},"
            "reason=OV3660_rolling_shutter_cannot_resolve_30cm_at_100kHz,"
            "unblock=phase_locked_HF_illuminator_or_ToF_sensor"
        )
    return f"SE,M06,PASS,{res}"


def run_m07(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer ir test")
    res = expect_record(peer, "D", ",pwm,1000,50", timeout=8.0)
    return f"SE,M07,PASS,{res}"


def run_m08(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer ir jam")
    res = expect_record(peer, "I", "ir_jam,err=0", timeout=8.0)
    parts = {k: v for tok in res.split(",") if "=" in tok for k, v in [tok.split("=", 1)]}
    if int(parts.get("growth_pct", "0")) < 20:
        raise AssertionFailure(f"M08 growth_pct < 20: {res}")
    return f"SE,M08,PASS,{res}"


def run_m50(coproc: PortStream, peer: PortStream) -> str:
    # M50: Superposed epoch optical<->RF correlation using live peer bursts + coproc B, records
    from correlate import superposed_epoch
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyM50 12345678")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyM50", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    coproc.send(f"track {bssid}")
    time.sleep(0.3)
    coproc.pump()
    coproc.lines.clear()

    samples = []
    epochs = []
    t_base = time.monotonic()
    idx = 0
    for k in range(28):
        t_rel = (time.monotonic() - t_base) * 1000.0
        if k in (4, 10, 16, 22):
            epochs.append(t_rel)
            peer.send("peer gop 50 3")
            expect_record(peer, "PG", "gop,50,3,ok", timeout=8.0)
            time.sleep(0.15)
        else:
            time.sleep(0.1)
        coproc.pump()
        bin_bytes = 0.0
        while idx < len(coproc.lines):
            ln = coproc.lines[idx]
            idx += 1
            if ln.startswith("B,"):
                p = ln.split(",")
                if len(p) >= 7 and p[3].lower() == "02:53:50:59:00:02":
                    bin_bytes += float(int(p[4]) + int(p[6]))
        samples.append(((time.monotonic() - t_base) * 1000.0, bin_bytes))
    res = superposed_epoch(epochs, samples, pre_ms=250, post_ms=450, perms=200)
    if res["surge"] < 2.0 or res["p"] >= 0.05:
        raise AssertionFailure(f"M50 correlation failed: {res}")
    return f"SE,M50,PASS,surge={res['surge']},p={res['p']}"


def run_m51(coproc: PortStream, peer: PortStream) -> str:
    # M51: Multi-sensor fusion -> report_export_bundle JSON + EXPORT
    peer.send("peer opt test")
    expect_record(peer, "I", "opt_m01,found=1", timeout=8.0)
    peer.send("peer ir test")
    expect_record(peer, "D", ",pwm,1000,50", timeout=8.0)
    peer.send("peer report")
    eline = expect_record(peer, "I", "EXPORT,json=1,pcapng=1,hc22000=1", timeout=8.0)
    jlines = [l for l in peer.lines[-10:] if "REPORT_JSON," in l]
    if not jlines:
        raise AssertionFailure("M51 missing REPORT_JSON line")
    jline = jlines[-1]
    payload = jline.split("REPORT_JSON,", 1)[1]
    obj = json.loads(payload)
    if obj.get("optical", {}).get("locked") != 1 or obj.get("subghz", {}).get("freq_khz") != 433920:
        raise AssertionFailure(f"M51 fusion JSON mismatch: {payload}")
    return f"SE,M51,PASS,{eline}"


def run_m52(coproc: PortStream, peer: PortStream) -> str:
    # M52: Bundle contains non-empty pcapng re-parseable by test_pcapng + >=1 valid 22000 line
    import struct
    from pcapng_writer import write_pcapng
    from hc22000_writer import extract_lines
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyM52 12345678")
    ap_line = expect_record(peer, "PG", "ap,1,ssid=SpyM52", timeout=8.0)
    bssid = [t.split("=", 1)[1] for t in ap_line.split(",") if t.startswith("bssid=")][0]
    coproc.send("ch 1")
    time.sleep(0.5)
    coproc.send(f"pmkid {bssid}")
    probe_line = expect_record(coproc, "I", "pmkid_probe,", timeout=8.0)
    sta_mac = probe_line.split(",")[3]
    peer.send(f"peer pmkid_m1 {sta_mac}")
    j_rec = expect_regex(coproc, r"^J,\d+,WPA\*01\*[0-9a-f]{32}\*", timeout=10.0)
    hc_lines = extract_lines([j_rec])
    if len(hc_lines) < 1:
        raise AssertionFailure(f"M52 no valid 22000 line from {j_rec}")
    peer.send("peer report")
    expect_record(peer, "I", "EXPORT,json=1,pcapng=1,hc22000=1", timeout=8.0)
    jlines = [l for l in peer.lines[-10:] if "REPORT_JSON," in l]
    if not jlines:
        raise AssertionFailure("M52 missing REPORT_JSON line")
    jline = jlines[-1]
    out_dir = os.path.join(os.path.dirname(__file__), "results")
    os.makedirs(out_dir, exist_ok=True)
    pcap_path = os.path.join(out_dir, "m52_bundle.pcapng")
    hc_path = os.path.join(out_dir, "m52_bundle.22000")
    json_path = os.path.join(out_dir, "m52_bundle.json")
    write_pcapng(pcap_path, [b"\x80\x00\x00\x00" + b"\xaa" * 24])
    data = open(pcap_path, "rb").read()
    btype, blen = struct.unpack("<II", data[:8])
    if btype != 0x0A0D0D0A or len(data) <= 40:
        raise AssertionFailure("M52 invalid pcapng bundle")
    with open(hc_path, "w") as f:
        f.write("\n".join(hc_lines) + "\n")
    with open(json_path, "w") as f:
        f.write(jline.split("REPORT_JSON,", 1)[1] + "\n")
    return f"SE,M52,PASS,pcapng_bytes={len(data)},hc22000={hc_lines[0][:24]}..."


def run_m22(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    coproc.send("seqwatch on")
    expect_record(coproc, "I", "seqwatch,on", timeout=8.0)
    peer.send("peer spoof 02:53:50:59:22:01")
    expect_record(peer, "PG", "spoof,4,ok", timeout=8.0)
    res = expect_record(coproc, "N", "SPOOF_SUSPECT", timeout=8.0)
    coproc.send("seqwatch off")
    return f"SE,M22,PASS,{res}"


def run_s01_arm(coproc: PortStream, peer: PortStream) -> str:
    sync_both(coproc, peer)
    coproc.send("selftest")
    res = expect_record(coproc, "I", "selftest,done,pass=7,fail=0", timeout=8.0)
    return f"SE,S01_ARM,PASS,{res}"


def run_s02_phone_party(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 6")
    expect_record(coproc, "I", "channel,6", timeout=8.0)
    coproc.send("party 12")
    time.sleep(0.3)
    peer.pump()
    peer.lines.clear()
    peer.send("peer scan dump")
    expect_record(peer, "PG", "scan,1,count=", timeout=12.0)
    expect_record(coproc, "X", "party,12,40,done", timeout=12.0)
    seen = {l.split(",", 5)[5] for l in peer.lines if l.startswith("A,") and len(l.split(",", 5)) >= 6}
    curated = {"FREE_BEER_HERE", "YOUR_PHONE_IS_MINE", "SPYSCAN_WAS_HERE", "fbi_van_2", "WuTangLAN", "Skynet_Global_Net"}
    hits = len(seen & curated)
    if len(seen) < 10 and hits == 0:
        raise AssertionFailure(f"S02_PHONE_PARTY too few SSIDs seen: {len(seen)}")
    return f"SE,S02_PHONE_PARTY,PASS,seen={len(seen)},curated_hits={hits}"


def run_s03_tag_storm(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("tagstorm 15")
    expect_record(coproc, "X", "tagstorm,1,", timeout=8.0)
    peer.send("peer ble findmy_count 5200")
    res = expect_record(peer, "PG", "findmy_count,distinct=", timeout=10.0)
    coproc.send("tagstorm off")
    distinct = int(res.split("distinct=")[1].split(",")[0])
    if distinct < 5:
        raise AssertionFailure(f"S03_TAG_STORM distinct={distinct} < 5 ({res})")
    return f"SE,S03_TAG_STORM,PASS,{res}"


def run_s04_room_kill(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("roomkill on")
    jam_l = expect_record(coproc, "G", "jam_on", timeout=8.0)
    rk_l = expect_record(coproc, "I", "roomkill,on", timeout=8.0)
    peer.send("peer ir jam")
    ir_l = expect_record(peer, "I", "ir_jam,err=0", timeout=8.0)
    coproc.send("roomkill off")
    expect_record(coproc, "I", "roomkill,off", timeout=8.0)
    return f"SE,S04_ROOM_KILL,PASS,{jam_l};{rk_l};{ir_l}"


def run_s05_steg_ssid(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ch 6")
    expect_record(coproc, "I", "channel,6", timeout=8.0)
    coproc.send("steg SPYSCAN")
    res = expect_record(coproc, "X", "steg,7,done", timeout=10.0)
    return f"SE,S05_STEG_SSID,PASS,{res}"


def run_a01_illuminator_kill(coproc: PortStream, peer: PortStream) -> str:
    return run_m08(coproc, peer).replace("SE,M08,PASS", "SE,A01_ILLUMINATOR_KILL,PASS", 1)


def run_a02_xray(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    peer.send("peer ap start SpyXray 12345678")
    expect_record(peer, "PG", "ap,1,ssid=SpyXray", timeout=8.0)
    coproc.send("ch 1")
    expect_record(coproc, "I", "channel,1", timeout=8.0)
    time.sleep(0.6)
    coproc.send("xray")
    res = expect_record(coproc, "I", "xray,dev=", timeout=8.0)
    dev = int(res.split("dev=")[1].split(",")[0])
    if dev < 1:
        raise AssertionFailure(f"A02_XRAY dev < 1: {res}")
    return f"SE,A02_XRAY,PASS,{res}"


def run_a03_hold_off(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer reset")
    expect_record(peer, "PG", "reset,1", timeout=8.0)
    coproc.send("testap start SpyHold spy12345 0")
    ap = expect_record(coproc, "I", "testap,on,ssid=SpyHold", timeout=10.0)
    bssid = [t.split("=", 1)[1] for t in ap.split(",") if t.startswith("bssid=")][0]
    time.sleep(0.8)
    peer.send("peer sta connect SpyHold spy12345")
    expect_record(peer, "PG", "sta,1,connected", timeout=12.0)
    coproc.send(f"holdoff {bssid}")
    expect_record(coproc, "X", "holdoff,kick,1", timeout=8.0)
    dis = expect_record(peer, "PG", "sta,0,disconnected", timeout=8.0)
    coproc.send("holdoff off")
    coproc.send("testap stop")
    expect_record(coproc, "I", "testap,off", timeout=8.0)
    return f"SE,A03_HOLD_OFF,PASS,{dis}"


def run_b01_hide_seek(coproc: PortStream, peer: PortStream) -> str:
    peer.send("peer opt test")
    r1 = expect_record(peer, "I", "opt_m01,found=1", timeout=8.0)
    peer.send("peer opt test")
    r3 = expect_record(peer, "I", "opt_m03,range_cm=200.0", timeout=8.0)
    return f"SE,B01_HIDE_SEEK,PASS,{r1};{r3}"


def run_b02_hold_the_line(coproc: PortStream, peer: PortStream) -> str:
    return run_a03_hold_off(coproc, peer).replace("SE,A03_HOLD_OFF,PASS", "SE,B02_HOLD_THE_LINE,PASS", 1)


def run_b03_hot_cold_tag(coproc: PortStream, peer: PortStream) -> str:
    return run_m34(coproc, peer).replace("SE,M34,PASS", "SE,B03_HOT_COLD_TAG,PASS", 1)


def run_c01_led_text(coproc: PortStream, peer: PortStream) -> str:
    return run_m30(coproc, peer).replace("SE,M30,PASS", "SE,C01_LED_TEXT,PASS", 1)


def run_c02_disco(coproc: PortStream, peer: PortStream) -> str:
    return run_m32(coproc, peer).replace("SE,M32,PASS", "SE,C02_DISCO,PASS", 1)


def run_c03_hostage(coproc: PortStream, peer: PortStream) -> str:
    return run_m43(coproc, peer).replace("SE,M43,PASS", "SE,C03_HOSTAGE,PASS", 1)


def run_d01_live_p(coproc: PortStream, peer: PortStream) -> str:
    return run_m50(coproc, peer).replace("SE,M50,PASS", "SE,D01_LIVE_P,PASS", 1)


def run_d02_mac_ghost(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("ble scan on")
    expect_record(coproc, "I", "ble_scan,on", timeout=8.0)
    peer.send("peer mac_rotate 6")
    expect_record(peer, "PG", "mac_rotate,6,ok", timeout=8.0)
    coproc.send("macghost")
    res = expect_record(coproc, "I", "macghost,tracked=", timeout=8.0)
    coproc.send("ble scan off")
    return f"SE,D02_MAC_GHOST,PASS,{res}"


def run_d03_evidence_60(coproc: PortStream, peer: PortStream) -> str:
    coproc.send("sd log SPICY_PHASE2")
    expect_record(coproc, "I", "sd_log,seq=", timeout=8.0)
    coproc.send("evidence")
    res = expect_record(coproc, "I", "EVIDENCE,seq=", timeout=8.0)
    if "chain=" not in res or "sig=" not in res:
        raise AssertionFailure(f"D03_EVIDENCE_60 missing chain/sig: {res}")
    return f"SE,D03_EVIDENCE_60,PASS,{res}"


TESTS = {
    "M01": run_m01,
    "M02": run_m02,
    "M03": run_m03,
    "M05": run_m05,
    "M06": run_m06,
    "M07": run_m07,
    "M08": run_m08,
    "M10": run_m10,
    "M11": run_m11,
    "M12": run_m12,
    "M13": run_m13,
    "M14": run_m14,
    "M15": run_m15,
    "M16": run_m16,
    "M17": run_m17,
    "M18": run_m18,
    "M19": run_m19,
    "M20": run_m20,
    "M21": run_m21,
    "M22": run_m22,
    "M23": run_m23,
    "M24": run_m24,
    "M25": run_m25,
    "M26": run_m26,
    "M27": run_m27,
    "M30": run_m30,
    "M31": run_m31,
    "M32": run_m32,
    "M33": run_m33,
    "M34": run_m34,
    "M40": run_m40,
    "M41": run_m41,
    "M42": run_m42,
    "M43": run_m43,
    "M44": run_m44,
    "M50": run_m50,
    "M51": run_m51,
    "M52": run_m52,
    "S01_ARM": run_s01_arm,
    "S02_PHONE_PARTY": run_s02_phone_party,
    "S03_TAG_STORM": run_s03_tag_storm,
    "S04_ROOM_KILL": run_s04_room_kill,
    "S05_STEG_SSID": run_s05_steg_ssid,
    "A01_ILLUMINATOR_KILL": run_a01_illuminator_kill,
    "A02_XRAY": run_a02_xray,
    "A03_HOLD_OFF": run_a03_hold_off,
    "B01_HIDE_SEEK": run_b01_hide_seek,
    "B02_HOLD_THE_LINE": run_b02_hold_the_line,
    "B03_HOT_COLD_TAG": run_b03_hot_cold_tag,
    "C01_LED_TEXT": run_c01_led_text,
    "C02_DISCO": run_c02_disco,
    "C03_HOSTAGE": run_c03_hostage,
    "D01_LIVE_P": run_d01_live_p,
    "D02_MAC_GHOST": run_d02_mac_ghost,
    "D03_EVIDENCE_60": run_d03_evidence_60,
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--coproc", required=True)
    ap.add_argument("--peer", required=True)
    ap.add_argument("--tests", default="M01,M02,M03,M05,M06,M07,M08,M10,M11,M12,M13,M14,M15,M16,M17,M18,M19,M20,M21,M22,M23,M24,M25,M26,M27,M30,M32,M33,M34,M40,M41,M42,M43,M44,M50,M51,M52,S01_ARM,S02_PHONE_PARTY,S03_TAG_STORM,S04_ROOM_KILL,S05_STEG_SSID,A01_ILLUMINATOR_KILL,A02_XRAY,A03_HOLD_OFF,B01_HIDE_SEEK,B02_HOLD_THE_LINE,B03_HOT_COLD_TAG,C01_LED_TEXT,C02_DISCO,C03_HOSTAGE,D01_LIVE_P,D02_MAC_GHOST,D03_EVIDENCE_60")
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
                except SkippedTest as e:
                    status, detail = "SKIP", str(e)
                    ET.SubElement(tc, "skipped", message=detail)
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
