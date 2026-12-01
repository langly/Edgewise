#!/usr/bin/env python3
"""Generate a sample VCD with clocks, buses, x/z values and a real signal."""
import math
import random
import sys

CYCLES = int(sys.argv[1]) if len(sys.argv) > 1 else 20000
OUT = sys.argv[2] if len(sys.argv) > 2 else "sample.vcd"
random.seed(1)

def b(v, w):
    return "b" + format(v, f"0{w}b")

with open(OUT, "w") as f:
    w = f.write
    w("$date generated $end\n$version gen_sample.py $end\n$timescale 1ns $end\n")
    w("$scope module top $end\n")
    w("$var wire 1 ! clk $end\n$var wire 1 \" rst_n $end\n")
    w("$scope module cpu $end\n")
    w("$var reg 16 # pc [15:0] $end\n$var reg 3 $ state [2:0] $end\n$var wire 1 % irq $end\n")
    w("$upscope $end\n")
    w("$scope module bus $end\n")
    w("$var wire 8 & addr [7:0] $end\n$var wire 32 ' data [31:0] $end\n$var wire 1 ( valid $end\n")
    w("$upscope $end\n")
    w("$scope module analog $end\n$var real 64 ) temp $end\n$upscope $end\n")
    w("$upscope $end\n$enddefinitions $end\n")

    w("#0\n$dumpvars\n0!\n0\"\nbx #\nb0 $\n0%\nbxxxxxxxx &\nbz '\n0(\nr25.000 )\n$end\n")
    pc, state, valid = 0, 0, 0
    for c in range(CYCLES):
        t = c * 10
        w(f"#{t + 5}\n1!\n")
        if c == 3:
            w("1\"\n" + b(0, 16) + " #\n")
        if c > 3:
            pc = (pc + 2) & 0xFFFF if random.random() > 0.05 else random.randrange(0, 0x10000, 2)
            w(b(pc, 16) + " #\n")
            if random.random() < 0.15:
                state = random.randrange(8)
                w(b(state, 3) + " $\n")
            if random.random() < 0.3:
                valid ^= 1
                w(f"{valid}(\n")
                if valid:
                    w(b(random.randrange(256), 8) + " &\n" + b(random.getrandbits(32), 32) + " '\n")
                else:
                    w("bz '\n")
            if random.random() < 0.01:
                w("1%\n")
            elif random.random() < 0.05:
                w("0%\n")
        if c % 50 == 0:
            w(f"r{25 + 10 * math.sin(c / 500):.3f} )\n")
        w(f"#{t + 10}\n0!\n")
