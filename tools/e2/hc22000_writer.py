#!/usr/bin/env python3
"""Extract J,WPA*01*... records from SpyScan CSV logs into a hashcat -m 22000 file."""
import re
import sys

RX = re.compile(r"^J,\d+,(WPA\*0[12]\*[0-9a-fA-F]+\*.*)$")


def extract_lines(lines):
    seen = set()
    out = []
    for line in lines:
        m = RX.match(line.strip())
        if m and m.group(1) not in seen:
            seen.add(m.group(1))
            out.append(m.group(1))
    return out


if __name__ == "__main__":
    if len(sys.argv) < 3:
        print("usage: hc22000_writer.py <input.csv> <out.22000>")
        sys.exit(2)
    with open(sys.argv[1], "r", encoding="utf-8", errors="replace") as f:
        res = extract_lines(f)
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        for r in res:
            f.write(r + "\n")
    print(f"wrote {len(res)} hashcat 22000 lines")
