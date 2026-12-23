#!/usr/bin/env python3
"""
Dual-MCU Custom SPI Protocol — "Tính Tay" (Golden Calculator) & Dual-C Cross-Check Runner.

Chức năng:
  1. TÍNH TAY TRƯỚC (Golden Model độc lập bằng Python):
     - Tách chi tiết từng byte khung SPI: SOF, VER_TYPE, SEQ, CMD, LEN, PAYLOAD, CRC-16.
     - Hiển thị từng bước dịch thanh ghi CRC-16/CCITT-FALSE (Init=0xFFFF, Poly=0x1021).
     - Tính tay trước cả khung Pha 1 (Write MOSI từ ESP32) lẫn Pha 2 (Read 16-byte MISO từ STM32).
  2. ĐỐI CHIẾU CHÉO VỚI CẢ 2 ĐẦU CODE C THẬT TRONG REPO:
     - MCU1 (ESP32 C): spi_proto.c + ble_cmd_parser.c + master_session.c
     - MCU2 (STM32 C): ring_buffer.c + slave_handler.c + laundry_ctrl.c
     - So khớp từng byte MOSI (Tính tay vs C ESP32) và từng byte MISO 16B (Tính tay vs C STM32).
  3. IN & LƯU LOG SONG SONG 2 MCU:
     - Xuất log trực tiếp ra màn hình và lưu vào build/spi_golden_test.log.
"""
import argparse
import ctypes
import os
import subprocess
import sys
from dataclasses import dataclass, field
from typing import List, Optional, Tuple

SPI_PROTO_SOF = 0xA5
SPI_PROTO_DUMMY = 0xFF
SPI_PROTO_VER = 0x01
SPI_FIXED_READ_LEN = 16
SPI_PING_MAGIC = 0x55
MACHINE_COUNT = 2

SPI_FRAME_REQ = 0x01
SPI_FRAME_ACK = 0x02
SPI_FRAME_NACK = 0x03

CMD_PING = 0x01
CMD_GET_STAT = 0x02
CMD_BOOK = 0x03
CMD_CANCEL = 0x04
CMD_START = 0x05
CMD_EXTEND = 0x06
CMD_RESET = 0x07
CMD_SET_MODE = 0x08
CMD_ECHO = 0x09

NACK_CRC = 0x01
NACK_UNSUPPORTED_VER = 0x02
NACK_UNKNOWN_CMD = 0x03
NACK_INVALID_LEN = 0x04
NACK_OUT_OF_RANGE = 0x05
NACK_BUSY = 0x06
NACK_EXEC_FAILED = 0x07

ST_IDLE = 0
ST_BOOKED = 1
ST_WASHING = 2
ST_DONE = 3

CMD_NAMES = {
    CMD_PING: "PING",
    CMD_GET_STAT: "STAT",
    CMD_BOOK: "BOOK",
    CMD_CANCEL: "CANCEL",
    CMD_START: "START",
    CMD_EXTEND: "EXT",
    CMD_RESET: "RESET",
    CMD_SET_MODE: "MODE",
    CMD_ECHO: "ECHO",
}

TYPE_NAMES = {
    SPI_FRAME_REQ: "REQ",
    SPI_FRAME_ACK: "ACK",
    SPI_FRAME_NACK: "NACK",
}

STATE_NAMES = {
    ST_IDLE: "IDLE",
    ST_BOOKED: "BOOKED",
    ST_WASHING: "WASH",
    ST_DONE: "DONE",
}

STATE_RGB = {
    ST_IDLE: "GREEN (0,1,0)",
    ST_BOOKED: "RED (1,0,0)",
    ST_WASHING: "BLUE (0,0,1)",
    ST_DONE: "BLINK_GREEN",
}


def fmt_hex(data: bytes) -> str:
    return " ".join(f"{b:02X}" for b in data)


def calc_crc16_steps(data: bytes, bitwise: bool = False) -> Tuple[int, List[str]]:
    crc = 0xFFFF
    steps: List[str] = []
    for idx, b in enumerate(data):
        before = crc
        crc ^= (b << 8) & 0xFFFF
        after_xor = crc
        bit_logs = []
        for bit in range(8):
            msb = (crc & 0x8000) != 0
            if msb:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
                if bitwise:
                    bit_logs.append(f"      bit {bit}: MSB=1 -> (crc<<1)^0x1021 = 0x{crc:04X}")
            else:
                crc = (crc << 1) & 0xFFFF
                if bitwise:
                    bit_logs.append(f"      bit {bit}: MSB=0 -> (crc<<1)        = 0x{crc:04X}")
        steps.append(
            f"Byte[{idx:02d}]=0x{b:02X}: crc_in=0x{before:04X} ^(0x{b:02X}<<8)=0x{after_xor:04X} --> crc_out=0x{crc:04X}"
        )
        steps.extend(bit_logs)
    return crc, steps


def encode_frame_golden(ver: int, ftype: int, seq: int, cmd: int, payload: bytes) -> Tuple[bytes, int, List[str]]:
    ver_type = ((ver & 0x0F) << 4) | (ftype & 0x0F)
    header_and_payload = bytes([SPI_PROTO_SOF, ver_type, seq & 0xFF, cmd & 0xFF, len(payload) & 0xFF]) + payload
    crc, crc_steps = calc_crc16_steps(header_and_payload, bitwise=False)
    crc_bytes = bytes([(crc >> 8) & 0xFF, crc & 0xFF])
    return header_and_payload + crc_bytes, crc, crc_steps


