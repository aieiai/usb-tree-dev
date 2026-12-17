#!/usr/bin/env python3
"""
根据灯珠物理位置生成 rgb_map.c 里的 rgb_led_pos_t 坐标表。

输入：每颗灯珠的物理位置，默认单位 um，坐标系原点在键盘左上角，X 向右，Y 向下。
输出：按 RGB_MAP_SCALE 换算后的固件内部坐标表。

输入格式（CSV 或空格分隔，支持 # 注释和可选表头）：
    # 4 列：led 序号, 按键索引(ki), X, Y
    0, 13, 257175, 9525
    1, 12, 238125, 9525
    # 无按键灯珠的 ki 写 none
    2, none, 1000000, 100000

    # 也支持 3 列：按键索引(ki), X, Y，led 按出现顺序从 0 递增
    13, 257175, 9525

坐标换算公式：
    内部坐标 = 物理坐标(um) * RGB_MAP_SCALE / 1u_um
默认 1u = 19050um，可用 --u-um 修改。

使用示例：
    # 物理位置按 um 填写，生成当前固件的 1/256u 坐标表
    python script/rgb_map_gen.py layout_um.csv --scale 256 --input-unit um \\
        -o keyboards/product/rot80/_rgbmap.c

    # 物理位置按 mm 填写
    python script/rgb_map_gen.py layout_mm.csv --scale 256 --input-unit mm -o out.c

    # 按键宽单位填写（0.5u、1.25u 等）
    python script/rgb_map_gen.py layout_u.csv --scale 256 --input-unit u

注意：
    - --scale 必须与 keyboards/rgb/rgb_map.h 里的 RGB_MAP_SCALE 一致；
    - 换算结果会四舍五入到整数，并检查是否超出 int16_t 范围；
    - 脚本只生成坐标表，不修改 CMake 或已有文件。
"""

import argparse
import re
import sys
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path

DEFAULT_SCALE = 256
DEFAULT_U_UM = Decimal("19050")
MAX_INT16 = 32767
MAX_KEY = 254  # 255 保留给 RGB_MAP_NO_KEY


def fail(msg):
    print("错误：%s" % msg, file=sys.stderr)
    raise SystemExit(1)


def parse_scale(text):
    try:
        scale = int(text, 0)
    except ValueError:
        fail("--scale 必须是整数：%s" % text)
    if scale < 8 or (scale & (scale - 1)) != 0:
        fail("--scale 必须是 8 以上且为 2 的幂：%s" % scale)
    if scale > 1024:
        fail("--scale 当前建议不超过 1024（更大时 int16_t 坐标余量很小）：%s" % scale)
    return scale


def parse_ki(token, lineno):
    low = token.strip().lower()
    if low in ("none", "-", "no", "n/a", "0xff", "255"):
        return None
    try:
        ki = int(token, 0)
    except ValueError:
        fail("第 %d 行按键索引无法解析：%s" % (lineno, token))
    if not (0 <= ki <= MAX_KEY):
        fail("第 %d 行按键索引超出范围 0..%d：%s" % (lineno, MAX_KEY, token))
    return ki


def parse_coord(token, lineno, axis):
    try:
        value = Decimal(token)
    except Exception:
        fail("第 %d 行 %s 坐标无法解析：%s" % (lineno, axis, token))
    if not value.is_finite():
        fail("第 %d 行 %s 坐标不是有限数值：%s" % (lineno, axis, token))
    if value < 0:
        fail("第 %d 行 %s 坐标不能为负：%s" % (lineno, axis, token))
    return value


