#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
shot.py -- LightBleedViewer 串口截屏，导出 PNG

用法（在脚本目录执行）：
    py shot.py                 # 自动选串口，截一帧，存 shot_时间.png 到本脚本同目录
    py shot.py -p COM5         # 指定串口
    py shot.py --rotate 90     # 需要竖图时顺时针旋转 90°（可选 0/90/180/270）
    py shot.py --scale 2       # 放大倍数，默认 4

流程：向固件发送字符 'p'，固件把当前帧经串口吐出：
    20 字节头（magic "LBS1" + u16 宽 + u16 高 + u8 fmt + 3B 保留 + u32 帧号 + u32 长度）
    + 160x128 原始 RGB565（每像素高字节在前，即 ST7735 线序）
脚本保持帧缓冲原方向（默认不旋转），最近邻放大 4 倍，得到 640x512 PNG，
保存在本脚本所在目录。

依赖：pip install pyserial（PNG 用标准库 zlib 写出，不需要 Pillow）
"""

import argparse
import os
import struct
import sys
import time
import zlib

MAGIC = b"LBS1"
HDR_TAIL = 16          # magic 之后的头长度: struct "<HHB3xII"
DEFAULT_BAUD = 115200
DEFAULT_ROTATE = 0     # 顺时针旋转角度，默认不旋转（与屏幕横屏方向一致）
DEFAULT_SCALE = 4


def import_serial():
    try:
        import serial
    except ImportError:
        sys.exit("缺少 pyserial，请先执行: py -m pip install pyserial")
    return serial


def available_ports():
    from serial.tools import list_ports
    return list(list_ports.comports())


def format_ports(ports=None):
    if ports is None:
        ports = available_ports()
    if not ports:
        return "  （当前系统没有任何串口设备，开发板可能未上电或 USB 线不支持数据传输）"
    out = []
    for p in ports:
        vid = "%04X:%04X" % (p.vid, p.pid) if p.vid is not None and p.pid is not None else "----:----"
        out.append("  %-8s %s  [%s]" % (p.device, p.description or "", vid))
    return "\n".join(out)


def pick_port():
    ports = available_ports()
    if not ports:
        sys.exit("未找到串口设备：开发板可能未上电、USB 线未插好或驱动未安装。\n"
                 "请检查连接后用 -p COMx 指定端口")
    if len(ports) == 1:
        return ports[0].device
    known = (0x303A, 0x10C4, 0x1A86, 0x0403)   # Espressif / CP210x / CH340 / FTDI
    cand = [p for p in ports if p.vid in known]
    if len(cand) == 1:
        return cand[0].device
    sys.exit("检测到多个串口，请用 -p 指定其中之一：\n" + format_ports(ports))


def open_serial(serial, port, baud):
    # 先建对象并把 DTR/RTS 置为非激活再 open：
    # ESP32-S3 原生 USB 串口 (USB-Serial/JTAG) 复用 DTR/RTS 做自动复位，
    # pyserial 默认在打开端口时同时拉高 DTR/RTS，会让板子复位一次。
    try:
        ser = serial.Serial()
        ser.port = port
        ser.baudrate = baud
        ser.timeout = 0.05
        ser.dtr = False
        ser.rts = False
        ser.open()
        return ser
    except serial.SerialException as e:
        msg = str(e)
        low = msg.lower()
        if "permission" in low or "access is denied" in low or "拒绝访问" in msg:
            sys.exit("无法打开串口 %s：端口被其他程序占用（拒绝访问）。\n"
                     "请先关闭正在使用它的程序，例如 Arduino IDE 的串口监视器、其他串口助手，\n"
                     "或上一次未退出的 shot.py，然后再重试。\n"
                     "当前可用端口：\n%s\n原始错误: %s" % (port, format_ports(), msg))
        if "filenotfound" in low or "no such file" in low or "cannot find" in low or "找不到" in msg:
            sys.exit("无法打开串口 %s：系统里不存在这个端口。\n"
                     "请确认开发板已连接、驱动正常，或用 -p 指定正确端口。\n"
                     "当前可用端口：\n%s\n原始错误: %s" % (port, format_ports(), msg))
        sys.exit("无法打开串口 %s: %s\n当前可用端口：\n%s" % (port, msg, format_ports()))


def read_exact(ser, n, timeout):
    end = time.time() + timeout
    buf = bytearray()
    while len(buf) < n:
        chunk = ser.read(n - len(buf))
        if chunk:
            buf.extend(chunk)
        elif time.time() >= end:
            raise TimeoutError("读取超时（已收到 %d/%d 字节）" % (len(buf), n))
    return bytes(buf)


def find_magic(ser, timeout):
    """逐字节扫描，丢弃数据头之前的日志等无关输出，直到匹配 MAGIC"""
    window = bytearray()
    end = time.time() + timeout
    while time.time() < end:
        b = ser.read(1)
        if not b:
            continue
        window.extend(b)
        if len(window) > len(MAGIC):
            del window[0]
        if bytes(window) == MAGIC:
            return True
    return False


def capture(ser, baud):
    """发 'p' 拉取一帧，返回 (w, h, shot_id, payload)"""
    # 打开串口可能触发板子复位，0.8 秒内没等到数据头就重发，最多 5 次
    for _ in range(5):
        ser.write(b"p")
        ser.flush()
        if find_magic(ser, 0.8):
            break
    else:
        raise TimeoutError("未收到截屏数据头 LBS1。请确认：\n"
                           "  1) 固件已重新烧录并正在运行（串口监视器能看到 viewer ready 输出）\n"
                           "  2) 选对了端口（ESP32-S3 开发板可能同时有两个 COM 口）\n"
                           "  3) 波特率为 115200\n"
                           "当前可用端口：\n" + format_ports())

    w, h, fmt, shot_id, plen = struct.unpack("<HHB3xII", read_exact(ser, HDR_TAIL, 2.0))
    if fmt != 0:
        raise ValueError("不支持的像素格式 fmt=%d" % fmt)
    if w <= 0 or h <= 0 or w > 4096 or h > 4096 or plen != w * h * 2:
        raise ValueError("数据头异常: %dx%d fmt=%d len=%d" % (w, h, fmt, plen))
    payload = read_exact(ser, plen, 3.0 + plen * 10.0 / baud)
    return w, h, shot_id, payload


def decode_565(payload, w, h):
    """RGB565（每像素高字节在前）-> 按行排列的 RGB888 bytes，每像素 3 字节"""
    rows = []
    pos = 0
    for _ in range(h):
        row = bytearray(w * 3)
        o = 0
        for _ in range(w):
            hi = payload[pos]
            lo = payload[pos + 1]
            pos += 2
            r5 = hi >> 3
            g6 = ((hi & 7) << 3) | (lo >> 5)
            b5 = lo & 31
            row[o] = (r5 << 3) | (r5 >> 2)
            row[o + 1] = (g6 << 2) | (g6 >> 4)
            row[o + 2] = (b5 << 3) | (b5 >> 2)
            o += 3
        rows.append(bytes(row))
    return rows


def rotate_rows(rows, w, h, deg):
    """顺时针旋转 deg 度（0/90/180/270）"""
    deg %= 360
    if deg == 0:
        return rows, w, h
    nw, nh = (h, w) if deg in (90, 270) else (w, h)
    out = [bytearray(nw * 3) for _ in range(nh)]
    for y in range(h):
        src = rows[y]
        for x in range(w):
            if deg == 90:      # 横屏帧 -> 竖屏
                nx, ny = h - 1 - y, x
            elif deg == 180:
                nx, ny = w - 1 - x, h - 1 - y
            else:              # 270
                nx, ny = y, w - 1 - x
            o = nx * 3
            out[ny][o:o + 3] = src[x * 3:x * 3 + 3]
    return [bytes(r) for r in out], nw, nh


def upscale_rows(rows, factor):
    """最近邻放大"""
    if factor <= 1:
        return rows
    out = []
    for row in rows:
        big = bytearray()
        for i in range(0, len(row), 3):
            big += row[i:i + 3] * factor
        line = bytes(big)
        out.extend([line] * factor)
    return out


def write_png(path, width, height, rows):
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
    raw = b"".join(b"\x00" + r for r in rows)        # 每行前加 filter 类型 0
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)   # 8bit RGB
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description="LightBleedViewer 串口截屏，导出 PNG 到脚本同目录")
    ap.add_argument("-p", "--port", help="串口名，如 COM5；缺省自动检测")
    ap.add_argument("-b", "--baud", type=int, default=DEFAULT_BAUD,
                    help="波特率，默认 %d" % DEFAULT_BAUD)
    ap.add_argument("-o", "--output", help="输出 PNG 路径；缺省为脚本同目录 shot_时间.png")
    ap.add_argument("--rotate", type=int, default=DEFAULT_ROTATE, choices=(0, 90, 180, 270),
                    help="顺时针旋转角度，默认 0（保持 160x128 横屏方向）")
    ap.add_argument("--scale", type=int, default=DEFAULT_SCALE,
                    help="最近邻放大倍数，默认 %d" % DEFAULT_SCALE)
    args = ap.parse_args()
    if args.scale < 1:
        sys.exit("--scale 必须 >= 1")

    serial = import_serial()
    port = args.port or pick_port()
    ser = open_serial(serial, port, args.baud)
    try:
        time.sleep(0.1)                 # 给板子留出稳定时间
        ser.reset_input_buffer()
        try:
            w, h, shot_id, payload = capture(ser, args.baud)
        except (TimeoutError, ValueError) as e:
            sys.exit("截屏失败: %s" % e)
        except serial.SerialException as e:
            sys.exit("截屏失败：串口通信中断（开发板可能被拔出或复位）: %s" % e)
    finally:
        ser.close()

    rows = decode_565(payload, w, h)
    rows, rw, rh = rotate_rows(rows, w, h, args.rotate)
    rows = upscale_rows(rows, args.scale)
    fw, fh = rw * args.scale, rh * args.scale

    out = args.output
    if not out:
        out = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           time.strftime("shot_%Y%m%d_%H%M%S.png"))
    write_png(out, fw, fh, rows)
    print("已保存: %s  (%dx%d, 帧号 %d)" % (out, fw, fh, shot_id))


if __name__ == "__main__":
    main()