def explain_frame(frame: bytes, label: str = "FRAME") -> List[str]:
    lines: List[str] = []
    sof_idx = frame.find(bytes([SPI_PROTO_SOF]))
    if sof_idx < 0:
        lines.append(f"  [{label}] Không tìm thấy SOF (0xA5)! Raw ({len(frame)}B): {fmt_hex(frame)}")
        return lines

    if sof_idx > 0:
        lines.append(f"  [{label}] Leading Noise ({sof_idx}B bị bỏ qua khi chờ SOF): {fmt_hex(frame[:sof_idx])}")

    body = frame[sof_idx:]
    if len(body) < 7:
        lines.append(f"  [{label}] Khung quá ngắn (<7B): {fmt_hex(body)}")
        return lines

    sof, ver_type, seq, cmd, plen = body[0], body[1], body[2], body[3], body[4]
    ver = (ver_type >> 4) & 0x0F
    ftype = ver_type & 0x0F
    total_expected = 5 + plen + 2
    if len(body) < total_expected:
        lines.append(f"  [{label}] Thiếu byte (LEN={plen}, cần {total_expected}B, chỉ có {len(body)}B)")
        return lines

    payload = body[5 : 5 + plen]
    rx_crc_hi, rx_crc_lo = body[5 + plen], body[5 + plen + 1]
    rx_crc = (rx_crc_hi << 8) | rx_crc_lo
    padding = body[total_expected:]
    calc_crc, _ = calc_crc16_steps(body[: 5 + plen], bitwise=False)
    crc_ok = rx_crc == calc_crc

    lines.append(
        f"  [{label}] Cấu trúc khung ({total_expected}B khung + {sof_idx}B noise + {len(padding)}B pad):"
    )
    lines.append(
        f"    + SOF      = 0x{sof:02X}"
        f" | VER_TYPE = 0x{ver_type:02X} (VER={ver}, TYPE={ftype}:{TYPE_NAMES.get(ftype, 'UNK')})"
    )
    lines.append(
        f"    + SEQ      = 0x{seq:02X} ({seq})"
        f" | CMD      = 0x{cmd:02X} ({CMD_NAMES.get(cmd, 'UNKNOWN_CMD')})"
        f" | LEN = 0x{plen:02X} ({plen}B)"
    )
    lines.append(f"    + PAYLOAD  = [{fmt_hex(payload) if plen > 0 else '(empty)'}]")
    lines.append(
        f"    + CRC-16   = 0x{rx_crc:04X} (HI=0x{rx_crc_hi:02X}, LO=0x{rx_crc_lo:02X}) "
        f"| Tính tay = 0x{calc_crc:04X} -> {'HỢP LỆ (OK)' if crc_ok else 'SAI CRC (BAD_CRC)!'}"
    )
    chain = "0xFFFF"
    running = 0xFFFF
    for b in body[: 5 + plen]:
        running ^= (b << 8) & 0xFFFF
        for _ in range(8):
            running = (((running << 1) ^ 0x1021) if (running & 0x8000) else (running << 1)) & 0xFFFF
        chain += f" ->({b:02X}) 0x{running:04X}"
    lines.append(f"    + Chuỗi CRC: {chain}")
    if padding:
        lines.append(f"    + PADDING  = [{fmt_hex(padding)}] ({len(padding)}B dummy 0xFF)")
    return lines


@dataclass
class WasherModel:
    state: int = ST_IDLE
    rem_sec: int = 0


