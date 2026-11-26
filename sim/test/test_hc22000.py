#!/usr/bin/env python3
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "../../tools/e2"))
from hc22000_writer import extract_lines

sample = [
    "I,100,boot",
    "J,200,WPA*01*" + ("ab" * 16) + "*112233445566*aabbccddeeff*54657374***",
]
out = extract_lines(sample)
assert len(out) == 1
assert re.match(r"^WPA\*01\*[0-9a-f]{32}\*", out[0])
print("test_hc22000.py: PASS")
