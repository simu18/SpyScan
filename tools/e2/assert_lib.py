"""Assertion primitives for SpyScan L2 hardware loopback tests."""
import re
import time
from typing import Callable, List, Optional


class AssertionFailure(AssertionError):
    pass


class PortStream:
    """Buffered line reader/writer over pyserial."""

    def __init__(self, ser, name: str):
        self.ser = ser
        self.name = name
        self.lines: List[str] = []
        self._buf = b""

    def send(self, cmd: str) -> None:
        self.ser.write((cmd.rstrip("\r\n") + "\n").encode("ascii"))
        self.ser.flush()

    def pump(self) -> List[str]:
        data = self.ser.read(4096)
        if not data:
            return []
        self._buf += data
        out = []
        while b"\n" in self._buf:
            raw, self._buf = self._buf.split(b"\n", 1)
            line = raw.decode("utf-8", errors="replace").strip()
            if line:
                self.lines.append(line)
                out.append(line)
        return out

    def wait_until(self, pred: Callable[[str], bool], timeout: float = 5.0) -> str:
        t0 = time.monotonic()
        idx = len(self.lines)
        while time.monotonic() - t0 < timeout:
            self.pump()
            while idx < len(self.lines):
                line = self.lines[idx]
                idx += 1
                if pred(line):
                    return line
            time.sleep(0.02)
        raise AssertionFailure(f"[{self.name}] timeout ({timeout}s) waiting for match")


def expect_record(stream: PortStream, rec_type: str, field_match: str = "", timeout: float = 5.0) -> str:
    prefix = f"{rec_type},"
    return stream.wait_until(
        lambda l: l.startswith(prefix) and (not field_match or field_match in l),
        timeout=timeout,
    )


def expect_regex(stream: PortStream, pattern: str, timeout: float = 5.0) -> str:
    rx = re.compile(pattern)
    return stream.wait_until(lambda l: rx.search(l) is not None, timeout=timeout)


def expect_numeric_in_range(
    stream: PortStream, rec_type: str, field_idx: int, lo: float, hi: float, timeout: float = 5.0
) -> float:
    prefix = f"{rec_type},"
    matched_val: Optional[float] = None

    def _check(l: str) -> bool:
        nonlocal matched_val
        if not l.startswith(prefix):
            return False
        parts = l.split(",")
        if len(parts) <= field_idx:
            return False
        try:
            v = float(parts[field_idx])
        except ValueError:
            return False
        if lo <= v <= hi:
            matched_val = v
            return True
        return False

    stream.wait_until(_check, timeout=timeout)
    assert matched_val is not None
    return matched_val


def expect_absence(stream: PortStream, rec_type: str, field_match: str = "", window: float = 2.0) -> None:
    prefix = f"{rec_type},"
    t0 = time.monotonic()
    idx = len(stream.lines)
    while time.monotonic() - t0 < window:
        stream.pump()
        while idx < len(stream.lines):
            l = stream.lines[idx]
            idx += 1
            if l.startswith(prefix) and (not field_match or field_match in l):
                raise AssertionFailure(f"[{stream.name}] unexpected record: {l}")
        time.sleep(0.02)


def expect_sequence(stream: PortStream, predicates: List[Callable[[str], bool]], timeout: float = 5.0) -> List[str]:
    t0 = time.monotonic()
    idx = len(self.lines) if hasattr(stream, "lines") else 0
    matched: List[str] = []
    step = 0
    while time.monotonic() - t0 < timeout and step < len(predicates):
        stream.pump()
        while idx < len(stream.lines) and step < len(predicates):
            l = stream.lines[idx]
            idx += 1
            if predicates[step](l):
                matched.append(l)
                step += 1
        time.sleep(0.02)
    if step < len(predicates):
        raise AssertionFailure(f"[{stream.name}] sequence incomplete ({step}/{len(predicates)})")
    return matched