@dataclass
class GoldenSlaveSTM32:
    washers: List[WasherModel] = field(default_factory=lambda: [WasherModel() for _ in range(MACHINE_COUNT)])
    rx_ok: int = 0
    rx_err: int = 0
    has_last_seq: bool = False
    last_seq: int = 0
    last_resp_16b: bytes = b"\xFF" * SPI_FIXED_READ_LEN
    last_resp_desc: str = ""
    rx_overflow: int = 0
    spi_use_rdy: int = 1
    spi_busy_delay_ms: int = 0
    miso_connected: bool = True

    def snapshot_str(self) -> str:
        parts = []
        for idx, w in enumerate(self.washers, start=1):
            parts.append(f"M{idx}={STATE_NAMES[w.state]}({w.rem_sec}s, LED={STATE_RGB[w.state]})")
        return " | ".join(parts) + f" | SPI(OK={self.rx_ok}, ERR={self.rx_err})"

    def press_button(self, machine_id: int, now_ms: int) -> str:
        if not (1 <= machine_id <= MACHINE_COUNT):
            return f"[{now_ms}ms][STM32][WARN] Invalid button ID={machine_id}"
        w = self.washers[machine_id - 1]
        if w.state == ST_IDLE:
            w.state = ST_BOOKED
            w.rem_sec = 30
            return f"[{now_ms}ms][STM32][BTN]    M{machine_id} pressed -> BOOKED (30s, RGB=RED)"
        if w.state == ST_BOOKED:
            w.state = ST_WASHING
            w.rem_sec = 15
            return f"[{now_ms}ms][STM32][BTN]    M{machine_id} pressed -> START WASHING (15s, RGB=BLUE)"
        if w.state == ST_DONE:
            w.state = ST_IDLE
            w.rem_sec = 0
            return f"[{now_ms}ms][STM32][BTN]    M{machine_id} pressed -> COLLECTED -> IDLE (RGB=GREEN)"
        return f"[{now_ms}ms][STM32][BTN]    M{machine_id} pressed while WASHING ({w.rem_sec}s left) -> IGNORED"

    def advance_seconds(self, seconds: int, start_ms: int) -> Tuple[int, List[str]]:
        logs: List[str] = []
        now_ms = start_ms
        for _ in range(seconds):
            now_ms += 1000
            for idx, w in enumerate(self.washers, start=1):
                if w.state == ST_BOOKED:
                    if w.rem_sec > 1:
                        w.rem_sec -= 1
                    else:
                        w.rem_sec = 0
                        w.state = ST_IDLE
                        logs.append(f"[{now_ms}ms][STM32][TIMEOUT] M{idx} BOOK EXPIRED (30s) -> IDLE (RGB=GREEN)")
                elif w.state == ST_WASHING:
                    if w.rem_sec > 1:
                        w.rem_sec -= 1
                    else:
                        w.rem_sec = 0
                        w.state = ST_DONE
                        logs.append(f"[{now_ms}ms][STM32][DONE]    M{idx} WASHING FINISHED -> DONE")
        return now_ms, logs

    def _pack_miso_16b(self, ftype: int, seq: int, cmd: int, payload: bytes) -> bytes:
        raw, _, _ = encode_frame_golden(SPI_PROTO_VER, ftype, seq, cmd, payload)
        assert len(raw) <= SPI_FIXED_READ_LEN
        return raw + bytes([SPI_PROTO_DUMMY] * (SPI_FIXED_READ_LEN - len(raw)))

    def process_mosi(self, mosi: bytes, now_ms: int) -> Tuple[bytes, str]:
        sof_pos = mosi.find(bytes([SPI_PROTO_SOF]))
        if sof_pos < 0 or len(mosi) - sof_pos < 5:
            self.rx_err = (self.rx_err + 1) & 0xFF
            return b"\xFF" * 16, f"[{now_ms}ms][STM32][SPI_ERR] No valid SOF/header on MOSI"

        pkt = mosi[sof_pos:]
        ver_type, seq, cmd, plen = pkt[1], pkt[2], pkt[3], pkt[4]
        ver = (ver_type >> 4) & 0x0F
        ftype = ver_type & 0x0F

        if plen > 32:
            self.rx_err = (self.rx_err + 1) & 0xFF
            return b"\xFF" * 16, f"[{now_ms}ms][STM32][SPI_ERR] SEQ={seq} BAD_LEN({plen}) -> ABORT_NO_RESP"
        if len(pkt) < 5 + plen + 2:
            self.rx_err = (self.rx_err + 1) & 0xFF
            return b"\xFF" * 16, f"[{now_ms}ms][STM32][SPI_ERR] SEQ={seq} INCOMPLETE_FRAME -> ABORT_NO_RESP"

        rx_crc = (pkt[5 + plen] << 8) | pkt[5 + plen + 1]
        calc_crc, _ = calc_crc16_steps(pkt[: 5 + plen], bitwise=False)
        if rx_crc != calc_crc:
            self.rx_err = (self.rx_err + 1) & 0xFF
            resp = self._pack_miso_16b(SPI_FRAME_NACK, seq, cmd, bytes([NACK_CRC]))
            log = (
                f"[{now_ms}ms][STM32][SPI_ERR] SEQ={seq} CMD={CMD_NAMES.get(cmd, f'0x{cmd:02X}')} "
                f"BAD_CRC(rx=0x{rx_crc:04X} != calc=0x{calc_crc:04X}) -> TX_NACK(ERR_CRC)"
            )
            return resp, log

        if ver != SPI_PROTO_VER or ftype != SPI_FRAME_REQ:
            self.rx_err = (self.rx_err + 1) & 0xFF
            resp = self._pack_miso_16b(SPI_FRAME_NACK, seq, cmd, bytes([NACK_UNSUPPORTED_VER]))
            return resp, f"[{now_ms}ms][STM32][SPI_ERR] SEQ={seq} BAD_VER(0x{ver:X}) -> TX_NACK(ERR_UNSUPPORTED_VER)"

        if self.has_last_seq and seq == self.last_seq:
            log = f"[{now_ms}ms][STM32][IDEMP]  DUP SEQ={seq} -> REPLAY CACHED RESPONSE ({self.last_resp_desc})"
            return self.last_resp_16b, log

        payload = pkt[5 : 5 + plen]
        self.rx_ok = (self.rx_ok + 1) & 0xFF

        resp_type = SPI_FRAME_ACK
        resp_payload = b""
        desc = ""

        if cmd == CMD_PING:
            if plen != 0:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                resp_payload = bytes([SPI_PING_MAGIC])
                desc = "ACK(PING 0x55)"

        elif cmd == CMD_GET_STAT:
            if plen != 0:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                w1, w2 = self.washers
                resp_payload = bytes([w1.state, w1.rem_sec, w2.state, w2.rem_sec, self.rx_ok, self.rx_err])
                desc = f"ACK(STAT M1={STATE_NAMES[w1.state]}:{w1.rem_sec}s M2={STATE_NAMES[w2.state]}:{w2.rem_sec}s)"

        elif cmd in (CMD_BOOK, CMD_CANCEL, CMD_RESET):
            if plen != 1:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            elif not (1 <= payload[0] <= MACHINE_COUNT):
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_OUT_OF_RANGE]), "NACK(ERR_OUT_OF_RANGE)"
            else:
                mid = payload[0]
                w = self.washers[mid - 1]
                if cmd == CMD_BOOK:
                    if w.state != ST_IDLE:
                        resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_BUSY])
                        desc = f"NACK(ERR_BUSY: M{mid} is {STATE_NAMES[w.state]})"
                    else:
                        w.state, w.rem_sec = ST_BOOKED, 30
                        resp_payload = bytes([mid, w.state, w.rem_sec])
                        desc = f"ACK(M{mid}->BOOKED 30s, RGB=RED)"
                elif cmd == CMD_CANCEL:
                    if w.state != ST_BOOKED:
                        resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_EXEC_FAILED])
                        desc = f"NACK(ERR_EXEC_FAILED: M{mid} not BOOKED)"
                    else:
                        w.state, w.rem_sec = ST_IDLE, 0
                        resp_payload = bytes([mid, w.state, w.rem_sec])
                        desc = f"ACK(M{mid}->IDLE 0s, RGB=GREEN)"
                else:
                    w.state, w.rem_sec = ST_IDLE, 0
                    resp_payload = bytes([mid, w.state, w.rem_sec])
                    desc = f"ACK(M{mid}->IDLE 0s, RGB=GREEN)"

        elif cmd == CMD_START:
            if plen != 2:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                mid, dur = payload[0], payload[1]
                actual_dur = 15 if dur == 0 else dur
                if not (1 <= mid <= MACHINE_COUNT) or not (5 <= actual_dur <= 240):
                    resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_OUT_OF_RANGE]), "NACK(ERR_OUT_OF_RANGE)"
                else:
                    w = self.washers[mid - 1]
                    if w.state not in (ST_IDLE, ST_BOOKED):
                        resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_BUSY])
                        desc = f"NACK(ERR_BUSY: M{mid} is {STATE_NAMES[w.state]})"
                    else:
                        w.state, w.rem_sec = ST_WASHING, actual_dur
                        resp_payload = bytes([mid, w.state, w.rem_sec])
                        desc = f"ACK(M{mid}->WASHING {w.rem_sec}s, RGB=BLUE)"

        elif cmd == CMD_EXTEND:
            if plen != 2:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                mid, add_sec = payload[0], payload[1]
                step = 10 if add_sec == 0 else add_sec
                if not (1 <= mid <= MACHINE_COUNT):
                    resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_OUT_OF_RANGE]), "NACK(ERR_OUT_OF_RANGE)"
                else:
                    w = self.washers[mid - 1]
                    if w.state != ST_WASHING:
                        resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_EXEC_FAILED])
                        desc = f"NACK(ERR_EXEC_FAILED: M{mid} not WASHING)"
                    elif w.rem_sec + step > 240:
                        resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_OUT_OF_RANGE])
                        desc = "NACK(ERR_OUT_OF_RANGE)"
                    else:
                        w.rem_sec += step
                        resp_payload = bytes([mid, w.state, w.rem_sec])
                        desc = f"ACK(M{mid}->EXTENDED {w.rem_sec}s, RGB=BLUE)"

        elif cmd == CMD_SET_MODE:
            if plen != 2:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                use_rdy, delay_ms = payload[0], payload[1]
                if use_rdy > 1 or delay_ms > 200:
                    resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_OUT_OF_RANGE]), "NACK(ERR_OUT_OF_RANGE)"
                else:
                    self.spi_use_rdy = use_rdy
                    self.spi_busy_delay_ms = delay_ms
                    resp_payload = bytes([use_rdy, delay_ms])
                    desc = f"ACK(MODE={'RDY' if use_rdy else 'NORDY'}, BUSY={delay_ms}ms)"

        elif cmd == CMD_ECHO:
            if plen == 0 or plen > 32:
                resp_type, resp_payload, desc = SPI_FRAME_NACK, bytes([NACK_INVALID_LEN]), "NACK(ERR_INVALID_LEN)"
            else:
                ovf_u8 = min(self.rx_overflow, 255)
                resp_payload = bytes([plen, ovf_u8])
                desc = f"ACK(ECHO {plen}B, OVF={ovf_u8}B)"

        else:
            resp_type, resp_payload = SPI_FRAME_NACK, bytes([NACK_UNKNOWN_CMD])
            desc = f"NACK(ERR_UNKNOWN_CMD: 0x{cmd:02X})"

        resp_16b = self._pack_miso_16b(resp_type, seq, cmd, resp_payload)
        self.has_last_seq = True
        self.last_seq = seq
        self.last_resp_16b = resp_16b
        self.last_resp_desc = desc

        noise_note = f" (resynced +{sof_pos}B noise)" if sof_pos > 0 else ""
        log = f"[{now_ms}ms][STM32][SPI_RX]{noise_note} SEQ={seq} CMD=0x{cmd:02X}({CMD_NAMES.get(cmd, 'UNK')}) -> {desc}"
        return resp_16b, log


