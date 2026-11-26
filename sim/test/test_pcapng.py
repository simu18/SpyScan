#!/usr/bin/env python3
import os, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../../tools/e2"))
from pcapng_writer import write_pcapng

with tempfile.NamedTemporaryFile(suffix=".pcapng", delete=False) as tf:
    p = tf.name
try:
    write_pcapng(p, [b"\x80\x00\x00\x00" + b"\xaa" * 20])
    data = open(p, "rb").read()
    assert data[:4] == b"\x0a\x0d\x0d\x0a"
    assert len(data) > 40
    print("test_pcapng.py: PASS")
finally:
    os.unlink(p)
