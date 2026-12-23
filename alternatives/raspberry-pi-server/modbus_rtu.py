"""
Minimal Modbus RTU master (function codes 03H read, 06H write single, 10H write multiple).

Self-contained so the only runtime dependency is pyserial. The transport is any
object with write(bytes), read(n) -> bytes, and reset_input_buffer(); a real
serial.Serial works, and tests use a simulated VFD.
"""
import struct
import threading
import time


class ModbusError(Exception):
    """Raised for timeouts, CRC errors and exception responses."""


EXCEPTION_TEXT = {
    0x01: "Illegal function",
    0x02: "Illegal data address",
    0x03: "Illegal data value",
    0x04: "Slave device failure",
    0x05: "Acknowledge",
    0x06: "Slave device busy",
}


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc


def add_crc(frame: bytes) -> bytes:
    return frame + struct.pack("<H", crc16(frame))


def check_crc(frame: bytes) -> bool:
    if len(frame) < 4:
        return False
    return crc16(frame[:-2]) == struct.unpack("<H", frame[-2:])[0]


class ModbusRTUMaster:
    def __init__(self, transport, baudrate=9600, retries=2, min_gap_s=0.010):
        self.t = transport
        self.retries = retries
        # Modbus needs >= 3.5 character times between frames; the standard GK3000
        # manual asks for >= 10 ms, so that is the default floor.
        char_time = 11.0 / baudrate
        self.inter_frame = max(3.5 * char_time, min_gap_s)
        self.lock = threading.Lock()
        self.stats = {"ok": 0, "errors": 0}

    def _transact(self, request: bytes, expected_len: int) -> bytes:
        last_err = None
        for _ in range(self.retries + 1):
            try:
                with self.lock:
                    self.t.reset_input_buffer()
                    self.t.write(add_crc(request))
                    resp = self._read_response(request[0], request[1], expected_len)
                    time.sleep(self.inter_frame)
                self.stats["ok"] += 1
                return resp
            except ModbusError as e:
                last_err = e
                self.stats["errors"] += 1
                # Exception responses are definitive; don't retry them.
                if "exception" in str(e).lower():
                    raise
        raise last_err

    def _read_response(self, unit, func, expected_len):
        head = self.t.read(2)
        if len(head) < 2:
            raise ModbusError("Timeout: no response from drive")
        if head[0] != unit:
            raise ModbusError(f"Wrong slave address in reply: {head[0]}")
        if head[1] == (func | 0x80):
            rest = self.t.read(3)
            frame = head + rest
            if not check_crc(frame):
                raise ModbusError("CRC error in exception reply")
            code = rest[0]
            raise ModbusError(f"Modbus exception {code:02X}H: {EXCEPTION_TEXT.get(code, 'Unknown')}")
        rest = self.t.read(expected_len - 2)
        frame = head + rest
        if len(frame) < expected_len:
            raise ModbusError("Timeout: short reply")
        if not check_crc(frame):
            raise ModbusError("CRC error")
        return frame

    # ---- public API -------------------------------------------------------
    def read_registers(self, unit: int, address: int, count: int = 1):
        req = struct.pack(">BBHH", unit, 0x03, address, count)
        resp = self._transact(req, 5 + 2 * count)
        if resp[2] != 2 * count:
            raise ModbusError("Unexpected byte count")
        return list(struct.unpack(">" + "H" * count, resp[3:3 + 2 * count]))

    def write_register(self, unit: int, address: int, value: int, func: int = 0x06):
        """func 06H = standard write. The standard GK3000 also accepts 07H (same
        frame layout) meaning 'write and save to EEPROM'."""
        value &= 0xFFFF
        req = struct.pack(">BBHH", unit, func, address, value)
        resp = self._transact(req, 8)
        if resp[:6] != req:
            raise ModbusError("Write echo mismatch")

    def write_registers(self, unit: int, address: int, values):
        values = [v & 0xFFFF for v in values]
        req = struct.pack(">BBHHB", unit, 0x10, address, len(values), 2 * len(values))
        req += struct.pack(">" + "H" * len(values), *values)
        self._transact(req, 8)


def to_signed(v: int) -> int:
    return v - 0x10000 if v & 0x8000 else v