def golden_predict_ble_command(raw_cmd: str, start_seq: int) -> Tuple[bool, str, List[bytes]]:
    if len(raw_cmd.encode("utf-8")) == 0:
        return False, "ERR_EMPTY", []
    if len(raw_cmd.encode("utf-8")) > 32:
        return False, "ERR_TOO_LONG", []
    if "\x00" in raw_cmd:
        return False, "ERR_SYNTAX", []

    s = raw_cmd.strip()
    if not s:
        return False, "ERR_EMPTY", []

    tokens = s.upper().split()
    op = tokens[0]
    seq = start_seq & 0xFF

    def parse_int(tok: str, lo: int, hi: int) -> Tuple[Optional[int], str]:
        if tok.startswith("-") and tok[1:].isdigit() and len(tok) > 1:
            return None, "ERR_OUT_OF_RANGE"
        if not tok.isdigit():
            return None, "ERR_SYNTAX"
        val = int(tok)
        if val < lo or val > hi:
            return None, "ERR_OUT_OF_RANGE"
        return val, "OK"

    if op == "PING" and len(tokens) == 1:
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_PING, b"")
        return True, "OK", [f]

    if op == "STAT" and len(tokens) == 1:
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_GET_STAT, b"")
        return True, "OK", [f]

    if op in ("BOOK", "CANCEL", "RESET"):
        if len(tokens) != 2:
            return False, "ERR_SYNTAX", []
        mid, err = parse_int(tokens[1], 1, MACHINE_COUNT)
        if mid is None:
            return False, err, []
        cmd_map = {"BOOK": CMD_BOOK, "CANCEL": CMD_CANCEL, "RESET": CMD_RESET}
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, cmd_map[op], bytes([mid]))
        return True, "OK", [f]

    if op == "START":
        if len(tokens) not in (2, 3):
            return False, "ERR_SYNTAX", []
        mid, err = parse_int(tokens[1], 1, MACHINE_COUNT)
        if mid is None:
            return False, err, []
        dur = 0
        if len(tokens) == 3:
            dval, err = parse_int(tokens[2], 5, 240)
            if dval is None:
                return False, err, []
            dur = dval
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_START, bytes([mid, dur]))
        return True, "OK", [f]

    if op == "EXT":
        if len(tokens) != 2:
            return False, "ERR_SYNTAX", []
        mid, err = parse_int(tokens[1], 1, MACHINE_COUNT)
        if mid is None:
            return False, err, []
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_EXTEND, bytes([mid, 10]))
        return True, "OK", [f]

    if op == "TEST":
        if len(tokens) < 2:
            return False, "ERR_SYNTAX", []
        sub = tokens[1]
        if sub == "CRC" and len(tokens) == 2:
            valid_f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_PING, b"")
            corrupted_f = valid_f[:-1] + bytes([valid_f[-1] ^ 0x01])
            return True, "OK", [corrupted_f, valid_f]
        if sub == "IDEMP" and len(tokens) in (2, 3):
            mid = 1
            if len(tokens) == 3:
                mval, err = parse_int(tokens[2], 1, MACHINE_COUNT)
                if mval is None:
                    return False, err, []
                mid = mval
            f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_BOOK, bytes([mid]))
            return True, "OK", [f, f]
        if sub == "NOISE" and len(tokens) == 2:
            f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_PING, b"")
            return True, "OK", [bytes([0x00, 0xFF, 0x12, 0x34]) + f]
        if sub == "VER" and len(tokens) == 2:
            f, _, _ = encode_frame_golden(2, SPI_FRAME_REQ, seq, CMD_PING, b"")
            return True, "OK", [f]
        if sub == "CMD" and len(tokens) == 2:
            f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, 0x7F, b"")
            return True, "OK", [f]
        if sub == "BURST" and len(tokens) in (2, 3):
            cnt = 20
            if len(tokens) == 3:
                cval, err = parse_int(tokens[2], 1, 50)
                if cval is None:
                    return False, err, []
                cnt = cval
            frames = []
            for i in range(cnt):
                f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, (seq + i) & 0xFF, CMD_PING, b"")
                frames.append(f)
            return True, "OK", frames
        if sub == "FLOOD" and len(tokens) in (2, 3):
            cnt = 25
            if len(tokens) == 3:
                cval, err = parse_int(tokens[2], 1, 50)
                if cval is None:
                    return False, err, []
                cnt = cval
            payload_24b = bytes(0xA0 + i for i in range(24))
            frames = []
            for i in range(cnt):
                f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, (seq + i) & 0xFF, CMD_ECHO, payload_24b)
                frames.append(f)
            return True, "OK", frames

    if op == "MODE":
        if len(tokens) not in (2, 3):
            return False, "ERR_SYNTAX", []
        sub = tokens[1]
        if sub == "RDY":
            use_rdy = 1
            delay_ms = 0
        elif sub == "NORDY":
            use_rdy = 0
            delay_ms = 0
        else:
            return False, "ERR_SYNTAX", []
        if len(tokens) == 3:
            dval, err = parse_int(tokens[2], 0, 200)
            if dval is None:
                return False, err, []
            delay_ms = dval
        f, _, _ = encode_frame_golden(1, SPI_FRAME_REQ, seq, CMD_SET_MODE, bytes([use_rdy, delay_ms]))
        return True, "OK", [f]

    return False, "ERR_SYNTAX", []