def read_entries(path):
    if path == "-":
        lines = sys.stdin.read().splitlines()
    else:
        p = Path(path)
        if not p.is_file():
            fail("输入文件不存在：%s" % p)
        lines = p.read_text(encoding="utf-8-sig").splitlines()

    entries = {}  # led -> (ki_or_None, x_dec, y_dec)
    seq_led = 0
    saw_data = False
    header_first = {
        "led", "index", "id", "ki", "key", "key_index",
    }

    for lineno, raw in enumerate(lines, start=1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        tokens = [t for t in re.split(r"[,\s]+", line) if t]
        if len(tokens) not in (3, 4):
            fail("第 %d 行需要 3 列(ki,x,y)或 4 列(led,ki,x,y)：%s" % (lineno, raw))

        # 跳过注释之后的首个表头（任意字母列名，或 led/ki 这类常见列名）
        if not saw_data:
            t0 = tokens[0].lower()
            if t0 in header_first:
                continue
            if not re.fullmatch(r"[+-]?\d+", tokens[0]) and t0 not in (
                "none", "-", "no", "n/a", "0xff",
            ):
                continue

        if len(tokens) == 4:
            try:
                led = int(tokens[0], 0)
            except ValueError:
                if not saw_data:
                    continue  # 任意列名的表头
                fail("第 %d 行 LED 序号无法解析：%s" % (lineno, tokens[0]))
            if led < 0:
                fail("第 %d 行 LED 序号不能为负：%d" % (lineno, led))
            ki_tok, x_tok, y_tok = tokens[1], tokens[2], tokens[3]
        else:
            led = seq_led
            seq_led += 1
            ki_tok, x_tok, y_tok = tokens[0], tokens[1], tokens[2]

        saw_data = True
        if led in entries:
            fail("第 %d 行 LED 序号重复：%d" % (lineno, led))

        entries[led] = (
            parse_ki(ki_tok, lineno),
            parse_coord(x_tok, lineno, "X"),
            parse_coord(y_tok, lineno, "Y"),
        )

    if not entries:
        fail("输入为空，没有可生成的灯珠")

    leds = sorted(entries)
    expected = list(range(leds[-1] + 1))
    if leds != expected:
        missing = [i for i in range(leds[-1] + 1) if i not in entries]
        fail("LED 序号不连续，缺少：%s" % ",".join(str(i) for i in missing))
    return entries


def convert_value(value, input_unit, scale, u_um):
    if input_unit == "um":
        value_um = value
    elif input_unit == "mm":
        value_um = value * Decimal(1000)
    else:  # u
        value_um = value * u_um

    scaled = value_um * Decimal(scale) / u_um
    internal = int(scaled.to_integral_value(rounding=ROUND_HALF_UP))
    error_um = abs((Decimal(internal) * u_um / Decimal(scale)) - value_um)
    return internal, error_um


def build_output(entries, scale, input_unit, u_um):
    lines = []
    lines.append('#include "rgb_map.h"')
    lines.append("")
    lines.append("/*")
    lines.append(" * 由 script/rgb_map_gen.py 生成。")
    lines.append(" * 内部坐标刻度：1u = %d 单位（1 单位约 %.3fum）" % (
        scale, u_um / Decimal(scale)))
    lines.append(" * 输入物理坐标单位：%s，1u = %sum" % (input_unit, u_um))
    lines.append(" * 字段：{ 按键索引 ki, X 内部坐标, Y 内部坐标 }")
    lines.append(" */")
    lines.append("const rgb_led_pos_t rgb_led_map[RGB_MAP_LED_COUNT] = {")

    for led in range(len(entries)):
        ki, x_dec, y_dec = entries[led]
        x, x_err = convert_value(x_dec, input_unit, scale, u_um)
        y, y_err = convert_value(y_dec, input_unit, scale, u_um)

        for axis, val, err in (("X", x, x_err), ("Y", y, y_err)):
            if val > MAX_INT16:
                fail(
                    "LED %d 的 %s 坐标换算为 %d，超过 int16_t 上限 %d；"
                    "请降低 --scale 或调整坐标表类型" % (led, axis, val, MAX_INT16)
                )

        if ki is None:
            pos = "{RGB_MAP_NO_KEY, %5d, %5d}" % (x, y)
        else:
            pos = "{%2d, %5d, %5d}" % (ki, x, y)
        lines.append("    %s, /* LED %2d */" % (pos, led))

    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="根据灯珠物理位置生成固件 RGB 坐标表（rgb_led_map）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "输入格式示例（# 注释，可选表头）：\n"
            "  led,ki,x_um,y_um\n"
            "  0,13,257175,9525\n"
            "  1,12,238125,9525\n"
            "  2,none,1000000,100000\n"
            "\n"
            "也支持 3 列 ki,x,y（led 按行号从 0 递增）。"
        ),
    )
    parser.add_argument(
        "input",
        nargs="?",
        default="-",
        help="输入文件路径，默认从标准输入读取（-）",
    )
    parser.add_argument(
        "-o", "--output",
        default="-",
        help="输出 C 文件路径，默认输出到标准输出（-）",
    )
    parser.add_argument(
        "--scale",
        default=str(DEFAULT_SCALE),
        help="每 1u 对应的内部单位数，需为 8 以上 2 的幂（默认 %d）" % DEFAULT_SCALE,
    )
    parser.add_argument(
        "--input-unit",
        choices=("um", "mm", "u"),
        default="um",
        help="输入坐标单位：um、mm 或 u（默认 um）",
    )
    parser.add_argument(
        "--u-um",
        default=str(DEFAULT_U_UM),
        help="1u 对应的物理微米数（默认 %s）" % DEFAULT_U_UM,
    )
    args = parser.parse_args(argv)

    scale = parse_scale(args.scale)
    try:
        u_um = Decimal(args.u_um)
    except Exception:
        fail("--u-um 无法解析：%s" % args.u_um)
    if not u_um.is_finite() or u_um <= 0:
        fail("--u-um 必须是正数：%s" % args.u_um)

    entries = read_entries(args.input)

    max_err = Decimal(0)
    for led in range(len(entries)):
        ki, x_dec, y_dec = entries[led]
        _, x_err = convert_value(x_dec, args.input_unit, scale, u_um)
        _, y_err = convert_value(y_dec, args.input_unit, scale, u_um)
        max_err = max(max_err, x_err, y_err)

    text = build_output(entries, scale, args.input_unit, u_um)

    if args.output == "-":
        sys.stdout.write(text)
    else:
        out = Path(args.output)
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open("w", encoding="utf-8", newline="\n") as fp:
            fp.write(text)

    print(
        "生成 %d 颗灯珠，scale=%d，1 单位约 %.3fum，最大舍入误差 %.3fum"
        % (len(entries), scale, u_um / Decimal(scale), max_err),
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
