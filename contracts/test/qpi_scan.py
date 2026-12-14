#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""Scan a contract for the character combinations qubic/core's qpi.h prohibits.

Comments are stripped first. Allowed exceptions, as in qpi.h: * as multiplication,
:: as scope for names defined in the contract or qpi.h (QPI::, OI::, ProposalTypes:: ...).
Usage: python3 contracts/test/qpi_scan.py contracts/QGraft.h
"""
import re
import sys

BANNED = ['"', '#', '%', "'", '...', '[', ']', '__', 'double', 'float', 'typedef', 'union',
          'const_cast', 'QpiContext']


def strip_comments(src):
    src = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), src, flags=re.S)
    return re.sub(r'//[^\n]*', '', src)


def main(path):
    code = strip_comments(open(path, encoding='utf-8').read())
    problems = []
    for n, line in enumerate(code.split('\n'), 1):
        for b in BANNED:
            if b.isalpha() or b == '__' or b == 'const_cast' or b == 'QpiContext':
                hit = re.search(r'\b' + re.escape(b) + r'\b', line) if b.isalpha() else (b in line)
            else:
                hit = b in line
            if hit:
                problems.append((n, b, line.strip()))
        if re.search(r'(?<![/*])/(?![/*])', line):
            problems.append((n, '/', line.strip()))
    for n, b, l in problems:
        print(f"line {n}: '{b}': {l[:110]}")
    print(f"{len(problems)} prohibited combination(s) in {path}")
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else 'QGraft.h'))