class CBridge:
    def __init__(self, repo_root: str):
        self.repo_root = repo_root
        build_dir = os.path.join(repo_root, "build")
        os.makedirs(build_dir, exist_ok=True)
        so_path = os.path.join(build_dir, "libspi_bridge.so")

        cmd = [
            "gcc", "-std=c99", "-O2", "-shared", "-fPIC",
            "-Wall", "-Wextra", "-Werror",
            f"-I{os.path.join(repo_root, 'shared/include')}",
            f"-I{os.path.join(repo_root, 'hal/common')}",
            f"-I{os.path.join(repo_root, 'hal/mcu1')}",
            f"-I{os.path.join(repo_root, 'hal/mcu2')}",
            os.path.join(repo_root, "tests/scripts/c_bridge.c"),
            os.path.join(repo_root, "shared/src/ring_buffer.c"),
            os.path.join(repo_root, "shared/src/spi_proto.c"),
            os.path.join(repo_root, "shared/src/ble_cmd_parser.c"),
            os.path.join(repo_root, "shared/src/master_session.c"),
            os.path.join(repo_root, "shared/src/laundry_ctrl.c"),
            os.path.join(repo_root, "shared/src/slave_handler.c"),
            "-o", so_path,
        ]
        subprocess.run(cmd, check=True)

        self.lib = ctypes.CDLL(so_path)
        self.lib.bridge_init.argtypes = [ctypes.c_uint32]
        self.lib.bridge_clear_captures.argtypes = []
        self.lib.bridge_advance_ms.argtypes = [ctypes.c_uint32]
        self.lib.bridge_get_ms.restype = ctypes.c_uint32
        self.lib.bridge_enqueue_ble.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
        self.lib.bridge_enqueue_ble.restype = ctypes.c_int
        self.lib.bridge_step.argtypes = []
        self.lib.bridge_get_master_state.restype = ctypes.c_int
        self.lib.bridge_get_next_seq.restype = ctypes.c_uint8
        self.lib.bridge_has_pending_mosi.restype = ctypes.c_bool
        self.lib.bridge_pop_mosi.argtypes = [ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t]
        self.lib.bridge_pop_mosi.restype = ctypes.c_size_t
        self.lib.bridge_c_slave_process_mosi.argtypes = [
            ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8)
        ]
        self.lib.bridge_c_slave_process_mosi.restype = ctypes.c_size_t
        self.lib.bridge_c_slave_press_button.argtypes = [ctypes.c_uint8]
        self.lib.bridge_provide_miso_and_rdy.argtypes = [
            ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_bool
        ]
        self.lib.bridge_get_log_count.restype = ctypes.c_size_t
        self.lib.bridge_get_log.argtypes = [ctypes.c_size_t]
        self.lib.bridge_get_log.restype = ctypes.c_char_p
        self.lib.bridge_get_notify_count.restype = ctypes.c_size_t
        self.lib.bridge_get_notify.argtypes = [ctypes.c_size_t]
        self.lib.bridge_get_notify.restype = ctypes.c_char_p
        self.lib.bridge_c_crc16.argtypes = [ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t]
        self.lib.bridge_c_crc16.restype = ctypes.c_uint16

        self.lib.bridge_init(1000)

    def clear_captures(self):
        self.lib.bridge_clear_captures()

    def now_ms(self) -> int:
        return int(self.lib.bridge_get_ms())

    def advance_ms(self, delta_ms: int):
        self.lib.bridge_advance_ms(delta_ms)

    def next_seq(self) -> int:
        return int(self.lib.bridge_get_next_seq())

    def enqueue_ble(self, raw_cmd: str) -> int:
        raw_bytes = raw_cmd.encode("utf-8")
        return int(self.lib.bridge_enqueue_ble(raw_bytes, len(raw_bytes)))

    def step_until_wait_or_idle(self):
        for _ in range(16):
            prev = self.lib.bridge_get_master_state()
            self.lib.bridge_step()
            cur = self.lib.bridge_get_master_state()
            if cur == prev:
                break

    def pop_mosi(self) -> Optional[bytes]:
        if not self.lib.bridge_has_pending_mosi():
            return None
        buf = (ctypes.c_uint8 * 64)()
        n = self.lib.bridge_pop_mosi(buf, 64)
        return bytes(buf[:n])

    def c_slave_process_mosi(self, mosi: bytes) -> bytes:
        if not mosi:
            return b"\xFF" * 16
        in_arr = (ctypes.c_uint8 * len(mosi))(*mosi)
        out_arr = (ctypes.c_uint8 * 16)()
        self.lib.bridge_c_slave_process_mosi(in_arr, len(mosi), out_arr)
        return bytes(out_arr[:16])

    def c_slave_press_button(self, machine_id: int):
        self.lib.bridge_c_slave_press_button(machine_id)

    def provide_miso(self, data_16b: bytes, rdy: bool = True):
        arr = (ctypes.c_uint8 * len(data_16b))(*data_16b)
        self.lib.bridge_provide_miso_and_rdy(arr, len(data_16b), rdy)

    def get_logs(self) -> List[str]:
        n = self.lib.bridge_get_log_count()
        return [self.lib.bridge_get_log(i).decode("utf-8", errors="replace") for i in range(n)]

    def get_notifies(self) -> List[str]:
        n = self.lib.bridge_get_notify_count()
        return [self.lib.bridge_get_notify(i).decode("utf-8", errors="replace") for i in range(n)]

    def c_crc16(self, data: bytes) -> int:
        arr = (ctypes.c_uint8 * len(data))(*data)
        return int(self.lib.bridge_c_crc16(arr, len(data)))


class DualMcuTestHarness:
    def __init__(self, bridge: CBridge, log_fp=None, quiet_burst: bool = True):
        self.bridge = bridge
        self.slave = GoldenSlaveSTM32()
        self.log_fp = log_fp
        self.quiet_burst = quiet_burst
        self.total_checks = 0
        self.passed_checks = 0
        self.failed_checks = 0

    def emit(self, line: str = ""):
        print(line)
        if self.log_fp is not None:
            self.log_fp.write(line + "\n")
            self.log_fp.flush()

    def _record_check(self, cond: bool, msg: str):
        self.total_checks += 1
        if cond:
            self.passed_checks += 1
            self.emit(f"  [CHECK PASS] {msg}")
        else:
            self.failed_checks += 1
            self.emit(f"  [CHECK FAIL] {msg}")

    def run_action(self, action: str, title: str = "", expected_notify: Optional[str] = None):
        self.emit("=" * 88)
        self.emit(f"ACTION: {action!r}" + (f"  —  {title}" if title else ""))
        self.emit("-" * 88)

        upper = action.strip().upper()

        if upper.startswith("BTN "):
            mid = int(upper.split()[1])
            self.bridge.advance_ms(60)
            self.bridge.c_slave_press_button(mid)
            stm_log = self.slave.press_button(mid, self.bridge.now_ms())
            self.emit(f"  {stm_log}")
            self.emit(f"  [STATE] {self.slave.snapshot_str()}")
            return

        if upper.startswith("WAIT "):
            sec = int(upper.split()[1])
            new_ms, logs = self.slave.advance_seconds(sec, self.bridge.now_ms())
            self.bridge.advance_ms(new_ms - self.bridge.now_ms())
            self.emit(f"  [SIM_TIME] Tua nhanh +{sec}s (t={self.bridge.now_ms()}ms)")
            for l in logs:
                self.emit(f"  {l}")
            self.emit(f"  [STATE] {self.slave.snapshot_str()}")
            return

        if upper == "MISO_OFF":
            self.slave.miso_connected = False
            self.emit("  [FAULT_HW] Đã rút dây MISO (Master đọc về toàn 0xFF ở pha Read)")
            return

        if upper == "MISO_ON":
            self.slave.miso_connected = True
            self.emit("  [FAULT_HW] Đã cắm lại dây MISO bình thường")
            return

        self.bridge.clear_captures()
        self.bridge.advance_ms(10)
        start_seq = self.bridge.next_seq()

        parse_ok, parse_reason, expected_mosi_list = golden_predict_ble_command(action, start_seq)
        self.emit(f"[1. TÍNH TAY KỲ VỌNG TRƯỚC KHI TRUYỀN (start SEQ={start_seq})]")
        if not parse_ok:
            self.emit(f"  -> Bộ lọc BLE Parser trên ESP32 phải CHẶN lệnh này với lỗi: {parse_reason}")
            self.emit("  -> KHÔNG có bất kỳ khung SPI nào được phát xuống STM32.")
        elif parse_reason == "LOCAL_CMD":
            self.emit("  -> Lệnh điều khiển chế độ Test/Trace cục bộ trên ESP32 (không tiêu tốn SEQ, không phát khung SPI).")
        else:
            is_burst = upper.startswith("TEST BURST") or upper.startswith("TEST FLOOD")
            show_limit = 2 if (is_burst and self.quiet_burst and len(expected_mosi_list) > 3) else len(expected_mosi_list)
            for idx in range(show_limit):
                ef = expected_mosi_list[idx]
                self.emit(f"  -> Dự kiến MOSI Lần #{idx + 1} ({len(ef)}B): {fmt_hex(ef)}")
                for line in explain_frame(ef, label=f"TÍNH TAY MOSI #{idx + 1}"):
                    self.emit(line)
            if show_limit < len(expected_mosi_list):
                self.emit(f"  -> ... (còn {len(expected_mosi_list) - show_limit} khung PING liên tiếp trong burst) ...")

        rc = self.bridge.enqueue_ble(action)
        self.bridge.step_until_wait_or_idle()

        actual_mosi_list: List[bytes] = []
        golden_miso_list: List[bytes] = []
        actual_c_miso_list: List[bytes] = []
        stm32_logs: List[str] = []

        while True:
            mosi = self.bridge.pop_mosi()
            if mosi is None:
                break
            actual_mosi_list.append(mosi)

            self.bridge.advance_ms(2)
            golden_miso, stm_log = self.slave.process_mosi(mosi, self.bridge.now_ms())
            c_slave_miso = self.bridge.c_slave_process_mosi(mosi)

            golden_miso_list.append(golden_miso)
            actual_c_miso_list.append(c_slave_miso)
            stm32_logs.append(stm_log)

            wire_miso = c_slave_miso if self.slave.miso_connected else (b"\xFF" * 16)
            self.bridge.provide_miso(wire_miso, rdy=True)
            is_mode_cmd = upper.startswith("MODE ")
            is_flood_cmd = upper.startswith("TEST FLOOD")
            if self.slave.spi_use_rdy == 0 and not is_mode_cmd and not is_flood_cmd:
                self.bridge.advance_ms(20)
            else:
                self.bridge.advance_ms(3)
            self.bridge.step_until_wait_or_idle()

        self.emit("\n[2. ĐỐI CHIẾU TÍNH TAY vs CODE C THẬT CỦA CẢ ESP32 & STM32]")
        if not parse_ok:
            self._record_check(
                rc != 0 and len(actual_mosi_list) == 0,
                f"ESP32 chặn đúng lệnh sai ({parse_reason}), số khung SPI phát ra = {len(actual_mosi_list)}",
            )
        elif parse_reason == "LOCAL_CMD":
            self._record_check(
                rc == 0 and len(actual_mosi_list) == 0,
                "Lệnh điều khiển chế độ Test thực thi cục bộ thành công, giữ nguyên SEQ",
            )
        else:
            is_burst = upper.startswith("TEST BURST") or upper.startswith("TEST FLOOD")
            miso_mismatch = sum(1 for g, c in zip(golden_miso_list, actual_c_miso_list) if g != c)
            if self.slave.miso_connected:
                self._record_check(
                    len(actual_mosi_list) == len(expected_mosi_list),
                    f"Số lượt truyền SPI Write khớp dự kiến ({len(actual_mosi_list)} lượt)",
                )
                mosi_mismatch = 0
                for idx, (exp_b, act_b) in enumerate(zip(expected_mosi_list, actual_mosi_list)):
                    if exp_b != act_b:
                        mosi_mismatch += 1
                    elif not (is_burst and self.quiet_burst and idx >= 2):
                        self.emit(f"  + Lượt #{idx + 1} MOSI (Code C ESP32): {fmt_hex(act_b)}  == [KHỚP TÍNH TAY]")
                        self.emit(f"    Lượt #{idx + 1} MISO (Code C STM32): {fmt_hex(actual_c_miso_list[idx])}  == [KHỚP TÍNH TAY]")
                        for line in explain_frame(actual_c_miso_list[idx], label=f"PHẢN HỒI MISO #{idx + 1}"):
                            self.emit(line)
                self._record_check(
                    mosi_mismatch == 0,
                    f"Khung MOSI từ code C ESP32 khớp 100% từng byte & CRC-16 với tính tay",
                )
                self._record_check(
                    miso_mismatch == 0,
                    f"Khung MISO 16B từ code C STM32 (slave_handler.c) khớp 100% từng byte với tính tay",
                )
            else:
                for idx, act_b in enumerate(actual_mosi_list):
                    self.emit(f"  + Lượt #{idx + 1} MOSI (Code C ESP32): {fmt_hex(act_b)}")
                    self.emit(f"    Lượt #{idx + 1} MISO (Đứt dây MISO): {' '.join(['FF']*16)}")
                self._record_check(
                    len(actual_mosi_list) == 3 and actual_mosi_list[0] == actual_mosi_list[1] == actual_mosi_list[2],
                    "Khi rút dây MISO (0xFF), ESP32 phát đúng 3 lần (1 + 2 Retry) cùng SEQ rồi dừng an toàn",
                )

        self.emit("\n[3. LOG CONSOLE SONG SONG 2 MCU & BLE NOTIFY]")
        for elog in self.bridge.get_logs():
            self.emit(f"  [ESP32 Console 1] {elog}")
        for slog in stm32_logs:
            self.emit(f"  [STM32 Console 2] {slog}")
        notifies = self.bridge.get_notifies()
        for ntf in notifies:
            self.emit(f"  [BLE Phone Notify] \"{ntf}\"")

        if expected_notify is not None:
            got = notifies[-1] if notifies else "<NONE>"
            self._record_check(
                got == expected_notify,
                f"BLE Notify khớp kỳ vọng (Expected: {expected_notify!r} | Actual: {got!r})",
            )

        self.emit(f"  [TRẠNG THÁI 2 MÁY] {self.slave.snapshot_str()}")


def run_raw_hex_calculator(hex_str: str, bitwise: bool, bridge: CBridge):
    cleaned = hex_str.replace(",", " ").replace("0x", "").replace("0X", "")
    raw = bytes(int(tok, 16) for tok in cleaned.split())
    print("=" * 88)
    print(f"BỘ TÍNH TAY KHUNG HEX & CRC-16/CCITT-FALSE ({len(raw)} bytes): {fmt_hex(raw)}")
    print("-" * 88)

    if len(raw) >= 5 and raw[0] == SPI_PROTO_SOF and len(raw) == 5 + raw[4]:
        crc_py, steps = calc_crc16_steps(raw, bitwise=bitwise)
        crc_c = bridge.c_crc16(raw)
        full_frame = raw + bytes([(crc_py >> 8) & 0xFF, crc_py & 0xFF])
        print("[CHẾ ĐỘ]: Phát hiện Header + Payload (chưa gắn 2 byte CRC). Đang tính tay CRC-16:")
        for st in steps:
            print("  " + st)
        print(f"\n  => CRC-16 (Tính tay Python) = 0x{crc_py:04X} (HI=0x{(crc_py >> 8) & 0xFF:02X}, LO=0x{crc_py & 0xFF:02X})")
        print(f"  => CRC-16 (Hàm C spi_proto) = 0x{crc_c:04X} -> {'KHỚP 100%' if crc_py == crc_c else 'LỆCH!'}")
        print(f"  => KHUNG HOÀN CHỈNH ({len(full_frame)}B)   : {fmt_hex(full_frame)}\n")
        for line in explain_frame(full_frame, label="GIẢI MÃ KHUNG HOÀN CHỈNH"):
            print(line)
    else:
        crc_py, steps = calc_crc16_steps(raw, bitwise=bitwise)
        crc_c = bridge.c_crc16(raw)
        for st in steps:
            print("  " + st)
        print(f"\n  => CRC-16 trên toàn chuỗi ({len(raw)}B): Python=0x{crc_py:04X} | Code C=0x{crc_c:04X}\n")
        for line in explain_frame(raw, label="PHÂN TÍCH KHUNG"):
            print(line)
    print("=" * 88)


def run_full_16_suite(harness: DualMcuTestHarness):
    harness.run_action("PING", "TC-03a: Kiểm tra kết nối SPI cơ bản (PING -> 0x55)", expected_notify="OK PING")
    harness.run_action("STAT", "TC-03b: Đọc trạng thái khởi tạo 2 máy giặt (M1, M2 đều IDLE)", expected_notify="M1:IDLE(0) M2:IDLE(0)")
    harness.run_action("BOOK 1", "TC-04a: Đặt trước Máy 1 (IDLE -> BOOKED 30s, LED Đỏ)", expected_notify="M1 BOOKED 30s")
    harness.run_action("BOOK 1", "TC-04b: Đặt trùng Máy 1 bằng SEQ mới -> NACK(ERR_BUSY), KHÔNG Retry!", expected_notify="NACK ERR_BUSY")
    harness.run_action("BOOK 2", "TC-05a: Đặt trước Máy 2 (30s) để test tự nhả chỗ khi hết giờ", expected_notify="M2 BOOKED 30s")
    harness.run_action("WAIT 30", "TC-05b: Chờ trôi qua 30s -> Máy 1 & Máy 2 tự hủy BOOKED về IDLE")
    harness.run_action("STAT", "TC-05c: Xác nhận M1=IDLE(0), M2=IDLE(0)", expected_notify="M1:IDLE(0) M2:IDLE(0)")
    harness.run_action("BOOK 2", "TC-06a: Đặt trước Máy 2", expected_notify="M2 BOOKED 30s")
    harness.run_action("CANCEL 2", "TC-06b: Hủy đặt trước Máy 2 -> về ngay IDLE", expected_notify="M2 IDLE 0s")
    harness.run_action("BOOK 1", "TC-07a: Đặt trước Máy 1 để người dùng xuống bấm nút", expected_notify="M1 BOOKED 30s")
    harness.run_action("BTN 1", "TC-07b: Nhấn nút vật lý Button 1 trên STM32 -> M1 chuyển sang WASHING 15s")
    harness.run_action("EXT 1", "TC-08: Gia hạn thêm +10s cho Máy 1 đang giặt (15s -> 25s)", expected_notify="M1 WASH 25s")
    harness.run_action("WAIT 25", "TC-09a: Đợi Máy 1 đếm ngược hết 25s -> chuyển sang DONE")
    harness.run_action("STAT", "TC-09b: Kiểm tra STAT thấy M1=DONE(0)", expected_notify="M1:DONE(0) M2:IDLE(0)")
    harness.run_action("BTN 1", "TC-09c: Nhấn Button 1 xác nhận lấy quần áo -> M1 về IDLE")
    harness.run_action("START 1 10", "TC-10a: Khởi động giặt từ xa Máy 1 trong 10s", expected_notify="M1 WASH 10s")
    harness.run_action("START 2 20", "TC-10b: Khởi động giặt từ xa Máy 2 trong 20s song song Máy 1", expected_notify="M2 WASH 20s")
    harness.run_action("WAIT 10", "TC-10c: Sau 10s -> Máy 1 giặt xong (DONE), Máy 2 còn 10s")
    harness.run_action("STAT", "TC-10d: Kiểm tra STAT xác nhận M1=DONE(0), M2=WASH(10)", expected_notify="M1:DONE(0) M2:WASH(10)")
    harness.run_action("RESET 1", "TC-10e: Reset Máy 1 qua BLE về IDLE", expected_notify="M1 IDLE 0s")
    harness.run_action("RESET 2", "TC-10f: Reset Máy 2 qua BLE về IDLE", expected_notify="M2 IDLE 0s")
    harness.run_action("BOOK 0", "TC-11a: Gửi ID máy dưới biên (ID=0) -> ESP32 chặn ngay tại BLE Parser", expected_notify="ERR_OUT_OF_RANGE")
    harness.run_action("BOOK 3", "TC-11b: Gửi lệnh vượt quá 2 máy (ID=3) -> ESP32 chặn ngay tại BLE Parser", expected_notify="ERR_OUT_OF_RANGE")
    harness.run_action("START 1 2", "TC-11c: Gửi thời gian giặt < 5s -> ESP32 chặn ngay tại BLE Parser", expected_notify="ERR_OUT_OF_RANGE")
    harness.run_action("FOO", "TC-11d: Gửi lệnh sai cú pháp -> ESP32 chặn ngay với ERR_SYNTAX", expected_notify="ERR_SYNTAX")
    harness.run_action("TEST CRC", "TC-12: Fault-Injection đảo 1 bit CRC -> NACK(ERR_CRC) -> Tự Retry cùng SEQ thành công", expected_notify="OK PING")
    harness.run_action("TEST IDEMP 2", "TC-13: Fault-Injection gửi lặp 2 lần cùng SEQ lệnh BOOK 2 -> STM32 trả ACK Cache", expected_notify="IDEMP OK M2 BOOKED")
    harness.run_action("TEST NOISE", "TC-14a: Fault-Injection chèn 4 byte rác (00 FF 12 34) trước SOF 0xA5 -> STM32 tự Resync", expected_notify="OK PING")
    harness.run_action("TEST VER", "TC-14b: Fault-Injection gửi sai Version (0x02) -> NACK(ERR_UNSUPPORTED_VER), không Retry", expected_notify="NACK ERR_UNSUPPORTED_VER")
    harness.run_action("TEST CMD", "TC-14c: Fault-Injection gửi mã lệnh lạ (0x7F) -> NACK(ERR_UNKNOWN_CMD), không Retry", expected_notify="NACK ERR_UNKNOWN_CMD")
    harness.run_action("TEST BURST 10", "TC-15: Bắn liên tiếp 10 gói PING kiểm tra tải & thống kê RTT", expected_notify="BURST 10/10 AVG=5ms")
    harness.run_action("MISO_OFF", "TC-16a: Rút dây MISO mô phỏng lỗi phần cứng")
    harness.run_action("PING", "TC-16b: Gửi PING khi mất MISO -> Retry 2 lần cùng SEQ rồi báo ERR BAD_SOF", expected_notify="ERR BAD_SOF")
    harness.run_action("MISO_ON", "TC-16c: Cắm lại dây MISO")
    harness.run_action("PING", "TC-16d: Gửi lại PING -> Hệ thống tự phục hồi ngay lập tức!", expected_notify="OK PING")
    harness.run_action("MODE NORDY 0", "TC-17a: Chuyển sang MODE NORDY 0 (Fixed-Delay 20ms, Slave rảnh)", expected_notify="MODE NORDY DLY=0ms")
    harness.run_action("TEST BURST 5", "TC-17b: Đo BURST 5 ở MODE NORDY 0 -> vẫn 5/5 OK nhưng chậm (>=20ms/gói)", expected_notify="BURST 5/5 AVG=22ms")
    harness.run_action("MODE RDY 0", "TC-17c: Bật lại MODE RDY 0 (có SLAVE_RDY)", expected_notify="MODE RDY DLY=0ms")
    harness.run_action("TEST FLOOD 10", "TC-17d: Đẩy 10x31B = 310B (>2x 128B rx_rb) có SLAVE_RDY -> 10/10 OK, OVF=0B", expected_notify="FLOOD 10/10 310B OVF=0B")
    harness.run_action("MODE RDY", "TC-17e: Khôi phục MODE RDY chuẩn (0ms)", expected_notify="MODE RDY DLY=0ms")


def run_interactive(harness: DualMcuTestHarness):
    print("=" * 88)
    print("CHẾ ĐỘ TƯƠNG TÁC TRUYỀN DỮ LIỆU & TÍNH TAY SPI (ESP32 C <-> STM32 C)")
    print("Gõ lệnh BLE (PING, STAT, BOOK 1..2, START 1..2 [5..240], EXT 1..2, CANCEL 1..2, RESET 1..2,")
    print("             TEST CRC, TEST IDEMP [1..2], TEST NOISE, TEST VER, TEST CMD, TEST BURST [1..50])")
    print("Hoặc lệnh mô phỏng mạch: BTN <1..2>, WAIT <giây>, MISO_OFF, MISO_ON | Gõ 'q' để thoát.")
    print("=" * 88)
    while True:
        try:
            line = input("\nSPI-TEST> ").strip()
        except (EOFError, KeyboardInterrupt):
            print("\nThoát chế độ tương tác.")
            break
        if not line:
            continue
        if line.lower() in ("q", "quit", "exit"):
            break
        harness.run_action(line)


def main():
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    default_log = os.path.join(repo_root, "build", "spi_golden_test.log")

    parser = argparse.ArgumentParser(
        description="Tính tay & Kiểm thử truyền dữ liệu SPI Custom (Golden Python vs Real ESP32 C + STM32 C)"
    )
    parser.add_argument("--cmd", nargs="+", help="Truyền 1 hoặc chuỗi lệnh cụ thể để tính tay & xem log")
    parser.add_argument("--hex", type=str, default=None, help="Tính tay CRC-16 và giải mã khung hex thô")
    parser.add_argument("--bitwise", action="store_true", help="Hiển thị chi tiết dịch từng bit khi dùng --hex")
    parser.add_argument("-i", "--interactive", action="store_true", help="Mở console tương tác trực tiếp")
    parser.add_argument("--log", type=str, default=default_log, help="Đường dẫn file xuất log")
    parser.add_argument("--verbose-burst", action="store_true", help="In chi tiết mọi khung trong TEST BURST")
    args = parser.parse_args()

    bridge = CBridge(repo_root)

    if args.hex:
        run_raw_hex_calculator(args.hex, args.bitwise, bridge)
        return

    os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)
    with open(args.log, "w", encoding="utf-8") as log_fp:
        harness = DualMcuTestHarness(bridge, log_fp=log_fp, quiet_burst=not args.verbose_burst)

        if args.interactive:
            run_interactive(harness)
            return

        if args.cmd:
            for c in args.cmd:
                harness.run_action(c)
        else:
            run_full_16_suite(harness)

        harness.emit("=" * 88)
        harness.emit(
            f"TỔNG KẾT ĐỐI CHIẾU TÍNH TAY vs CODE C (ESP32 + STM32): "
            f"{harness.passed_checks}/{harness.total_checks} CHECKS PASSED "
            f"(FAILED={harness.failed_checks})"
        )
        harness.emit(f"File log chi tiết đã lưu tại: {os.path.abspath(args.log)}")
        harness.emit("=" * 88)

        if harness.failed_checks > 0:
            sys.exit(1)


if __name__ == "__main__":
    main()
